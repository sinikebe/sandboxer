// Moteur C++ Margolus avec état local et tuiles actives de 32 × 32
// (implementations/margolus-etat).
#include "adaptateur_cpp.hpp"
#include "../../implementations/margolus-etat/world.hpp"

#include <cstdio>

using W = margolus::World;
static void statistique(void* p, char* t, int n) {
    std::snprintf(t, std::size_t(n), "TUILES VISITEES %.1f%%", 100 * static_cast<W*>(p)->activeTileFraction());
}
static int mode(void* p, int nouveau) {
    auto* w = static_cast<W*>(p);
    if (nouveau >= 0) w->setTiled(nouveau != 0);
    return w->tiled();
}
extern "C" const SbxMoteur sbx_moteur_cpp_margolus_etat = {
    "cpp-margolus-etat", "C++ MARGOLUS ETAT", SBX_ETAT_LOCAL | SBX_DETERMINISTE, SBX_TOUS_MATERIAUX,
    SBX_BIT(SBX_EAU) | SBX_BIT(SBX_SABLE), "M TUILES ACTIVES", "M GRILLE ENTIERE",
    sbx::creerMonde<W>, sbx::detruireMonde<W>, sbx::avancerMonde<W>, sbx::deposerMonde<W>,
    sbx::materiauxMonde<W>, sbx::inspecterMonde<W>, statistique, mode
};
