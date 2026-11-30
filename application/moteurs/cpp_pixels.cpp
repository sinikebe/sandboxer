// Moteur C++ pixels (« Sable et eau ») : solveur par pixels avec état local
// (implementations/cpp-sdl2).
#include "adaptateur_cpp.hpp"

using W = sandboxer::World;
extern "C" const SbxMoteur sbx_moteur_cpp_pixels = {
    "cpp-pixels", "C++ PIXELS", SBX_ETAT_LOCAL | SBX_DETERMINISTE, SBX_TOUS_MATERIAUX,
    SBX_BIT(SBX_EAU) | SBX_BIT(SBX_SABLE), nullptr, nullptr,
    sbx::creerMonde<W>, sbx::detruireMonde<W>, sbx::avancerMonde<W>, sbx::deposerMonde<W>,
    sbx::materiauxMonde<W>, sbx::inspecterMonde<W>, nullptr, nullptr
};
