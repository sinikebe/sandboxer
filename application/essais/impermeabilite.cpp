#include "configuration.hpp"

#include <algorithm>
#include <cstdio>
#include <memory>
#include <vector>

namespace {
// Same materials and geometry on both runs. A gap wider than a simulated grain
// is the positive control: a frozen or missing material must not pass the test.
bool membrane(const sbx::Configuration &config, int material, bool open) {
    constexpr int w = 641, h = 127, shelf = 79, mid = w / 2;
    std::vector<uint8_t> grid(w * h, SBX_AIR), frame(grid.size());
    for (int x = 0; x < w; ++x)
        if (!open || std::abs(x - mid) > 18)
            grid[shelf * w + x] = SBX_ROCHE;
    for (int y = 16; y < 32; ++y)
        std::fill_n(grid.begin() + y * w + mid - 12, 24, material);
    std::vector<int16_t> temperature(grid.size(), 200);
    std::vector<uint8_t> humidity(grid.size());
    const SbxScene scene{w, h, grid.data(), temperature.data(), humidity.data(), 1};
    const auto &m = *config.moteur;
    std::unique_ptr<void, decltype(m.detruire)> world(config.creer(scene), m.detruire);
    if (!world)
        return false;
    const auto initialWater = m.masse_eau ? m.masse_eau(world.get()) : 0;
    if (m.masse_eau && material == SBX_EAU && initialWater == 0)
        return false;
    bool below = false;
    // The slowest LBM preset needs about 480 ticks to fall from this height.
    // Run the intact wall for the same duration as the open control.
    for (int step = 0; step <= 600; ++step) {
        if (step)
            m.avancer(world.get(), 1);
        m.materiaux(world.get(), frame.data());
        auto leak = std::find(frame.begin() + (shelf + 1) * w, frame.end(), material);
        if ((!open || step == 0) && leak != frame.end()) {
            const auto i = leak - frame.begin();
            std::fprintf(stderr, "%s : %s derrière la roche au pas %d, pixel (%d, %d)\n", config.id().c_str(),
                         material == SBX_EAU ? "eau" : "sable", step, int(i % w), int(i / w));
            return false;
        }
        below |= leak != frame.end();
        if (m.masse_eau && m.masse_eau(world.get()) != initialWater) {
            std::fprintf(stderr, "%s : masse d’eau modifiée au pas %d\n", config.id().c_str(), step);
            return false;
        }
        for (int x = 0; x < w; ++x)
            if (grid[shelf * w + x] == SBX_ROCHE && frame[shelf * w + x] != SBX_ROCHE) {
                std::fprintf(stderr, "%s : roche remplacée au pas %d, x=%d\n", config.id().c_str(), step, x);
                return false;
            }
    }
    if (open && !below)
        std::fprintf(stderr, "%s : %s absent sous l’ouverture\n", config.id().c_str(),
                     material == SBX_EAU ? "eau" : "sable");
    return !open || below;
}
} // namespace

int main() {
    sbx_fixer_fils(1);
    bool ok = true;
    int pairs = 0;
    for (const auto &c : sbx::matrice()) {
        for (int material : {SBX_EAU, SBX_SABLE}) {
            const unsigned required = SBX_BIT(SBX_ROCHE) | SBX_BIT(material);
            if ((c.moteur->materiaux_scene & required) != required)
                continue;
            // Top view: sand is a heap that settles at its angle of repose, it does not pour through a gap.
            if (material == SBX_SABLE && (c.moteur->capacites & SBX_VUE_DESSUS))
                continue;
            ++pairs;
            for (bool open : {false, true})
                ok &= membrane(c, material, open);
        }
    }
    std::printf("%d couples configuration/matière, cloison pleine et cloison ouverte\n", pairs);
    return ok && pairs ? 0 : 1;
}
