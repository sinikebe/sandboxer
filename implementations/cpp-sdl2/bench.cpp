#include "scene.hpp"
#include "world.hpp"

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <iomanip>
#include <iostream>
#include <vector>

using namespace sandboxer;

static void measure(bool busy) {
    World w(1920, 1080);
    if (busy) {
        std::uint32_t seed = 91;
        for (int y = 0; y < w.height(); ++y) {
            for (int x = 0; x < w.width(); ++x) {
                seed = seed * 1664525u + 1013904223u;
                if ((seed >> 24) < 50)
                    w.set(x, y, (seed & 1) ? Material::Sand : Material::Water);
            }
        }
    } else {
        populateDemo(w);
    }
    for (int i = 0; i < 20; ++i) w.step();
    std::vector<double> times;
    for (int i = 0; i < 120; ++i) {
        const auto start = std::chrono::steady_clock::now();
        w.step();
        times.push_back(std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count());
    }
    std::sort(times.begin(), times.end());
    std::cout << (busy ? "sparse rain" : "demo") << " | 1920x1080 | 120 steps | median "
              << (times[59] + times[60]) * 0.5 << " ms | p95 " << times[113] << " ms\n";
}

int main() {
    std::cout << std::fixed << std::setprecision(3);
    measure(false);
    measure(true);
}
