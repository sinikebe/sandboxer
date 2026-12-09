#include "world.hpp"
#include "../multiphase/bridge.hpp"

using Engine = multi::Bridge<cfd::World, &cfd::World::canOccupy, &cfd::World::displacementMaterial>;
static const char *const values[] = {"resolu", "moyenne"};
static const char *const labels[] = {"RESOLU", "MOYENNE"};
static const SbxReglage settings[] = {{"couplage", "COUPLAGE", 2, values, labels, 0}};
static const int resolved[] = {0}, averaged[] = {1};
static const SbxPrereglage presets[] = {{"cfd-dem-resolu", "GRAINS RESOLUS", resolved},
                                        {"cfd-dem-moyenne", "POROSITE MOYENNEE", averaged}};
extern "C" const SbxMoteur sbx_moteur_cfd_dem = {
    "cfd-dem",
    "CFD-DEM",
    SBX_ETAT_LOCAL | SBX_MILIEU_POREUX,
    SBX_TOUS_MATERIAUX,
    SBX_BIT(SBX_EAU) | SBX_BIT(SBX_SABLE),
    1,
    settings,
    2,
    presets,
    "VOF acoustique : resolu 112x64 max, moyenne 48x28 max, trainee Ergun",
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
