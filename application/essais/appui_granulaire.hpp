#pragma once
#include "../../engines/multiphase/verify.hpp"

namespace essai {
// Compare the work done *during each load* to independent native inventories.
// The ordinary solver and capillary exchange advance only after that comparison.
template<class World> double profondeurAppui(int width, float pressure, bool wet, double tolerance) {
    constexpr int w = 96, h = 64, surface = 34;
    const int first = (w - width) / 2, end = first + width;
    std::vector<uint8_t> grid(w*h, SBX_AIR), frame(w*h), reference(w*h);
    std::vector<int16_t> temperature(w*h, 0);
    for (int y = 0; y < h; ++y) for (int x = 0; x < w; ++x) {
        if (x < 3 || x >= w-3 || y >= h-4) grid[y*w+x] = SBX_ROCHE;
        else if (y >= surface) grid[y*w+x] = SBX_SABLE;
        else if (wet && y >= surface-5) grid[y*w+x] = SBX_EAU;
    }
    const unsigned flags = SBX_EMPREINTES | (wet ? SBX_ABSORPTION : 0);
    const SbxScene scene{w, h, grid.data(), temperature.data(), nullptr, 1, nullptr, 0, flags};
    World world(scene, nullptr), unloaded(scene, nullptr);
    for (int i = 0; i < 32; ++i) { world.step(); unloaded.step(); }
    auto top = [&](const std::vector<uint8_t> &f, int x) {
        int y = 0;
        while (y < h && f[y*w+x] != SBX_SABLE) ++y;
        return y;
    };
    const auto close = [&](double a, double b) { return std::abs(a-b) <= tolerance; };
    const auto initial = world.budget();
    multi::require(!wet || world.waterStorage().retenue > 0, "le lit humide porte effectivement de l’eau");
    for (int step = 0; step < 32; ++step) {
        world.draw(frame.data());
        std::vector<SbxAppuiSable> span;
        for (int x = first; x < end; ++x) {
            const int y = top(frame, x);
            if (!span.empty() && span.back().y == y) ++span.back().x1;
            else span.push_back({x, x+1, y, pressure, 0});
        }
        const auto old = world.budget();
        const auto water = world.waterStorage();
        const auto before = world.sandLoadEnergy();
        multi::require(world.loadSand(span.data(), int(span.size())) > 0, "appui sur le sable mesuré");
        const auto now = world.budget();
        const auto after = world.sandLoadEnergy();
        const auto wetNow = world.waterStorage();
        const double work = after.external_work - before.external_work;
        multi::require(work >= 0. && close(now.energy - old.energy, work) &&
                            close(now.thermal - old.thermal, after.thermal - before.thermal) &&
                            close(now.potential - old.potential, after.potential - before.potential) &&
                            close(now.kinetic - old.kinetic, after.kinetic - before.kinetic) &&
                            close(now.elastic - old.elastic, after.elastic - before.elastic) &&
                            after.surface == before.surface,
                        "le travail de la semelle rejoint les stocks d’énergie natifs");
        multi::require(now.sand == initial.sand && now.water == initial.water &&
                            water.libre == wetNow.libre && water.retenue == wetNow.retenue,
                        "le sable déplacé emporte les pores sans changer leur remplissage");
        world.step(); unloaded.step();
    }
    const auto work = world.sandLoadEnergy().external_work;
    for (int i = 0; i < 3; ++i) { world.step(); unloaded.step(); }
    multi::require(work > 0 && world.sandLoadEnergy().external_work == work &&
                       unloaded.sandLoadEnergy().external_work == 0,
                   "aucun travail imposé après le retrait du pied");
    world.draw(frame.data()); unloaded.draw(reference.data());
    int total = 0;
    for (int x = first; x < end; ++x) total += top(frame, x) - top(reference, x);
    return double(total) / width;
}

template<class World> void appuiGranulaire(double tolerance) {
    const double light = profondeurAppui<World>(8, .04f, false, tolerance);
    const double heavy = profondeurAppui<World>(8, .15f, false, tolerance);
    const double wet = profondeurAppui<World>(8, .15f, true, tolerance);
    multi::require(heavy > light && wet > 0., "empreinte persistante, plus profonde sous une charge forte");
}
} // namespace essai
