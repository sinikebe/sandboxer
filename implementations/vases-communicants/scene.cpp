#include "scene.hpp"
#include "world.hpp"
#include "../cpp-sdl2/sand-scene.hpp"

#include <algorithm>
#include <stdexcept>

namespace vases {
using sandboxer::Material;

static void reset(World& world) {
    const bool pressure = world.pressureEnabled();
    world = World(world.width(), world.height());
    world.setPressureEnabled(pressure);
}

void populateU(World& world, bool closed) {
    const int w = world.width(), h = world.height();
    if (w < 32 || h < 24) throw std::invalid_argument("U scene needs at least 32 x 24 cells");
    reset(world);
    const int left = w / 8, right = w - left;
    const int innerLeft = w / 3, innerRight = w - innerLeft;
    const int top = h / 9, bottom = h * 7 / 8, bridge = h * 7 / 10;
    const int wall = std::max(1, h / 45);
    for (int y = top; y < bottom + wall; ++y) {
        for (int x = left; x < right; ++x) {
            const bool outer = x < left + wall || x >= right - wall || y >= bottom;
            const bool insideDivider = x >= innerLeft && x < innerRight;
            const bool inner = insideDivider && y < bridge &&
                (y >= bridge - wall || x < innerLeft + wall || x >= innerRight - wall);
            const bool plug = closed && x >= w / 2 && x < w / 2 + wall && y >= bridge;
            if (outer || inner || plug) {
                world.set(x, y, Material::Rock);
                continue;
            }
            const int surface = x < innerLeft ? h / 4 : (x >= innerRight ? h * 3 / 5 : bridge);
            if (y >= surface) {
                // A temperature gradient gives the moving water a local state.
                world.set(x, y, Material::Water, {static_cast<std::int16_t>(180 + 40 * x / w), 0});
            }
        }
    }
}

void populateSandDemo(World& world) {
    reset(world);
    sandboxer::fillDune(world);
}
}
