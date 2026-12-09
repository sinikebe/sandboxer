#pragma once
#include "domain.hpp"

namespace multi {
// A material point can only exchange mass or mechanical work along an open
// segment. At an exact pixel corner, either of the two touching walls seals it.
inline bool visibleSegment(const Domain &d, Vec from, Vec to) {
    if (!d.boundaries())
        return true;
    int x = d.pixelX(from.x), y = d.pixelY(from.y);
    const int endX = d.pixelX(to.x), endY = d.pixelY(to.y);
    if (d.solid(x, y) || d.solid(endX, endY))
        return false;
    const int sx = (endX > x) - (endX < x), sy = (endY > y) - (endY < y);
    const double vx = (to.x - from.x) * d.dx, vy = (to.y - from.y) * d.dy;
    const double ix = sx ? std::abs(1 / vx) : 0., iy = sy ? std::abs(1 / vy) : 0.;
    double tx = sx ? (x + (sx > 0) - from.x * d.dx) / vx : 0.;
    double ty = sy ? (y + (sy > 0) - from.y * d.dy) / vy : 0.;
    while (x != endX || y != endY) {
        if (y == endY || (x != endX && tx < ty)) {
            x += sx;
            tx += ix;
        } else if (x == endX || ty < tx) {
            y += sy;
            ty += iy;
        } else {
            if (d.solid(x + sx, y) || d.solid(x, y + sy))
                return false;
            x += sx;
            y += sy;
            tx += ix;
            ty += iy;
        }
        if (d.solid(x, y))
            return false;
    }
    return true;
}

// Fit the existing finite-volume grid to the *pixel* rock geometry. A wet patch
// is a rectangle containing only non-rock pixels inside one original cell.
// Different sides of a wall never share storage, even before the first step.
class FluidGrid {
    const multi::Domain &d;
    std::vector<int> owners, xEdges, yEdges, first;

    static std::vector<int> boundaries(int pixels, int cells, double spacing) {
        std::vector<int> edges(cells + 1);
        for (int p = 0; p < pixels; ++p) {
            const int c = std::min(cells - 1, int((p + .5) / spacing));
            edges[c + 1] = p + 1;
        }
        return edges;
    }

  public:
    enum Side : unsigned { left = 1, right = 2, top = 4, bottom = 8 };
    struct Patch {
        int base, x0, x1, y0, y1;
        unsigned sides = 0;
        double area = 0;
    };
    struct Face {
        int a, b;
        multi::Vec normal;
        double length, invDistance, shareA, shareB;
    };

    struct TimeLevel {
        std::vector<int> faces, cells;
    };
    std::vector<TimeLevel> schedule;
    std::vector<Patch> patches;
    std::vector<Face> faces;
    int size() const { return int(patches.size()); }

    FluidGrid(const multi::Domain &domain, double signalTravel) : d(domain) {
        if (d.boundaries())
            owners.assign(d.rock.size(), -1);
        xEdges = boundaries(d.width, d.nx, d.dx);
        yEdges = boundaries(d.height, d.ny, d.dy);
        for (int y = 0; y < d.ny; ++y)
            for (int x = 0; x < d.nx; ++x) {
                first.push_back(size());
                partition(x, y);
            }
        first.push_back(size());
        for (auto &p : patches)
            p.area = double(p.x1 - p.x0) * (p.y1 - p.y0) / d.area;
        for (int k = 0; k < size(); ++k)
            connect(k);
        if (signalTravel > 0)
            scheduleSteps(signalTravel);
    }

    void replace(FluidGrid&& other) {
        owners.swap(other.owners); first.swap(other.first);
        schedule.swap(other.schedule); patches.swap(other.patches); faces.swap(other.faces);
    }
    int at(int x, int y) const {
        return !owners.empty() ? owners[size_t(y) * d.width + x] : d.index(d.position(x, y));
    }
    // A patch completely contained in one new patch can transfer its native
    // state in one piece. Only cut patches need a pixel intersection.
    int containing(const Patch &r) const {
        const int k = at(r.x0, r.y0);
        if (k < 0) return -1;
        const auto &p = patches[k];
        return p.x1 >= r.x1 && p.y1 >= r.y1 ? k : -1;
    }
    int at(multi::Vec pos) const { return at(d.pixelX(pos.x), d.pixelY(pos.y)); }
    double centreY(int k) const { return .5 * (patches[k].y0 + patches[k].y1) / d.dy; }
    multi::Vec centre(int k) const {
        const auto &p = patches[k];
        return {.5 * (p.x0 + p.x1) / d.dx, centreY(k)};
    }
    // A segment meeting even a corner of rock cannot transmit a grain force.
    bool visible(multi::Vec from, multi::Vec to) const {
        if (owners.empty())
            return true;
        int x = d.pixelX(from.x), y = d.pixelY(from.y);
        const int endX = d.pixelX(to.x), endY = d.pixelY(to.y);
        if (at(x, y) < 0 || at(endX, endY) < 0)
            return false;
        if (at(x, y) == at(endX, endY))
            return true; // patches are convex
        return visibleSegment(d, from, to);
    }
    int begin(int base) const { return first[base]; }
    int end(int base) const { return first[base + 1]; }
    template <class F> void nearbyPatches(int base, multi::Vec grain, F visit) const {
        for (int k = first[base]; k < first[base + 1]; ++k) {
            const auto &p = patches[k];
            const multi::Vec near{std::clamp(grain.x * d.dx, p.x0 + .5, p.x1 - .5) / d.dx,
                                  std::clamp(grain.y * d.dy, p.y0 + .5, p.y1 - .5) / d.dy};
            if (visible(grain, near))
                visit(k, p.area);
        }
    }

  private:
    void partition(int x, int y) {
        int base = y * d.nx + x;
        const int x0 = xEdges[x], x1 = xEdges[x + 1], y0 = yEdges[y], y1 = yEdges[y + 1];
        if (owners.empty()) {
            patches.push_back({base, x0, x1, y0, y1});
            return;
        }
        // Coalesce identical horizontal runs on successive scanlines. This keeps
        // a straight wall cheap without closing adjacent one-pixel apertures.
        for (int row = y0; row < y1; ++row) {
            const size_t start = size_t(row) * d.width;
            for (int col = x0; col < x1;) {
                if (d.blocked(int(start) + col)) {
                    ++col;
                    continue;
                }
                const int begin = col++;
                while (col < x1 && !d.blocked(int(start) + col))
                    ++col;
                int id = row > y0 ? owners[start - d.width + begin] : -1;
                if (id < 0 || patches[id].x0 != begin || patches[id].x1 != col) {
                    id = int(patches.size());
                    patches.push_back({base, begin, col, row, row + 1});
                } else
                    patches[id].y1 = row + 1;
                std::fill(owners.begin() + start + begin, owners.begin() + start + col, id);
            }
        }
    }
    void scheduleSteps(double travel) {
        std::vector<int> level(size()), update(size());
        int maxLevel = 0;
        for (int k = 0; k < size(); ++k) {
            const auto &p = patches[k];
            const double width = std::min((p.x1 - p.x0) / d.dx, (p.y1 - p.y0) / d.dy);
            while (travel / (1 << level[k]) > .85 * width)
                ++level[k];
            maxLevel = std::max(maxLevel, level[k]);
        }
        schedule.resize(maxLevel + 1);
        update = level;
        // A shared face uses the finer neighbour's clock. Both sides apply its
        // equal and opposite flux on that tick; only the one-cell halo needs
        // the faster state update. The rest of the domain keeps its own step.
        for (int i = 0; i < int(faces.size()); ++i) {
            const auto &f = faces[i];
            const int l = std::max(level[f.a], level[f.b]);
            schedule[l].faces.push_back(i);
            update[f.a] = std::max(update[f.a], l);
            update[f.b] = std::max(update[f.b], l);
        }
        for (int k = 0; k < size(); ++k)
            schedule[update[k]].cells.push_back(k);
    }
    void connect(int k) {
        auto &a = patches[k];
        if (a.x1 < d.width)
            for (int y = a.y0; y < a.y1;) {
                const int j = at(a.x1, y);
                if (j < 0) {
                    ++y;
                    continue;
                }
                auto &b = patches[j];
                const int end = std::min(a.y1, b.y1);
                const double n = end - y;
                faces.push_back({k,
                                 j,
                                 {1, 0},
                                 n / d.dy,
                                 2 * d.dx / ((a.x1 - a.x0) + (b.x1 - b.x0)),
                                 n / (a.y1 - a.y0),
                                 n / (b.y1 - b.y0)});
                a.sides |= right;
                b.sides |= left;
                y = end;
            }
        if (a.y1 < d.height)
            for (int x = a.x0; x < a.x1;) {
                const int j = at(x, a.y1);
                if (j < 0) {
                    ++x;
                    continue;
                }
                auto &b = patches[j];
                const int end = std::min(a.x1, b.x1);
                const double n = end - x;
                faces.push_back({k,
                                 j,
                                 {0, 1},
                                 n / d.dx,
                                 2 * d.dy / ((a.y1 - a.y0) + (b.y1 - b.y0)),
                                 n / (a.x1 - a.x0),
                                 n / (b.x1 - b.x0)});
                a.sides |= bottom;
                b.sides |= top;
                x = end;
            }
    }
};
} // namespace multi
