// Moteur C++ vases communicants : gravité par pixels, puis transfert de l'eau
// le long de chemins connexes, en portant l'état de chaque particule
// (implementations/vases-communicants).
#include "adaptateur_cpp.hpp"
#include "../../implementations/vases-communicants/world.hpp"

#include <cstdio>

using W = vases::World;
static void statistique(void* p, char* t, int n) {
    std::snprintf(t, std::size_t(n), "TRANSFERTS %llu", static_cast<unsigned long long>(static_cast<W*>(p)->transfers()));
}
static int mode(void* p, int nouveau) {
    auto* w = static_cast<W*>(p);
    if (nouveau >= 0) w->setPressureEnabled(nouveau != 0);
    return w->pressureEnabled();
}
extern "C" const SbxMoteur sbx_moteur_cpp_vases = {
    "cpp-vases", "C++ VASES", SBX_ETAT_LOCAL | SBX_DETERMINISTE, SBX_TOUS_MATERIAUX,
    SBX_BIT(SBX_EAU) | SBX_BIT(SBX_SABLE), "M PRESSION", "M GRAVITE",
    sbx::creerMonde<W>, sbx::detruireMonde<W>, sbx::avancerMonde<W>, sbx::deposerMonde<W>,
    sbx::materiauxMonde<W>, sbx::inspecterMonde<W>, statistique, mode
};
