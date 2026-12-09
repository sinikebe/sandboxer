// Fixed lattice faces isolate wetting from the native density permutation.
// The expected energies are reconstructed from positions and stored parcels.
#include "blocks/wet_sand.hpp"
#include <sandboxer/margolus.h>
#include <sandboxer/principal.h>

#include <algorithm>
#include <array>
#include <cstdio>
#include <memory>

namespace {
constexpr int width = 4, height = 4, stride = LARGEUR_LIGNE(width);
constexpr int index(int x, int y) { return (y + 1) * stride + x + 1; }

bool fixedFace(int dx, int dy, int temperature, bool wall) {
    std::array<std::uint8_t, TAILLE_GRILLE(width, height)> cells{};
    cells.fill(ROCHE);
    grille g{width, height, stride, height + 2, cells.data()};
    const int grain = index(1, 1 + std::max(0, dy)) + dx;
    const int water = index(1, 1 - std::min(0, dy));
    cells[water] = EAU;
    if (!wall) cells[grain] = SABLE;
    std::array<std::int16_t, width * height> temperatures{};
    temperatures.fill(std::int16_t(temperature));
    SbxScene scene{};
    scene.temperature = temperatures.data();
    scene.interactions = SBX_ABSORPTION;
    sbx::blocks::WetSand pores;
    pores.initialize(g, scene, 1);
    // Repeated visits keep the grains fixed even when sand is above water.
    // In a mobile column the native density rule makes the sand fall.
    for (int step = 0; step < 48; ++step) {
        pores.exchange(cells.data(), nullptr, index(1, 1), stride, 0);
        const auto stocks = pores.water(g);
        const int retained = int(stocks.retenue);
        const int rise = water / stride - grain / stride;
        const int finalAmount = wall ? 0 : (rise > 0 ? 14 : 16);
        const int expectedAmount = std::min(finalAmount, 2 * (step + 1));
        const int potential = 4 * retained * rise;
        const int surface = (16 - retained) * (16 - retained) - 16 * 16;
        const auto grainHeat = pores.sensibleHeat(grain);
        const auto freeHeat = pores.sensibleHeat(water);
        const auto heating = grainHeat + freeHeat - 64 * temperature;
        const auto e = pores.energy();
        if (retained != expectedAmount || stocks.libre != 64 - retained ||
            grainHeat != retained * temperature - potential - surface ||
            freeHeat != stocks.libre * temperature || potential + surface + heating != 0 ||
            e.potential != potential || e.surface != surface || e.thermal != heating || e.kinetic != 0)
            return false;
    }
    return true;
}

bool capillaryColumn() {
    // All water starts at the foot of a ten-grain wick. Independently sum
    // gravity over the actual elevations and interface energy over each pore.
    constexpr int h = 12, line = LARGEUR_LIGNE(1);
    std::array<std::uint8_t, TAILLE_GRILLE(1, h)> cells{};
    cells.fill(ROCHE);
    grille g{1, h, line, h + 2, cells.data()};
    for (int y = 0; y < 10; ++y) *cellule(&g, 0, y) = SABLE;
    *cellule(&g, 0, 10) = EAU;
    SbxScene scene{};
    scene.interactions = SBX_ABSORPTION;
    sbx::blocks::WetSand pores;
    pores.initialize(g, scene, 1);
    for (int step = 0; step < 300; ++step) {
        const int phase = step % 2;
        for (int y = phase; y + 1 < g.hp; y += 2)
            pores.exchange(cells.data(), nullptr, y * line, line, 0);
        long bound = 0, potential = 0, surface = 0, heat = 0;
        for (int y = 0; y <= 10; ++y) {
            const int k = (y + 1) * line + 1;
            const int n = (pores.saturation(cells[k], k) * 16 + 127) / 255;
            bound += n;
            potential += 4 * (10 - y) * n;
            surface += (16 - n) * (16 - n) - 256;
            heat += pores.sensibleHeat(k);
        }
        const auto water = pores.water(g);
        const auto e = pores.energy();
        if (bound != water.retenue || bound + water.libre != 64 ||
            potential != e.potential || e.surface != surface || e.thermal != heat ||
            potential + surface + heat != 0 || pores.saturation(SABLE, line + 1) != 0)
            return false;
    }
    return pores.saturation(SABLE, 9 * line + 1) > 0;
}

bool native(const sbx_engine& engine, const int* settings, bool enabled) {
    std::array<std::uint8_t, width * height> materials{};
    materials.fill(SBX_ROCK);
    materials[width + 1] = SBX_WATER;
    materials[width * 2 + 1] = SBX_SAND;
    sbx_scene scene{width, height, materials.data(), nullptr, nullptr, 1,
                    enabled ? unsigned(SBX_SAND_ABSORPTION) : 0u};
    const auto world = std::unique_ptr<sbx_world, decltype(engine.world_destroy)>(
        engine.world_create(&scene, settings), engine.world_destroy);
    if (!world || !engine.wetting_energy) return false;
    for (int step = 0; step <= 64; ++step) {
        if (step) engine.step(world.get(), 1);
        sbx_wetting_energy e{};
        sbx_water_storage s{};
        sbx_pixel grain{};
        if (!engine.water_storage(world.get(), &s) || !engine.wetting_energy(world.get(), &e) ||
            !engine.inspect(world.get(), 1, 2, &grain)) return false;
        const int n = (grain.sand_saturation * 16 + 127) / 255;
        const int heat = 4 * n + 256 - (16 - n) * (16 - n);
        if (grain.material != SBX_SAND || s.retained_water != n || s.free_water + n != 64 ||
            !((step && enabled) == (n > 0)) || (step == 64 && enabled && n != 16) ||
            (grain.has_state && grain.temperature != heat / (64 + n)) ||
            e.potential != -4 * n || e.thermal != heat || e.kinetic != 0 ||
            e.potential + e.surface + e.thermal != 0)
            return false;
    }
    return true;
}
}

int main() {
    for (int temperature : {0, -117, 180})
        for (auto v : {std::array<int, 2>{0, 1}, {0, -1}, {1, 0}})
            for (bool wall : {false, true})
                if (!fixedFace(v[0], v[1], temperature, wall)) {
                    std::fprintf(stderr, "face (%d,%d), T=%d, wall=%d\n", v[0], v[1], temperature, wall);
                    return 1;
                }
    if (!capillaryColumn()) {
        std::fputs("capillary head or energy in the vertical sand column\n", stderr);
        return 1;
    }
    sbx_set_thread_count(1);
    for (bool enabled : {false, true}) {
        if (!native(*sbx_principal_engine(), nullptr, enabled)) return 1;
        for (int state : {0, 1}) for (int tiles : {0, 1})
            for (int surface : {0, 1}) for (int level : {0, 1, 2}) {
                const int settings[]{state, tiles, surface, level};
                if (!native(*sbx_margolus_engine(), settings, enabled)) return 1;
            }
    }
    return 0;
}
