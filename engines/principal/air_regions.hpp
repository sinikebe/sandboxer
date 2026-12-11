#pragma once

#include <algorithm>
#include <array>
#include <cstdint>

namespace sbx::principal {

// An atmospheric parcel is the face-connected part of one mixing window.
// Offsetting those windows on successive sweeps transports gas between them.
// Wet surfaces, roofs and closed pockets keep their native pixel geometry.
struct AirWindow {
    int x0, y0, x1, y1;
    static constexpr int MaxSide = 16;

    template<class IsAir, class Region>
    void components(int stride, const IsAir& isAir, const Region& region) const {
        constexpr int storage = MaxSide * MaxSide;
        std::array<int, storage> pixels;
        std::array<std::uint8_t, storage> air;
        const int width = x1 - x0, size = width * (y1 - y0);
        const int base = (y0 + 1) * stride + x0 + 1;
        int n = 0, gas = 0;
        for (int y = y0; y < y1; ++y) {
            int k = (y + 1) * stride + x0 + 1;
            for (int x = x0; x < x1; ++x, ++k) {
                air[n++] = isAir(k);
                if (air[n-1]) pixels[gas++] = k;
            }
        }
        if (!gas) return;
        if (gas == size) { region(pixels.data(), gas); return; }
        std::array<int, storage> queue;
        for (int i = 0; i < size; ++i) {
            if (!air[i]) continue;
            int end = 0;
            auto add = [&](int j) {
                if (air[j]) { air[j] = 0; queue[end++] = j; }
            };
            add(i);
            for (int j = 0; j < end; ++j) {
                const int p = queue[j], x = p % width;
                pixels[j] = base + (p / width) * stride + x;
                if (x) add(p - 1);
                if (x + 1 < width) add(p + 1);
                if (p >= width) add(p - width);
                if (p + width < size) add(p + width);
            }
            region(pixels.data(), end);
        }
    }
};

} // namespace sbx::principal
