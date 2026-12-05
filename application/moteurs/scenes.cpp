#include "scenes.hpp"
#include "../../implementations/cpp-sdl2/sand-scene.hpp"
#include "../../prototypes/claude/c/sim.h"

#include <algorithm>
#include <cstring>

namespace sbx {
namespace {

using sandboxer::Material;

// Grille minimale qui accepte les générateurs de scènes C++ existants (fillDune).
struct Grille {
    Scene& s;
    int width() const { return s.largeur; }
    int height() const { return s.hauteur; }
    Material at(int x, int y) const { return static_cast<Material>(s.materiaux[std::size_t(y) * s.largeur + x]); }
    void set(int x, int y, Material m, sandboxer::State = {}) { s.materiaux[std::size_t(y) * s.largeur + x] = std::uint8_t(m); }
};

// Recopie une scène écrite pour la grille de sim.h (prototypes Claude).
template<class F>
void depuisSim(Scene& s, F remplir) {
    std::vector<std::uint8_t> mem(TAILLE_GRILLE(s.largeur, s.hauteur));
    grille g;
    grille_vide(&g, s.largeur, s.hauteur, mem.data());
    remplir(&g);
    for (int y = 0; y < s.hauteur; ++y)
        std::memcpy(&s.materiaux[std::size_t(y) * s.largeur], cellule(&g, 0, y), std::size_t(s.largeur));
}

void besoin(Scene& s) { depuisSim(s, [](grille* g) { scene_demo(g); }); }
void nuage(Scene& s) { const auto graine = s.graine; depuisSim(s, [graine](grille* g) { scene_active(g, graine); }); }
void chute(Scene& s) { Grille g{s}; sandboxer::fillDune(g); }

void barrage(Scene& s) {
    const int w = s.largeur, h = s.hauteur;
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x)
            s.materiaux[std::size_t(y) * w + x] = y >= h - h / 12 ? SBX_SABLE : (x < w / 4 && y >= h / 4) ? SBX_EAU : SBX_AIR;
}

// Deux berges en pente douce et un gué. Les mêmes points sont fournis à
// tous les moteurs, même quand leur maillage physique est plus grossier.
void berge(Scene& s) {
    for (int x = 0; x < s.largeur; ++x) {
        const double u = double(x) / std::max(1, s.largeur - 1);
        const double creux = std::clamp(std::min((u - .25) / .16, (.79 - u) / .15), 0., 1.);
        const int sol = int((.68 + .14 * creux) * (s.hauteur - 1));
        for (int y = std::min(sol, (s.hauteur - 1) * 75 / 100); y < s.hauteur; ++y)
            s.materiaux[std::size_t(y) * s.largeur + x] = y >= sol ? SBX_SABLE : SBX_EAU;
    }
}

void personnages(Scene& s) {
    berge(s);
    const auto point = [&](int x, int y) {
        return SbxPoint{(s.largeur - 1) * x / 100, (s.hauteur - 1) * y / 100};
    };
    const auto taille = [&](int pourcent) { return std::max(1, s.hauteur * pourcent / 100); };
    s.parcours = {
        {SBX_HUMAIN, taille(4), taille(10), 2, -1, {point(10, 67), point(90, 67)}},
        {SBX_GRENOUILLE, taille(6), taille(4), 2, -1, {point(20, 67), point(83, 67)}},
        {SBX_LIBELLULE, taille(8), taille(4), 4, 2,
         {point(16, 36), point(47, 49), point(56, 90), point(85, 39)}},
    };
}

// Tube en U des vases communicants (implementations/vases-communicants/scene.cpp).
void tubeU(Scene& s, bool ferme) {
    const int w = s.largeur, h = s.hauteur;
    auto set = [&](int x, int y, int m) { s.materiaux[std::size_t(y) * w + x] = std::uint8_t(m); };
    const int left = w / 8, right = w - left;
    const int innerLeft = w / 3, innerRight = w - innerLeft;
    const int top = h / 9, bottom = h * 7 / 8, bridge = h * 7 / 10;
    const int wall = std::max(1, h / 45);
    for (int y = top; y < std::min(h, bottom + wall); ++y) {
        for (int x = left; x < right; ++x) {
            const bool outer = x < left + wall || x >= right - wall || y >= bottom;
            const bool insideDivider = x >= innerLeft && x < innerRight;
            const bool inner = insideDivider && y < bridge &&
                (y >= bridge - wall || x < innerLeft + wall || x >= innerRight - wall);
            const bool plug = ferme && x >= w / 2 && x < w / 2 + wall && y >= bridge;
            if (outer || inner || plug) { set(x, y, SBX_ROCHE); continue; }
            const int surface = x < innerLeft ? h / 4 : (x >= innerRight ? h * 3 / 5 : bridge);
            if (y >= surface) set(x, y, SBX_EAU);
        }
    }
}
void uOuvert(Scene& s) { tubeU(s, false); }
void uFerme(Scene& s) { tubeU(s, true); }

// État initial commun (repris de implementations/margolus-etat/scene.cpp) :
// un gradient de température horizontal et l'humidité de l'air selon la hauteur.
void etatInitial(Scene& s) {
    const int w = s.largeur, h = s.hauteur;
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x) {
            const std::size_t i = std::size_t(y) * w + x;
            const int m = s.materiaux[i];
            const int base = m == SBX_SABLE ? 220 : 180;
            s.temperature[i] = static_cast<std::int16_t>(base + 40 * x / w);
            s.humidite[i] = static_cast<std::uint8_t>(m == SBX_AIR ? 20 + 60 * y / h : 0);
        }
}

} // namespace

unsigned Scene::materiauxPresents() const {
    unsigned bits = 0;
    for (auto m : materiaux) bits |= SBX_BIT(m & 3);
    return bits;
}

const std::vector<DefinitionScene>& scenes() {
    static const std::vector<DefinitionScene> liste = {
        {"besoin", "BESOIN", besoin},
        {"chute", "CHUTE DE SABLE", chute},
        {"nuage", "NUAGE DENSE", nuage},
        {"barrage", "BARRAGE", barrage},
        {"u-ouvert", "U OUVERT", uOuvert},
        {"u-ferme", "U FERME", uFerme},
        {"personnages", "PERSONNAGES", personnages},
    };
    return liste;
}

const DefinitionScene* trouverScene(const std::string& id) {
    for (const auto& d : scenes()) if (id == d.id) return &d;
    return nullptr;
}

const DefinitionScene* trouverSceneBanc(const std::string& id) {
    // Une berge identique, sans parcours, pour isoler le coût des personnages.
    static const DefinitionScene temoin{"personnages-temoin", "BERGE TEMOIN", berge};
    return id == temoin.id ? &temoin : trouverScene(id);
}

Scene construireScene(const DefinitionScene& def, int largeur, int hauteur, std::uint32_t graine) {
    Scene s;
    s.largeur = largeur; s.hauteur = hauteur; s.graine = graine;
    const std::size_t n = std::size_t(largeur) * hauteur;
    s.materiaux.assign(n, SBX_AIR);
    s.temperature.assign(n, 0);
    s.humidite.assign(n, 0);
    def.remplir(s);
    etatInitial(s);
    return s;
}

unsigned incompatibilites(const Scene& scene, const SbxMoteur& moteur) {
    return scene.materiauxPresents() & ~moteur.materiaux_scene;
}

std::string decrireIncompatibilites(const SbxMoteur& moteur, unsigned manquants) {
    static const char* noms[] = {"L AIR", "L EAU", "LE SABLE", "LA ROCHE"};
    std::string t;
    for (int m = 0; m < SBX_NB_MATERIAUX; ++m) {
        if (!(manquants & SBX_BIT(m))) continue;
        if (!t.empty()) t += " ET ";
        t += noms[m];
    }
    if (t.empty()) return t;
    return std::string(moteur.nom) + " NE GERE PAS " + t + " : REMPLACE PAR DE L AIR";
}

std::uint32_t empreinte(const std::uint8_t* m, std::size_t n) {
    std::uint32_t e = 2166136261u;
    for (std::size_t i = 0; i < n; ++i) { e ^= m[i]; e *= 16777619u; }
    return e;
}

std::uint32_t empreinteEtat(const SbxMoteur& moteur, void* monde, int largeur, int hauteur) {
    if (!(moteur.capacites & SBX_ETAT_LOCAL) || !moteur.inspecter) return 0;
    bool avecEtat = false;
    std::uint32_t e = 2166136261u;
    for (int y = 0; y < hauteur; ++y)
        for (int x = 0; x < largeur; ++x) {
            SbxPixel p{};
            if (moteur.inspecter(monde, x, y, &p) && p.a_etat) avecEtat = true;
            else p = {};
            const auto t = static_cast<std::uint16_t>(p.temperature);
            const std::uint8_t octets[] = {std::uint8_t(t), std::uint8_t(t >> 8), p.humidite};
            for (auto b : octets) { e ^= b; e *= 16777619u; }
        }
    return avecEtat ? e : 0;
}

} // namespace sbx
