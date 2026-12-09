// Gravitational energy and heat are read from the actual cells before and
// after a load. The public work report must agree with this second inventory.
#include "blocks/sand_loads.hpp"
#include <sandboxer/margolus.h>
#include <sandboxer/principal.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <limits>
#include <memory>

namespace {
constexpr int w = 17, h = 16, bed = 7, foot = 8, line = LARGEUR_LIGNE(w);
constexpr int site(int x, int y) { return (y + 1) * line + x + 1; }

struct State {
    int grains = 0, water = 0, potential = 0, interface = 0;
    double heat = 0;
};

struct Bed {
    std::array<std::uint8_t, TAILLE_GRILLE(w, h)> cells{};
    std::array<std::uint32_t, TAILLE_GRILLE(w, h)> labels{};
    grille g{w, h, line, h + 2, cells.data()};
    sbx::blocks::WetSand water;
    sbx::blocks::SandLoads loads;

    Bed(bool wet, bool encased = false, int direction = 1) {
        cells.fill(ROCHE);
        for (int y = 0; y < h - 1; ++y) {
            for (int x = 1; x < w - 1; ++x) {
                const int k = site(x, y);
                if (encased && y >= bed - 1 && (x == foot - 1 || x == foot + 1)) continue;
                cells[k] = y < bed ? AIR : SABLE;
                labels[k] = std::uint32_t(k);
            }
        }
        if (wet) cells[site(foot + direction, bed - 1)] = EAU;
        SbxScene scene{};
        scene.interactions = SBX_EMPREINTES | (wet ? unsigned(SBX_ABSORPTION) : 0u);
        loads.initialize(g, scene);
        water.initialize(g, scene, 1);
        // Pre-wet the two moving grains from one overlying water pixel.
        if (wet)
            for (int i = 0; i < 16; ++i) water.exchange(cells.data(), nullptr, site(std::min(foot, foot + direction), bed - 1), line, 0);
    }

    int apply(int y, int dir, float pressure) {
        const SbxAppuiSable contact{foot, foot + 1, y, pressure, dir};
        return loads.apply(g, labels.data(), water, &contact, 1, [](int, int) { return false; }, [](int) {});
    }

    State stats() const {
        State state{};
        for (int y = 0; y < h; ++y)
            for (int x = 0; x < w; ++x) {
                const int k = site(x, y), material = cells[k];
                const int waterMass = water.quantityAt(material, k);
                state.water += waterMass;
                state.grains += material == SABLE;
                state.potential += 4 * (h - 1 - y) * (128 * int(material == SABLE) + waterMass);
                if (material == SABLE) state.interface += (16 - waterMass) * (16 - waterMass);
                state.heat += loads.grainHeat(k);
                if (water.active()) state.heat += water.sensibleHeat(k);
            }
        return state;
    }
};

bool loadedBed(bool wet, int direction) {
    Bed fixture(wet, false, direction);
    const auto before = fixture.stats();
    const auto weak = fixture.apply(bed, direction, .001f);
    if (weak != 1 || fixture.loads.energy().external_work != 0 ||
        fixture.apply(bed + 1, direction, .75f) || fixture.apply(bed - 1, direction, .75f)) return false;
    const int original = site(foot, bed);
    const int neighbour = site(foot + direction, bed);
    const int newBerm = neighbour - line;
    const auto sourceWater = fixture.water.quantityAt(SABLE, original);
    const auto liftedWater = fixture.water.quantityAt(SABLE, neighbour);
    if (wet && (!sourceWater || !liftedWater)) return false;
    for (int depth = 0; depth < 5; ++depth) {
        if (fixture.apply(bed + depth, direction, .75f) != 1) return false;
        const State now = fixture.stats();
        const auto e = fixture.loads.energy();
        const int expectedWork = std::min(depth + 1, 4) * 512 * h * 3 / 4;
        if (now.grains != before.grains || now.water != before.water || now.interface != before.interface ||
            e.external_work != expectedWork || e.potential != now.potential - before.potential ||
            e.thermal != now.heat - before.heat || e.thermal <= 0 ||
            e.external_work != e.potential + e.thermal || e.elastic || e.kinetic || e.surface)
            return false;
        if (depth == 0) {
            if (fixture.cells[original] == SABLE || fixture.cells[newBerm] != SABLE ||
                fixture.labels[neighbour] != unsigned(original) || fixture.labels[newBerm] != unsigned(neighbour) ||
                fixture.water.quantityAt(SABLE, neighbour) != sourceWater ||
                fixture.water.quantityAt(SABLE, newBerm) != liftedWater)
                return false;
        }
    }
    const auto hard = fixture.cells;
    const auto heat = fixture.stats().heat;
    for (int i = 0; i < 32; ++i)
        if (!fixture.apply(bed + 4, direction, 30) || fixture.cells != hard || fixture.stats().heat != heat)
            return false;
    return true;
}

bool wetYield() {
    // At the same height the escape needs no gravitational work. This small
    // load overcomes dry friction but cannot break the wet contacts.
    for (bool wet : {false, true}) {
        Bed b(wet);
        const int edge = site(foot - 1, bed);
        if (b.water.quantityAt(SABLE, edge) || (wet && !b.water.quantityAt(SABLE, site(foot, bed)))) return false;
        b.cells[edge] = AIR;
        if (!b.apply(bed, -1, 144.f / (512 * h)) || (b.cells[edge] == AIR) != wet) return false;
    }
    return true;
}

bool barriers() {
    Bed enclosed(false, true);
    const auto initial = enclosed.cells;
    if (!enclosed.apply(bed, 1, 2) || enclosed.cells != initial || enclosed.loads.energy().external_work) return false;
    enclosed.cells[site(foot, bed + 2)] = AIR;
    if (enclosed.apply(bed, 0, 2)) return false;  // the two-grain layer is falling
    enclosed.cells[site(foot, bed + 2)] = SABLE;
    enclosed.cells[site(foot, bed - 1)] = ROCHE;
    return !enclosed.apply(bed, 0, 2);  // the load is actually on the ceiling
}

bool native(const sbx_engine& e, const int* settings, bool enabled) {
    std::array<std::uint8_t, w * h> initial{};
    for (int y = bed; y < h; ++y) std::fill_n(initial.begin() + y * w, w, SBX_SAND);
    sbx_scene scene{w, h, initial.data(), nullptr, nullptr, 1, enabled ? unsigned(SBX_SAND_FOOTPRINTS) : 0u};
    const auto world = std::unique_ptr<sbx_world, decltype(e.world_destroy)>(e.world_create(&scene, settings), e.world_destroy);
    if (!world || !e.apply_sand_loads || !e.sand_load_energy) return false;
    // The silhouette immediately above the support is permitted; natural
    // rock in the same position is tested separately in barriers().
    const sbx_span shoe{bed - 1, foot, foot + 1, SBX_SPAN_MOVING};
    if (!e.occupy(world.get(), &shoe, 1)) return false;
    const sbx_sand_load invalid[]{
        {-1, 1, bed, 1, 0}, {foot, w + 1, bed, 1, 0}, {foot, foot, bed, 1, 0}, {foot, foot + 1, h, 1, 0},
        {foot, foot + 1, bed, 1, 2}, {foot, foot + 1, bed, std::numeric_limits<float>::quiet_NaN(), 1}
    };
    if (e.apply_sand_loads(world.get(), invalid, 6)) return false;
    const sbx_sand_load step{foot, foot + 1, bed, .5f, 1};
    if (e.apply_sand_loads(world.get(), &step, 1) != int(enabled)) return false;
    std::array<std::uint8_t, w * h> pixels{};
    e.read_materials(world.get(), pixels.data());
    sbx_sand_load_energy energy{};
    sbx_pixel support{};
    if (!e.sand_load_energy(world.get(), &energy) || !e.inspect(world.get(), foot, bed + 1, &support)) return false;
    return std::count(pixels.begin(), pixels.end(), SBX_SAND) == (h - bed) * w &&
           (pixels[bed * w + foot] == SBX_AIR) == enabled &&
           (pixels[(bed - 1) * w + foot + 1] == SBX_SAND) == enabled &&
           energy.external_work == (enabled ? .5 * 512 * h : 0.) &&
           energy.potential == (enabled ? 512. : 0.) && energy.external_work == energy.potential + energy.thermal &&
           (!support.has_state || support.temperature == int(energy.thermal / 64));
}

bool carriedHeat(const sbx_engine& e, const int* settings) {
    std::array<std::uint8_t, w * h> initial{};
    for (int x = foot - 2; x <= foot + 2; ++x) initial[bed * w + x] = SBX_SAND;
    sbx_scene scene{w, h, initial.data(), nullptr, nullptr, 1, SBX_SAND_FOOTPRINTS};
    const auto world = std::unique_ptr<sbx_world, decltype(e.world_destroy)>(e.world_create(&scene, settings), e.world_destroy);
    const sbx_span platform{bed + 1, foot - 3, foot + 4, SBX_SPAN_FIXED};
    const sbx_sand_load step{foot, foot + 1, bed, .5f, 1};
    if (!world || !e.occupy(world.get(), &platform, 1) || !e.apply_sand_loads(world.get(), &step, 1) ||
        !e.occupy(world.get(), nullptr, 0)) return false;
    sbx_sand_load_energy work{};
    if (!e.sand_load_energy(world.get(), &work) || !work.thermal) return false;
    e.step(world.get(), 80);
    int stored = 0;
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x) {
            sbx_pixel grain{};
            if (!e.inspect(world.get(), x, y, &grain)) return false;
            if (grain.temperature && (grain.material != SBX_SAND || y < h - 2)) return false;
            stored += 64 * grain.temperature;
        }
    return stored == work.thermal;
}

}

int main() {
    for (bool wet : {false, true}) for (int direction : {-1, 1}) {
        if (!loadedBed(wet, direction)) {
            std::fprintf(stderr, "footprint: wet=%d, direction=%d\n", wet, direction);
            return 1;
        }
    }
    if (!wetYield()) { std::fputs("footprint: wet yield threshold\n", stderr); return 1; }
    if (!barriers()) { std::fputs("footprint: support or barrier\n", stderr); return 1; }
    sbx_set_thread_count(1);
    const int stateOn[]{1, 0, 0, 0};
    if (!carriedHeat(*sbx_principal_engine(), nullptr) || !carriedHeat(*sbx_margolus_engine(), stateOn)) {
        std::fputs("footprint: heated grain in free fall\n", stderr);
        return 1;
    }
    for (bool on : {false, true}) {
        if (!native(*sbx_principal_engine(), nullptr, on)) return 1;
        for (int state : {0, 1}) for (int tiles : {0, 1})
            for (int surface : {0, 1}) for (int level : {0, 1, 2}) {
                const int settings[]{state, tiles, surface, level};
                if (!native(*sbx_margolus_engine(), settings, on)) return 1;
            }
    }
    return 0;
}
