// Moteur Pixels : solveur par pixels avec état local (implementations/cpp-sdl2)
// et un réglage de mise à niveau de l'eau (issue #33) :
//   niveau   aucun / vases   à chaud   vases communicants : l'eau suit des chemins
//                                      connexes en portant l'état de chaque particule
//                                      (implementations/vases-communicants)
// Il remplace deux anciens moteurs, qui restent disponibles comme préréglages et
// donnent la même grille qu'avant : cpp-pixels (aucun) et cpp-vases (vases).
#include "sbx_moteur.h"
#include "../../implementations/vases-communicants/world.hpp"

#include <cstdio>
#include <cstring>
#include <new>

namespace {

using W = vases::World;
using sandboxer::Material;

void* creer(const SbxScene* s, const int* valeurs) {
    const int niveau = valeurs ? valeurs[0] : 0;
    if (niveau < 0 || niveau > 1) return nullptr;
    W* w = nullptr;
    try {
        w = new W(s->largeur, s->hauteur);
    } catch (const std::bad_alloc&) {
        return nullptr;
    }
    for (int y = 0; y < s->hauteur; ++y)
        for (int x = 0; x < s->largeur; ++x) {
            const std::size_t i = std::size_t(y) * s->largeur + x;
            const auto m = static_cast<Material>(s->materiaux[i] & 3);
            if (m == Material::Air && s->temperature[i] == 0 && s->humidite[i] == 0) continue;
            w->set(x, y, m, {s->temperature[i], s->humidite[i]});
        }
    w->setPressureEnabled(niveau != 0);
    return w;
}
void detruire(void* p) { delete static_cast<W*>(p); }
void avancer(void* p, int n) { auto* w = static_cast<W*>(p); for (int i = 0; i < n; ++i) w->step(); }
void deposer(void* p, int cx, int cy, int r, int m) {
    auto* w = static_cast<W*>(p);
    if (m < SBX_EAU || m > SBX_ROCHE) return;
    const auto mat = static_cast<Material>(m);
    const auto temperature = static_cast<std::int16_t>(m == SBX_SABLE ? 220 : 180);
    for (int dy = -r; dy <= r; ++dy)
        for (int dx = -r; dx <= r; ++dx) {
            const int x = cx + dx, y = cy + dy;
            if (x < 0 || y < 0 || x >= w->width() || y >= w->height() || dx * dx + dy * dy > r * r) continue;
            if (w->at(x, y) == Material::Air) w->set(x, y, mat, {temperature, 0});
        }
}
void materiaux(void* p, std::uint8_t* out) {
    const auto& c = static_cast<W*>(p)->cells();
    std::memcpy(out, c.data(), c.size());
}
int inspecter(void* p, int x, int y, SbxPixel* px) {
    auto* w = static_cast<W*>(p);
    if (x < 0 || y < 0 || x >= w->width() || y >= w->height()) return 0;
    const auto st = w->state(x, y);
    px->materiau = static_cast<std::uint8_t>(w->at(x, y));
    px->a_etat = 1;
    px->temperature = st.temperature;
    px->humidite = st.humidity;
    return 1;
}
void statistique(void* p, char* t, int n) {
    auto* w = static_cast<W*>(p);
    if (w->pressureEnabled())
        std::snprintf(t, std::size_t(n), "TRANSFERTS %llu", static_cast<unsigned long long>(w->transfers()));
    else if (n > 0) t[0] = 0;
}
int reglage(void* p, int i, int v) {
    auto* w = static_cast<W*>(p);
    if (i != 0) return -1;
    if (v == 0 || v == 1) w->setPressureEnabled(v != 0);
    return w->pressureEnabled();
}

const char* const NIVEAUX[] = {"aucun", "vases"};
const char* const L_NIVEAUX[] = {"AUCUN", "VASES COMMUNICANTS"};
const SbxReglage REGLAGES[] = {{"niveau", "MISE A NIVEAU", 2, NIVEAUX, L_NIVEAUX, 1}};
const int V_PIXELS[] = {0}, V_VASES[] = {1};
const SbxPrereglage PREREGLAGES[] = {
    {"cpp-pixels", "C++ PIXELS", V_PIXELS},
    {"cpp-vases", "C++ VASES", V_VASES},
};

} // namespace

extern "C" const SbxMoteur sbx_moteur_pixels = {
    "pixels", "PIXELS", SBX_ETAT_LOCAL | SBX_DETERMINISTE, SBX_TOUS_MATERIAUX,
    SBX_BIT(SBX_EAU) | SBX_BIT(SBX_SABLE), 1, REGLAGES, 2, PREREGLAGES,
    "vases : 8 transferts par pas au plus",
    creer, detruire, avancer, deposer, materiaux, inspecter, statistique, reglage
};
