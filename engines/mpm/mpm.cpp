#include "world.hpp"
#include "../multiphase/bridge.hpp"
using Engine = multi::Bridge<mpm::World>;
static const SbxPrereglage presets[] = {{"mpm-biphasique", "MPM BIPHASIQUE", nullptr}};
extern "C" const SbxMoteur sbx_moteur_mpm = {
    "mpm-biphasique",
    "MPM BIPHASIQUE",
    SBX_ETAT_LOCAL,
    SBX_TOUS_MATERIAUX,
    SBX_BIT(SBX_EAU) | SBX_BIT(SBX_SABLE),
    0,
    nullptr,
    1,
    presets,
    "points materiels, contrainte elastoplastique et trainee, 72x42 max",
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
    Engine::wake, Engine::occupy, nullptr, nullptr, Engine::storage, Engine::saturation, Engine::wettingEnergy,
    Engine::loadSand, Engine::sandLoadEnergy};
