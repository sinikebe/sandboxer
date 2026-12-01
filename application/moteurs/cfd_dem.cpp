#include "../../implementations/cfd-dem/world.hpp"
#include "../../implementations/multiphase/bridge.hpp"

using Engine = multi::Bridge<cfd::World>;
static const SbxPrereglage presets[] = {{"cfd-dem-resolu", "GRAINS RESOLUS", nullptr}};
extern "C" const SbxMoteur sbx_moteur_cfd_dem = {"cfd-dem",
                                                 "CFD-DEM",
                                                 SBX_ETAT_LOCAL | SBX_MILIEU_POREUX,
                                                 SBX_TOUS_MATERIAUX,
                                                 SBX_BIT(SBX_EAU) | SBX_BIT(SBX_SABLE),
                                                 0,
                                                 nullptr,
                                                 1,
                                                 presets,
                                                 "VOF acoustique 112x64 max, disques DEM, air ambiant",
                                                 Engine::create,
                                                 Engine::destroy,
                                                 Engine::step,
                                                 Engine::add,
                                                 Engine::draw,
                                                 Engine::inspect,
                                                 Engine::stats,
                                                 nullptr,
                                                 Engine::water};
