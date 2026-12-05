#pragma once
#include "rock.hpp"
#include <limits>

namespace liquid {
// A mesh node can straddle a one-pixel wall. Keep a separate CIC accumulator
// for each connected part of its compact support so interpolation on one side
// never borrows water from the other. Ordinary nodes retain the scanline path.
class WaterField {
    struct Patch {
        PixelRect box;
        std::vector<int> labels;
        std::vector<multi::Sample> values;
        int label(int x, int y) const {
            if (x < box.x0 || x >= box.x1 || y < box.y0 || y >= box.y1)
                return 0;
            return labels[(y - box.y0) * (box.x1 - box.x0) + x - box.x0];
        }
    };
    const multi::Domain &domain;
    std::vector<int> split;
    std::vector<bool> nearRock;
    std::vector<Patch> patches;

    void partition(int k) {
        const int col = k % domain.nx, row = k / domain.nx;
        const PixelRect box{std::max(0, int(std::floor((col - .5) * domain.dx))),
                            std::max(0, int(std::floor((row - .5) * domain.dy))),
                            std::min(domain.width, int(std::ceil((col + 1.5) * domain.dx))),
                            std::min(domain.height, int(std::ceil((row + 1.5) * domain.dy)))};
        const int w = box.x1 - box.x0, h = box.y1 - box.y0;
        Patch p{box, std::vector<int>(w * h), {}};
        for (int y = 0; y < h; ++y)
            for (int x = 0; x < w; ++x)
                if (domain.solid(box.x0 + x, box.y0 + y))
                    p.labels[y * w + x] = -1;
        std::vector<int> queue;
        int count = 0;
        for (int i = 0; i < w * h; ++i) {
            if (p.labels[i])
                continue;
            p.labels[i] = ++count;
            queue.assign(1, i);
            auto add = [&](int n) {
                if (!p.labels[n]) {
                    p.labels[n] = count;
                    queue.push_back(n);
                }
            };
            for (size_t j = 0; j < queue.size(); ++j) {
                const int n = queue[j], x = n % w;
                if (x)
                    add(n - 1);
                if (x + 1 < w)
                    add(n + 1);
                if (n >= w)
                    add(n - w);
                if (n + w < w * h)
                    add(n + w);
            }
        }
        if (count > 1) {
            split[k] = int(patches.size());
            p.values.resize(count + 1);
            patches.push_back(std::move(p));
        }
    }

  public:
    std::vector<multi::Sample> total;
    explicit WaterField(const multi::Domain &d)
        : domain(d), split(d.initial.size(), -1), nearRock(d.initial.size()), total(d.initial.size()) {
        updateGeometry();
    }
    void updateGeometry() {
        std::fill(split.begin(), split.end(), -1);
        std::fill(nearRock.begin(), nearRock.end(), false);
        patches.clear();
        if (!domain.boundaries())
            return;
        for (int k = 0; k < int(domain.initial.size()); ++k)
            if (domain.initial[k].count[SBX_ROCHE] || domain.occupiedFraction(k) > 0)
                domain.cellsNear(domain.centre(k), 1., [&](int i) { nearRock[i] = true; });
        for (int k = 0; k < int(nearRock.size()); ++k)
            if (nearRock[k])
                partition(k);
    }
    void clear() {
        std::fill(total.begin(), total.end(), multi::Sample{});
        for (auto &p : patches)
            std::fill(p.values.begin(), p.values.end(), multi::Sample{});
    }
    void deposit(int k, int x, int y, double volume, double temperature) {
        total[k].volume += volume;
        total[k].thermal += volume * temperature;
        if (!volume || split[k] < 0)
            return;
        auto &p = patches[split[k]];
        const int label = p.label(x, y);
        if (label > 0) {
            p.values[label].volume += volume;
            p.values[label].thermal += volume * temperature;
        }
    }
    bool separated(int k) const { return split[k] >= 0; }
    multi::Sample at(int k, int x, int y) const {
        if (split[k] < 0)
            return total[k];
        const auto &p = patches[split[k]];
        return p.values[std::max(0, p.label(x, y))];
    }
    // A dilute parcel has a physical disc, not a CIC surface. Clip the disc
    // against every source pixel crossed by the segment from its centre.
    bool clearTo(multi::Vec pos, int x, int y) const {
        if (!nearRock[domain.index(pos)])
            return true;
        const double px = pos.x * domain.dx, py = pos.y * domain.dy;
        int cx = std::clamp(int(px), 0, domain.width - 1), cy = std::clamp(int(py), 0, domain.height - 1);
        const double vx = x + .5 - px, vy = y + .5 - py;
        const int sx = x > cx ? 1 : -1, sy = y > cy ? 1 : -1;
        const auto inf = std::numeric_limits<double>::infinity();
        const double dx = vx ? 1 / std::abs(vx) : inf, dy = vy ? 1 / std::abs(vy) : inf;
        double tx = cx == x ? inf : std::abs(cx + (sx > 0) - px) * dx,
               ty = cy == y ? inf : std::abs(cy + (sy > 0) - py) * dy;
        while (cx != x || cy != y) {
            if (domain.solid(cx, cy))
                return false;
            if (tx < ty) {
                cx += sx;
                tx = cx == x ? inf : tx + dx;
            } else {
                cy += sy;
                ty = cy == y ? inf : ty + dy;
            }
        }
        return !domain.solid(x, y);
    }
    bool near(multi::Vec pos) const { return nearRock[domain.index(pos)]; }
};
} // namespace liquid
