#include "world.hpp"
#include "../multiphase/bridge.hpp"
using Engine = multi::Bridge<lgca::World>;
static const SbxPrereglage presets[] = {{"lgca-thermique", "LGCA THERMIQUE", nullptr}};
extern "C" const SbxMoteur sbx_moteur_lgca = {"lgca-thermique",
                                              "LGCA THERMIQUE",
                                              SBX_ETAT_LOCAL | SBX_DETERMINISTE,
                                              SBX_TOUS_MATERIAUX,
                                              SBX_BIT(SBX_EAU) | SBX_BIT(SBX_SABLE),
                                              0,
                                              nullptr,
                                              1,
                                              presets,
                                              "D2Q5 entier, 160x90 max, energie et masse discretes",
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
