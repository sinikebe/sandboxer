#pragma once
#include "../multiphase/domain.hpp"

namespace cfd {
// Fit the existing finite-volume grid to the *pixel* rock geometry. A wet patch
// is a rectangle containing only non-rock pixels inside one original cell.
// Different sides of a wall never share storage, even before the first step.
class FluidGrid {
    const multi::Domain &d;
    std::vector<int> owners, xEdges, yEdges;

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

    std::vector<Patch> patches;
    std::vector<Face> faces;
    int substeps = 1;
    bool fitted() const { return !owners.empty(); }
    int size() const { return fitted() ? int(patches.size()) : d.nx * d.ny; }

    FluidGrid(const multi::Domain &domain, double signalTravel) : d(domain) {
        if (std::none_of(d.initial.begin(), d.initial.end(),
                         [](const auto &c) { return c.count[SBX_ROCHE] > 0; }))
            return;
        owners.assign(d.rock.size(), -1);
        xEdges = boundaries(d.width, d.nx, d.dx);
        yEdges = boundaries(d.height, d.ny, d.dy);
        for (int y = 0; y < d.ny; ++y)
            for (int x = 0; x < d.nx; ++x)
                partition(x, y);
        for (auto &p : patches) {
            p.area = double(p.x1 - p.x0) * (p.y1 - p.y0) / d.area;
            // Respect the acoustic and advective CFL even for a one-pixel sliver.
            const double narrowest = std::min((p.x1 - p.x0) / d.dx, (p.y1 - p.y0) / d.dy);
            substeps = std::max(substeps, int(std::ceil(signalTravel / (.85 * narrowest))));
        }
        for (int k = 0; k < int(patches.size()); ++k)
            connect(k);
    }

    int at(int x, int y) const {
        return fitted() ? owners[size_t(y) * d.width + x] : d.index(d.position(x, y));
    }
    int at(multi::Vec pos) const {
        if (!fitted())
            return d.index(pos);
        return at(std::clamp(int(pos.x * d.dx), 0, d.width - 1),
                  std::clamp(int(pos.y * d.dy), 0, d.height - 1));
    }
    // Sample the nearest pixel in the coarse cell used by the drag stencil.
    int inBase(int base, multi::Vec pos) const {
        if (!fitted())
            return base;
        const int x = base % d.nx, y = base / d.nx;
        return at(std::clamp(int(pos.x * d.dx), xEdges[x], xEdges[x + 1] - 1),
                  std::clamp(int(pos.y * d.dy), yEdges[y], yEdges[y + 1] - 1));
    }
    double centreY(int k) const {
        if (!fitted())
            return d.centre(k).y;
        return .5 * (patches[k].y0 + patches[k].y1) / d.dy;
    }
    double heightFraction(int k, int y, double regularY) const {
        if (!fitted())
            return regularY - std::floor(regularY);
        const auto &p = patches[k];
        return (y + .5 - p.y0) / (p.y1 - p.y0);
    }
    unsigned openSides(int k) const {
        if (fitted())
            return patches[k].sides;
        return (k % d.nx > 0 ? left : 0u) | (k % d.nx + 1 < d.nx ? right : 0u) | (k >= d.nx ? top : 0u) |
               (k + d.nx < size() ? bottom : 0u);
    }

  private:
    void partition(int x, int y) {
        int base = y * d.nx + x;
        const int x0 = xEdges[x], x1 = xEdges[x + 1], y0 = yEdges[y], y1 = yEdges[y + 1];
        // Coalesce identical horizontal runs on successive scanlines. This keeps
        // a straight wall cheap without closing adjacent one-pixel apertures.
        for (int row = y0; row < y1; ++row) {
            const size_t start = size_t(row) * d.width;
            for (int col = x0; col < x1;) {
                if (d.rock[start + col]) {
                    ++col;
                    continue;
                }
                const int begin = col++;
                while (col < x1 && !d.rock[start + col])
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
} // namespace cfd
