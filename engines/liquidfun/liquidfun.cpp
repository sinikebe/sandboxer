#include "world.hpp"
#include "../multiphase/bridge.hpp"
using Engine = multi::Bridge<liquid::World>;
static void stats(void *ptr, char *text, int size) {
    auto &world = *static_cast<liquid::World *>(ptr);
    const auto b = world.budget();
    if (world.refusedBrushes()) {
        std::snprintf(text, size, "LIMITE DU PINCEAU (%zu DEPOTS REFUSES)  EAU %.2f  SABLE %.2f",
                      world.refusedBrushes(), double(b.water) / multi::quantum,
                      double(b.sand) / multi::quantum);
        return;
    }
    std::snprintf(text, size,
                  "EAU %.2f SABLE %.2f E %.6g CHALEUR AMORT. EAU %.5g PARTICULES EAU %d GRAINS %zu",
                  double(b.water) / multi::quantum, double(b.sand) / multi::quantum, b.energy,
                  world.dampingHeat(), world.waterParticleCount(), world.grainCount());
}
static const SbxPrereglage presets[] = {{"liquidfun", "LIQUIDFUN", nullptr}};
extern "C" const SbxMoteur sbx_moteur_lf = {
    "liquidfun",
    "LIQUIDFUN (72X42 MAX)",
    SBX_ETAT_LOCAL | SBX_MILIEU_POREUX,
    SBX_TOUS_MATERIAUX,
    SBX_BIT(SBX_EAU) | SBX_BIT(SBX_SABLE),
    0,
    nullptr,
    1,
    presets,
    "LiquidFun 1.1.0 pour l'eau, grains anguleux Box2D avec frottement, 72x42 max",
    Engine::create,
    Engine::destroy,
    Engine::step,
    Engine::add,
    Engine::draw,
    Engine::inspect,
    stats,
    nullptr,
    Engine::water,
    Engine::grid,
    Engine::sand,
    Engine::wake, Engine::occupy, nullptr, nullptr, Engine::storage, Engine::saturation,
    Engine::wettingEnergy, Engine::loadSand, Engine::sandLoadEnergy};
