#include "../../implementations/liquidfun/world.hpp"
#include "../../implementations/multiphase/verify.hpp"
int main() {
    multi::verify<liquid::World>();
    constexpr int w = 32, h = 32;
    std::vector<uint8_t> grid(w * h, SBX_AIR);
    for (int y = 16; y < h; ++y)
        for (int x = 0; x < w; ++x)
            grid[y * w + x] = SBX_EAU;
    for (int y = 2; y < 6; ++y)
        for (int x = 12; x < 16; ++x)
            grid[y * w + x] = SBX_SABLE;
    SbxScene scene{w, h, grid.data(), nullptr, nullptr, 1};
    liquid::World world(scene, nullptr);
    const double energy = world.budget().energy;
    for (int i = 0; i < 300; ++i)
        world.step();
    multi::require(world.dampingHeat() > 0 && std::isfinite(world.dampingHeat()),
                   "dissipation des contacts natifs");
    multi::require(std::abs(world.budget().energy - energy) < 1e-8 * energy, "travail local des contacts");
}
