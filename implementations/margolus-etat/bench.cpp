#include "scene.hpp"
#include "world.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <iomanip>
#include <iostream>
#include <stdexcept>
#include <vector>

namespace {
using margolus::World;
using sandboxer::Material;
using Clock = std::chrono::steady_clock;
constexpr int warmup = 20;
constexpr int samples = 60;
constexpr int runs = 3;

void populateBand(World& world, int eighths) {
    // The same reproducible mixture occupies an increasing fraction of the grid.
    std::uint32_t seed = 19;
    for (int y = 0; y < world.height(); ++y) {
        for (int x = 0; x < world.width() * eighths / 8; ++x) {
            seed = seed * 1664525u + 1013904223u;
            const auto material = static_cast<Material>((seed >> 16) % 3);
            world.set(x, y, material, {static_cast<std::int16_t>(150 + (seed >> 24)),
                                       static_cast<std::uint8_t>(seed >> 8)});
        }
    }
}

struct Scenario {
    const char* name;
    void (*populate)(World&);
};

struct Measurement {
    std::vector<double> milliseconds;
    double visitedFractionSum = 0;
    std::uint64_t signature = 0;
};

Measurement measure(Scenario scenario, bool tiled) {
    World world(1920, 1080);
    scenario.populate(world);
    world.setTiled(tiled);
    for (int step = 0; step < warmup; ++step) world.step();
    Measurement m;
    m.milliseconds.reserve(samples);
    for (int step = 0; step < samples; ++step) {
        const auto start = Clock::now();
        world.step();
        m.milliseconds.push_back(std::chrono::duration<double, std::milli>(Clock::now() - start).count());
        m.visitedFractionSum += world.activeTileFraction();
    }
    // Include materials and both state fields, outside the timed region.
    m.signature = 14695981039346656037ull;
    for (int y = 0; y < world.height(); ++y) {
        for (int x = 0; x < world.width(); ++x) {
            const auto s = world.state(x, y);
            const auto value = static_cast<std::uint32_t>(world.at(x, y)) << 24
                             | static_cast<std::uint32_t>(static_cast<std::uint16_t>(s.temperature)) << 8
                             | s.humidity;
            m.signature = (m.signature ^ value) * 1099511628211ull;
        }
    }
    return m;
}

void compare(Scenario scenario) {
    Measurement pooled[2];
    std::uint64_t reference = 0;
    for (int run = 0; run < runs; ++run) {
        for (int turn = 0; turn < 2; ++turn) {
            const int mode = (turn + run) % 2;
            auto m = measure(scenario, mode == 1);
            if (run == 0 && turn == 0) reference = m.signature;
            if (reference != m.signature) throw std::runtime_error("Divergence matériau/état au banc");
            pooled[mode].milliseconds.insert(pooled[mode].milliseconds.end(),
                                              m.milliseconds.begin(), m.milliseconds.end());
            pooled[mode].visitedFractionSum += m.visitedFractionSum;
        }
    }
    std::cout << scenario.name;
    for (auto& m : pooled) {
        auto& times = m.milliseconds;
        std::sort(times.begin(), times.end());
        std::cout << " | " << (times[times.size()/2 - 1] + times[times.size()/2]) * 0.5
                  << " / " << times[static_cast<std::size_t>(std::ceil(.95 * times.size())) - 1];
    }
    std::cout << " | " << 100 * pooled[1].visitedFractionSum / (runs * samples) << '%' << std::endl;
}
} // namespace

int main() {
    std::cout << std::fixed << std::setprecision(3)
              << "1920 x 1080 ; " << runs << " repetitions de " << samples
              << " pas, " << warmup << " pas de chauffe\n"
              << "Scene | complet med/p95 (ms) | tuiles med/p95 (ms) | tuiles visitees (moyenne)\n";
    const Scenario scenarios[] = {
        {"Petite chute", margolus::populateSandDemo}, {"Nuage", margolus::populateCloud},
        {"Bande 1/2", [](World& w){ populateBand(w, 4); }},
        {"Bande 3/4", [](World& w){ populateBand(w, 6); }},
        {"Bande 7/8", [](World& w){ populateBand(w, 7); }},
        {"Monde melange", [](World& w){ populateBand(w, 8); }}
    };
    for (auto scenario : scenarios) compare(scenario);
}
