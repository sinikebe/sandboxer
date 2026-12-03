#pragma once
#include "../multiphase/points.hpp"

namespace liquid {
// Half-open bounds in source pixels. Both the initial samples and the Box2D
// fixtures use these same faces, even when a wall bisects a simulation cell.
struct PixelRect {
    int x0, y0, x1, y1;
};
struct SourceBatch {
    PixelRect bounds{};
    int count = 0;
    multi::Vec sum{};
    double heat = 0;
    void add(int x, int y, multi::Vec pos, double temperature) {
        if (!count)
            bounds = {x, y, x + 1, y + 1};
        else
            bounds = {std::min(bounds.x0, x), std::min(bounds.y0, y), std::max(bounds.x1, x + 1),
                      std::max(bounds.y1, y + 1)};
        ++count;
        sum += pos;
        heat += temperature;
    }
};
struct RockLayout {
    std::vector<PixelRect> solid, open;
    explicit RockLayout(const multi::Domain &d) {
        std::vector<std::pair<int, int>> previous, spans;
        int y0 = 0;
        for (int y = 0; y <= d.height; ++y) {
            spans.clear();
            if (y < d.height) {
                const auto *row = d.rock.data() + size_t(y) * d.width;
                for (int x = 0; x < d.width;) {
                    if (!row[x]) {
                        ++x;
                        continue;
                    }
                    const int start = x;
                    while (x < d.width && row[x])
                        ++x;
                    spans.emplace_back(start, x);
                }
                if (spans == previous)
                    continue;
            }
            if (y > y0) {
                int start = 0;
                for (const auto &[a, b] : previous) {
                    if (start < a)
                        open.push_back({start, y0, a, y});
                    solid.push_back({a, y0, b, y});
                    start = b;
                }
                if (start < d.width)
                    open.push_back({start, y0, d.width, y});
            }
            spans.swap(previous);
            y0 = y;
        }
    }
    // Called only for free pixels. Bands are ordered by row, then by column.
    int region(int x, int y) const {
        return int(std::partition_point(open.begin(), open.end(),
                                        [&](PixelRect r) { return r.y1 <= y || (r.y0 <= y && r.x1 <= x); }) -
                   open.begin());
    }
};

// Fit strata to a stretch of free space. A wall-adjacent sliver sampled as a
// full particle would start interpenetrating its neighbours and be ejected.
template <class F> void sampleWater(const multi::Domain &d, const SbxScene &s, PixelRect r, F emit) {
    const int w = r.x1 - r.x0, h = r.y1 - r.y0;
    const int cols = std::clamp(int(std::lround(2 * w / d.dx)), 1, w);
    const int rows = std::clamp(int(std::lround(2 * h / d.dy)), 1, h);
    for (int j = 0; j < rows; ++j)
        for (int i = 0; i < cols; ++i) {
            // Round a shared edge once on the pixel grid. There are no gaps.
            auto edge = [](int k, int pixels, int cells) {
                return int((int64_t(k) * pixels + cells / 2) / cells);
            };
            const int x0 = r.x0 + edge(i, w, cols), x1 = r.x0 + edge(i + 1, w, cols);
            const int y0 = r.y0 + edge(j, h, rows), y1 = r.y0 + edge(j + 1, h, rows);
            int n = 0;
            multi::Vec sum{};
            double heat = 0;
            for (int y = y0; y < y1; ++y)
                for (int x = x0; x < x1; ++x) {
                    const size_t k = size_t(y) * d.width + x;
                    if (s.materiaux[k] != SBX_EAU)
                        continue;
                    ++n;
                    sum += d.position(x, y);
                    heat += s.temperature ? s.temperature[k] : 200;
                }
            if (n)
                emit(sum / n, n, heat / n);
        }
}
} // namespace liquid
