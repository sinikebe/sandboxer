#pragma once
#include "points.hpp"

namespace multi {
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

} // namespace multi
