#include "scene.hpp"
#include "world.hpp"

#include <algorithm>
#include <chrono>
#include <iomanip>
#include <iostream>
#include <string_view>

using sandboxer::Material;
using vases::World;

// The highest solid or liquid cell in an open column gives the visible surface.
static int surfaceRange(const World& w) {
    int highest = w.height(), lowest = 0;
    for (int x = 0; x < w.width(); ++x) {
        for (int y = 0; y < w.height(); ++y) {
            const auto material = w.at(x, y);
            if (material == Material::Air) continue;
            if (material == Material::Water) {
                highest = std::min(highest, y);
                lowest = std::max(lowest, y);
            }
            break;
        }
    }
    return lowest - highest;
}

static bool measure(bool closed, bool pressure) {
    World w(320, 180);
    populateU(w, closed);
    w.setPressureEnabled(pressure);
    const auto water = std::count(w.cells().begin(), w.cells().end(), Material::Water);
    const int initial = surfaceRange(w);
    int range = initial, stable = 0, steps = 0;
    double milliseconds = 0;
    while (steps < 4000 && stable < 40) {
        const auto start = std::chrono::steady_clock::now();
        w.step();
        milliseconds += std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
        ++steps;
        range = surfaceRange(w);
        stable = range <= 1 ? stable + 1 : 0;
        if ((closed || !pressure) && steps == 1000) break;
    }
    std::cout << (closed ? "closed" : "open") << ", pressure " << (pressure ? "on" : "off")
              << ": steps=" << steps << ", level range " << initial << " -> " << range
              << " px, transfers=" << w.transfers() << ", CPU (world.step) " << milliseconds << " ms\n";
    const bool levelsCorrect = closed || !pressure ? range == initial : stable == 40;
    return levelsCorrect && water == std::count(w.cells().begin(), w.cells().end(), Material::Water);
}

// Observe the original dune at its original resolution after the falling sand
// has entered the basin. Both runs start from exactly the same scene.
static bool measureDune(bool pressure) {
    World w(1920, 1080);
    populateSandDemo(w);
    w.setPressureEnabled(pressure);
    const auto water = std::count(w.cells().begin(), w.cells().end(), Material::Water);
    const auto start = std::chrono::steady_clock::now();
    for (int t = 0; t < 600; ++t) w.step();
    const auto elapsed = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start);
    int high = w.height(), low = 0;
    for (int x = w.width() * 70 / 100; x < w.width() * 97 / 100; ++x) {
        for (int y = 0; y < w.height(); ++y) {
            if (w.at(x, y) == Material::Water) {
                high = std::min(high, y);
                low = std::max(low, y);
                break;
            }
        }
    }
    std::cout << "dune 1920x1080, pressure " << (pressure ? "on" : "off")
              << ", step 600, surface range=" << low - high << " px, mean "
              << elapsed.count() / 600 << " ms/step\n";
    return high <= low && water == std::count(w.cells().begin(), w.cells().end(), Material::Water);
}

int main(int argc, char** argv) {
    std::cout << std::fixed << std::setprecision(2);
    if (argc == 2 && std::string_view(argv[1]) == "--full-hd") {
        const bool control = measureDune(false);
        const bool pressure = measureDune(true);
        return control && pressure ? 0 : 1;
    }
    if (argc != 1) return 2;
    const bool open = measure(false, true);
    const bool closed = measure(true, true);
    const bool control = measure(false, false);
    return open && closed && control ? 0 : 1;
}
