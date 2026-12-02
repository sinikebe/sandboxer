#pragma once
#include "domain.hpp"
#include <cstdlib>

namespace multi {
inline void require(bool ok, const char *why) {
    if (!ok) {
        std::fprintf(stderr, "%s\n", why);
        std::exit(1);
    }
}
template <class World> void verify(const int *settings = nullptr) {
    const int w = 96, h = 64;
    std::vector<uint8_t> grid(w * h, SBX_AIR);
    for (int y = 40; y < h; ++y)
        for (int x = 0; x < w / 2; ++x)
            grid[y * w + x] = SBX_EAU;
    for (int y = 8; y < 16; ++y)
        for (int x = 10; x < 18; ++x)
            grid[y * w + x] = SBX_SABLE;
    grid[24 * w + 75] = SBX_ROCHE;
    SbxScene scene{w, h, grid.data(), nullptr, nullptr, 1};
    World world(scene, settings);
    const auto initial = world.budget();
    require(initial.water == 48 * 24 * quantum && initial.sand == 64 * quantum, "initialisation des masses");
    world.add(70, 4, 2, SBX_EAU);
    world.add(48, 5, 2, SBX_SABLE);
    const auto injected = world.budget();
    require(injected.water - initial.water == 13 * quantum && injected.sand - initial.sand == 13 * quantum,
            "volume du disque injecté");
    for (int k = 0; k < 600; ++k) {
        world.step();
        if (k % 25 == 0 || k == 599) {
            const auto b = world.budget();
            require(b.water == injected.water && b.sand == injected.sand, "fuite de matière");
            require(std::isfinite(b.energy) && std::abs(b.energy - injected.energy) <=
                                                   1e-8 * std::max(1., std::abs(injected.energy)),
                    "dérive de l'énergie totale");
        }
    }
    std::vector<uint8_t> out(w * h);
    world.draw(out.data());
    int buried = 0, dam = 0;
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x) {
            const auto m = out[y * w + x];
            require(m == world.pixel(x, y).materiau, "désaccord inspecteur et dessin");
            if (y >= h / 2 && m == SBX_SABLE)
                ++buried;
            if (x > w / 2 + 2 && y > h / 2 && m == SBX_EAU)
                ++dam;
        }
    require(buried > 0 && dam > 0 && out[24 * w + 75] == SBX_ROCHE,
            "sédimentation, rupture de barrage ou roche");
    std::printf("600 pas, deux dépôts, eau et sable conservés, énergie relative < 1e-8, barrage et "
                "sédimentation OK\n");
}
} // namespace multi
