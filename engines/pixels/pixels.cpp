// Moteur Pixels : solveur par pixels avec état local (implementations/cpp-sdl2)
// et un réglage de mise à niveau de l'eau (issues #33 et #44) :
//   niveau   aucun / nappes / vases   à chaud
// Dans chaque nappe d'eau connexe, une passe déplace l'eau des surfaces hautes
// vers les places libres plus basses (implementations/vases-communicants), au
// même débit que la passe « union » de Margolus :
//   nappes   le pixel d'eau de la surface haute saute à la place basse, avec
//            sa température et son humidité ;
//   vases    vases communicants : chaque particule d'un chemin connexe dans
//            l'eau avance d'une case et garde son état.
// Sans la passe (aucun), l'eau ne s'aplanit que par sa surface, très lentement.
// Préréglages : cpp-pixels (nappes) et cpp-vases (vases).
#include "sillage_pixels.hpp"
#include "volumes_cellules.h"
#include "vases-communicants/world.hpp"

#include <cstdio>
#include <cstring>
#include <new>

namespace {

struct W : vases::World {
    using vases::World::World;
    SbxVolumesCellules* volumes = nullptr;
    ~W() { sbx_liberer_volumes(volumes); }
};
using sandboxer::Material;

void* creer(const SbxScene* s, const int* valeurs) {
    // Sans valeurs : le premier préréglage, cpp-pixels (nappes).
    const int niveau = valeurs ? valeurs[0] : static_cast<int>(W::Levelling::Sheets);
    if (niveau < 0 || niveau > 2) return nullptr;
    W* w = nullptr;
    try {
        w = new W(s->largeur, s->hauteur, (s->interactions & SBX_ABSORPTION) != 0,
                  (s->interactions & SBX_EMPREINTES) != 0);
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
    w->setLevelling(static_cast<W::Levelling>(niveau));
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
int occuper(void* p, const SbxBande* b, int n) {
    auto& w = *static_cast<W*>(p);
    static const SbxAccesCellules acces{
        [](void* p, int i) {
            auto& w = *static_cast<W*>(p);
            return int(w.cells()[i]);
        },
        [](void* p, int i, int j) {
            auto& w = *static_cast<W*>(p);
            w.moveToAir(i, j);
        },
        [](void* p, int i, int bloque) {
            auto& w = *static_cast<W*>(p);
            const int x = i % w.width(), y = i / w.width();
            w.set(x, y, bloque ? Material::Rock : Material::Air, w.state(x, y));
        }};
    return sbx_volumes_cellules(&w.volumes, w.width(), w.height(), b, n, &acces, p);
}
void remuer(void* p, const SbxContactEau* contacts, int n) {
    auto& w = *static_cast<W*>(p);
    for (int i = 0; i < n; ++i)
        sbx::sillagePixels(w.width(), w.height(), contacts[i],
            [&](int x, int y) { return int(w.at(x, y)); },
            [&](int x, int y, int nx, int ny) {
                w.moveToAir(y * w.width() + x, ny * w.width() + nx);
            });
}
void materiaux(void* p, std::uint8_t* out) {
    const auto& c = static_cast<W*>(p)->cells();
    std::memcpy(out, c.data(), c.size());
    sbx_marquer_corps(static_cast<W*>(p)->volumes, out);
}
int inspecter(void* p, int x, int y, SbxPixel* px) {
    auto* w = static_cast<W*>(p);
    if (x < 0 || y < 0 || x >= w->width() || y >= w->height()) return 0;
    if (sbx_case_occupee(w->volumes, y*w->width()+x)) { *px = {SBX_CORPS,0,0,0}; return 1; }
    const auto st = w->state(x, y);
    px->materiau = static_cast<std::uint8_t>(w->at(x, y));
    px->a_etat = 1;
    px->temperature = w->gravity().localTemperature(x, y);
    px->humidite = st.humidity;
    px->saturation = w->gravity().saturation(y * w->width() + x);
    return 1;
}
int bilanEauSable(void* p, SbxEauSable* bilan) {
    if (!bilan) return 0;
    static_cast<W*>(p)->gravity().waterStorage(bilan->libre, bilan->retenue);
    bilan->unites_par_masse = 1;
    return 1;
}
std::int64_t masseEau(void* p) {
    SbxEauSable bilan{};
    bilanEauSable(p, &bilan);
    return bilan.libre + bilan.retenue;
}
int energieMouillage(void* p, SbxEnergieMouillage* out) {
    if (!out) return 0;
    *out = static_cast<W*>(p)->gravity().wettingEnergy();
    return 1;
}
int appuyerSable(void* p, const SbxAppuiSable* appuis, int n) {
    auto* w = static_cast<W*>(p);
    return w->applySandLoads(appuis,n,w->volumes,sbx_case_occupee);
}
int energieAppuis(void* p, SbxEnergieAppui* out) {
    if (!out) return 0;
    *out = static_cast<W*>(p)->gravity().loadEnergy();
    return 1;
}
int energieTransport(void* p, SbxEnergieTransport* out) {
    if (!out) return 0;
    *out = static_cast<W*>(p)->gravity().transportEnergy();
    return 1;
}
void saturationsSable(void* p, std::uint8_t* out) {
    static_cast<W*>(p)->gravity().saturations(out);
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
    if (v >= 0 && v <= 2 && v != static_cast<int>(w->levelling())) w->setLevelling(static_cast<W::Levelling>(v));
    return static_cast<int>(w->levelling());
}

const char* const NIVEAUX[] = {"aucun", "nappes", "vases"};
const char* const L_NIVEAUX[] = {"AUCUN", "NAPPES", "VASES COMMUNICANTS"};
const SbxReglage REGLAGES[] = {{"niveau", "MISE A NIVEAU", 3, NIVEAUX, L_NIVEAUX, 1}};
const int V_PIXELS[] = {1}, V_VASES[] = {2};
const SbxPrereglage PREREGLAGES[] = {
    {"cpp-pixels", "C++ PIXELS", V_PIXELS},
    {"cpp-vases", "C++ VASES", V_VASES},
};

} // namespace

extern "C" const SbxMoteur sbx_moteur_pixels = {
    "pixels", "PIXELS", SBX_ETAT_LOCAL | SBX_DETERMINISTE, SBX_TOUS_MATERIAUX,
    SBX_BIT(SBX_EAU) | SBX_BIT(SBX_SABLE), 1, REGLAGES, 2, PREREGLAGES,
    "nappes et vases : periode 4, debit 1/8 ; passe suspendue au repos",
    creer, detruire, avancer, deposer, materiaux, inspecter, statistique, reglage, masseEau, nullptr, nullptr, remuer, occuper,
    nullptr, nullptr, bilanEauSable, saturationsSable, energieMouillage, appuyerSable, energieAppuis, energieTransport
};
