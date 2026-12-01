#include "../../implementations/lgca-thermique/world.hpp"
#include "../../implementations/multiphase/verify.hpp"
int main() {
    multi::verify<lgca::World>();
    constexpr int w = 12, h = 48;
    std::vector<uint8_t> grid(w * h, SBX_AIR);
    grid[2 * w + 5] = SBX_SABLE;
    SbxScene scene{w, h, grid.data(), nullptr, nullptr, 1};
    lgca::World gas(scene, nullptr);
    const auto initial = gas.budget();
    for (int i = 0; i < 100; ++i) {
        gas.step();
        multi::require(gas.budget().energy == initial.energy,
                       "conservation entière à chaque collision et propagation");
    }
    bool heated = false;
    for (int x = 0; x < w; ++x) {
        const auto p = gas.pixel(x, h - 1);
        heated |= p.materiau == SBX_SABLE && p.temperature > 200;
    }
    multi::require(heated, "conversion de la chute en chaleur après impact");
}
