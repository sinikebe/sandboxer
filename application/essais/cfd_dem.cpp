#include "../../implementations/cfd-dem/world.hpp"
#include "../../implementations/multiphase/verify.hpp"
int main() {
    for (int coupling : {0, 1})
        multi::verify<cfd::World>(&coupling);
    std::vector<uint8_t> air(224 * 128, SBX_AIR);
    SbxScene scene{224, 128, air.data(), nullptr, nullptr, 1};
    cfd::World world(scene, nullptr);
    world.add(100, 50, 4, SBX_EAU);
    multi::require(world.budget().water == 49 * multi::quantum, "pinceau sur plusieurs pixels d'une maille");
}
