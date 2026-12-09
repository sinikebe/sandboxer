#include "world.hpp"
#include "../multiphase/bridge.hpp"
using Engine = multi::Bridge<gic::World>;
static const SbxPrereglage presets[] = {{"granule-in-cell", "GRANULE-IN-CELL", nullptr}};
extern "C" const SbxMoteur sbx_moteur_gic = {
    "granule-in-cell",
    "GRANULE-IN-CELL",
    SBX_ETAT_LOCAL | SBX_MILIEU_POREUX,
    SBX_TOUS_MATERIAUX,
    SBX_BIT(SBX_EAU) | SBX_BIT(SBX_SABLE),
    0,
    nullptr,
    1,
    presets,
    "eau PIC, DEM, projection a porosite variable 72x42 max, 14 iterations",
    Engine::create,
    Engine::destroy,
    Engine::step,
    Engine::add,
    Engine::draw,
    Engine::inspect,
    Engine::stats,
    nullptr,
    Engine::water,
    Engine::grid,
    Engine::sand,
    Engine::wake, Engine::occupy, nullptr, nullptr, Engine::storage, Engine::saturation,
    Engine::wettingEnergy, Engine::loadSand, Engine::sandLoadEnergy};
