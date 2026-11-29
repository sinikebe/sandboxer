#include "scene.hpp"
#include "world.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>

namespace sandboxer {

void populateDemo(World& world) {
    const int width = world.width();
    const int height = world.height();
    world = World(width, height);
    const int surface = static_cast<int>(height * 0.64);
    for (int x = 0; x < width; ++x) {
        const double u = (x + 0.5) / width;
        // A shallow dune on the left opens into a basin against the right wall.
        const double shore = std::clamp((u - 0.45) / 0.37, 0.0, 1.0);
        const double basin = shore * shore * (3.0 - 2.0 * shore);
        const double dunes = 0.035 * std::sin(12.0 * u) + 0.012 * std::sin(30.0 * u);
        const int floor = std::clamp(static_cast<int>(height * (0.53 + dunes + 0.29 * basin)), 0, height - 1);
        for (int y = floor; y < height; ++y)
            world.set(x, y, Material::Sand, {220, 0});
        for (int y = surface; y < floor; ++y)
            world.set(x, y, Material::Water, {180, 0});
    }

    // A small, loose fall of sand makes the first seconds visible and repeatable.
    const int span = std::max(1, width / 40);
    const int length = std::max(1, height / 7);
    std::uint32_t seed = 51;
    for (int dy = 0; dy < length; ++dy) {
        const double t = static_cast<double>(dy) / length;
        const int center = static_cast<int>(width * (0.77 + 0.014 * t));
        const int radius = std::max(1, static_cast<int>(span * (0.25 + 0.75 * t)));
        const int y = surface - length + dy;
        if (y < 0) continue;
        for (int x = std::max(0, center - radius); x <= std::min(width - 1, center + radius); ++x) {
            seed = 1664525u * seed + 1013904223u;
            if ((seed >> 24) < 54 && world.at(x, y) == Material::Air)
                world.set(x, y, Material::Sand, {220, 0});
        }
    }
}

}
