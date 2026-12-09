#pragma once
#include "../multiphase/rock.hpp"

namespace liquid {
using multi::PixelRect;
using multi::RockLayout;
using multi::SourceBatch;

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
