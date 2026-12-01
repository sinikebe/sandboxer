// Experimental active-tile Margolus engine with an exact conservative water
// pressure pass. Kept separate so the other prototypes retain their behavior.
#include "adaptateur_cpp.hpp"
#include "../../implementations/flux-tuile/world.hpp"

#include <cstdio>

using W = flux_tuile::World;

static void statistique(void* p, char* text, int length) {
    const auto* world = static_cast<const W*>(p);
    std::snprintf(text, static_cast<std::size_t>(length), "FLUX %llu  TUILES %.0f%%",
                  static_cast<unsigned long long>(world->transfers()), world->activeTileFraction() * 100.0);
}

static int mode(void* p, int enabled) {
    auto* world = static_cast<W*>(p);
    if (enabled >= 0) world->setPressureEnabled(enabled != 0);
    return world->pressureEnabled();
}

extern "C" const SbxMoteur sbx_moteur_cpp_flux_tuile = {
    "cpp-flux-tuile", "C++ FLUX TUILE", SBX_ETAT_LOCAL | SBX_DETERMINISTE, SBX_TOUS_MATERIAUX,
    SBX_BIT(SBX_EAU) | SBX_BIT(SBX_SABLE), "M PRESSION", "M GRAVITE",
    sbx::creerMonde<W>, sbx::detruireMonde<W>, sbx::avancerMonde<W>, sbx::deposerMonde<W>,
    sbx::materiauxMonde<W>, sbx::inspecterMonde<W>, statistique, mode
};
