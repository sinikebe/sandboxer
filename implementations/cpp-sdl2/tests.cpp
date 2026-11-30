#include "playback.hpp"
#include "scene.hpp"
#include "world.hpp"

#include <algorithm>
#include <array>
#include <cstdint>
#include <iostream>
#include <stdexcept>
#include <vector>

using namespace sandboxer;

static void check(bool condition, const char* message) {
    if (!condition) throw std::runtime_error(message);
}

static auto count(const World& w, Material m) {
    return std::count(w.cells().begin(), w.cells().end(), m);
}

static void playbackRates() {
    Playback clock;
    const double frame = 1.0 / Playback::baseStepsPerSecond;
    check(clock.stepsDue(frame) == 1, "default speed");
    clock.adjustSpeed(-1);
    clock.adjustSpeed(-1);
    check(clock.stepsDue(frame) == 0, "half speed must accumulate fractional steps");
    clock.clearFraction();
    check(clock.stepsDue(frame) == 0 && clock.stepsDue(frame) == 1, "pause or reset must clear partial steps");
    for (int steps : {1, 2, 4, 8}) {
        clock.adjustSpeed(1);
        check(clock.stepsDue(frame) == steps, "speed multiplier mismatch");
    }
    clock.adjustSpeed(1);
    check(clock.stepsDue(frame) == 8, "maximum speed");
    check(clock.stepsDue(5.0) == 32, "catch-up must be bounded after a stall");
}

static void column() {
    World w(1, 12);
    for (int y = 5; y < 12; ++y) w.set(0, y, Material::Water, {170, 0});
    w.set(0, 2, Material::Sand, {240, 0});
    for (int step = 0; step < 32; ++step) {
        w.step();
        check(count(w, Material::Water) == 7, "water count changed in sealed column");
    }
    check(w.at(0, 11) == Material::Sand && w.state(0, 11).temperature == 240, "grain or its state did not reach the floor");
    check(w.at(0, 3) == Material::Air, "free surface too high");
    for (int y = 4; y < 11; ++y)
        check(w.at(0, y) == Material::Water && w.state(0, y).temperature == 170, "surface or water temperature incorrect");
}

static void spread() {
    World w(21, 12);
    for (int y = 2; y < 12; ++y) w.set(0, y, Material::Water);
    for (int i = 0; i < 140; ++i) w.step();
    check(count(w, Material::Water) == 10, "water escaped the basin");
    check(w.at(0, 2) == Material::Air, "water did not spread from the corner");
    int floorWater = 0;
    for (int x = 0; x < 21; ++x) floorWater += w.at(x, 11) == Material::Water;
    check(floorWater >= 5, "water failed to occupy the basin floor");
}

static void levelSurface() {
    World w(65, 24);
    for (int x = 0; x < w.width(); ++x) {
        for (int y = 16; y < w.height(); ++y) w.set(x, y, Material::Water);
    }
    // Two extra layers' worth of water are initially piled in the centre.
    for (int x = 26; x < 39; ++x) {
        for (int y = 6; y < 16; ++y) w.set(x, y, Material::Water);
    }
    auto initialWater = count(w, Material::Water);
    for (int t = 0; t < 500; ++t) w.step();
    check(count(w, Material::Water) == initialWater, "levelling lost water");
    for (int y = 0; y < w.height(); ++y) {
        const auto expected = y < 14 ? Material::Air : Material::Water;
        for (int x = 0; x < w.width(); ++x)
            check(w.at(x, y) == expected, "surplus water did not level across the basin");
    }
    auto resting = w.cells();
    for (int t = 0; t < 40; ++t) w.step();
    check(w.cells() == resting, "level surface did not stay at rest");
}

static std::vector<int> inventory(const World& w) {
    std::vector<int> result;
    for (int y = 0; y < w.height(); ++y) {
        for (int x = 0; x < w.width(); ++x) {
            auto m = w.at(x, y);
            auto s = w.state(x, y);
            if (m != Material::Air || s.humidity != 0)
                result.push_back((int(m) << 24) + (int(s.temperature) << 8) + s.humidity);
        }
    }
    std::sort(result.begin(), result.end());
    return result;
}

static void conservedState() {
    World w(73, 65);
    for (int i = 0; i < 600; ++i) {
        auto m = static_cast<Material>(i % 3);
        w.set((i * 19) % 73, (i * 31) % 65, m,
              {static_cast<std::int16_t>(100 + i), static_cast<std::uint8_t>(i % 210 + 1)});
    }
    auto before = inventory(w);
    for (int i = 0; i < 150; ++i) w.step();
    check(inventory(w) == before, "particle inventory or attached state changed");
    w.set(37, 0, Material::Sand, {1234, 0});
    for (int i = 0; i < 100; ++i) w.step();
    check(w.at(37, 0) != Material::Sand, "new grain failed to wake a resting region");
}

static void demoReset() {
    World w(192, 108);
    populateDemo(w);
    auto initial = w.cells();
    auto water = count(w, Material::Water);
    check(water > 0 && count(w, Material::Sand) > 0 && count(w, Material::Air) > 0, "missing demo material");
    for (int i = 0; i < 20; ++i) w.step();
    auto after = w.cells();
    check(after != initial && count(w, Material::Water) == water, "demo must evolve and conserve water");
    populateDemo(w);
    check(w.cells() == initial, "reset must restore the scene");
    for (int i = 0; i < 20; ++i) w.step();
    check(w.cells() == after, "reset must reproduce the same evolution");
}

int main() {
    try {
        playbackRates();
        column();
        spread();
        levelSurface();
        conservedState();
        demoReset();
        std::cout << "PASS: playback rates, column, spreading, surface levelling, closed boundaries, local state, wake-up, deterministic reset\n";
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
