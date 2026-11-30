#include "scene.hpp"
#include "world.hpp"
#include "../cpp-sdl2/sand-scene.hpp"
#include "../../prototypes/claude/c/sim.h"

namespace margolus {
static sandboxer::State initialState(sandboxer::Material material, int x, int y, int w, int h) {
    const int base = material == sandboxer::Material::Sand ? 220 : 180;
    return {static_cast<std::int16_t>(base + 40 * x / w),
            static_cast<std::uint8_t>(material == sandboxer::Material::Air ? 20 + 60 * y / h : 0)};
}

static void reset(World& world) {
    const bool tiled = world.tiled();
    world = World(world.width(), world.height());
    world.setTiled(tiled);
}

void populateSandDemo(World& world) {
    reset(world);
    sandboxer::fillDune(world);
    for (int y = 0; y < world.height(); ++y) {
        for (int x = 0; x < world.width(); ++x) {
            const auto material = world.at(x, y);
            world.set(x, y, material, initialState(material, x, y, world.width(), world.height()));
        }
    }
}

void populateCloud(World& world) {
    reset(world);
    const int w = world.width(), h = world.height();
    std::vector<std::uint8_t> storage(TAILLE_GRILLE(w, h));
    grille original;
    grille_vide(&original, w, h, storage.data());
    scene_active(&original, 1);
    for (int y = 0; y < h; ++y) {
        for (int x = 0; x < w; ++x) {
            const auto material = static_cast<sandboxer::Material>(*cellule(&original, x, y));
            world.set(x, y, material, initialState(material, x, y, w, h));
        }
    }
}
}
