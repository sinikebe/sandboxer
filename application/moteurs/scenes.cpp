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
void remplirBerge(Scene& s, int hauteur) {
    if (hauteur == 0) return;
    for (int x = 0; x < s.largeur; ++x) {
        const double u = double(x) / std::max(1, s.largeur - 1);
        const double creux = std::clamp(std::min((u - .25) / .16, (.79 - u) / .15), 0., 1.);
        const int sol = int((.68 + .14 * creux) * (hauteur - 1));
        for (int y = std::min(sol, (hauteur - 1) * 75 / 100); y < hauteur; ++y)
            s.materiaux[std::size_t(y) * s.largeur + x] = y >= sol ? SBX_SABLE : SBX_EAU;
    }
}

SbxPoint auPourcent(const Scene& s, int hauteur, int x, int y) {
    return {(s.largeur - 1) * x / 100, (hauteur - 1) * y / 100};
}

SbxParcours volLibellule(const Scene& s, int hauteur, const SbxPoint (&volEnPourcent)[4]) {
    SbxParcours vol{SBX_LIBELLULE, std::max(1, hauteur * 8 / 100), std::max(1, hauteur * 4 / 100), 4, 2, {}};
    for (int i = 0; i < vol.nb_points; ++i)
        vol.points[i] = auPourcent(s, hauteur, volEnPourcent[i].x, volEnPourcent[i].y);
    return vol;
}

void ajouterParcoursBerge(Scene& s, int hauteur, int departGrenouille,
                         const SbxPoint (&volEnPourcent)[4]) {
    const auto taille = [&](int pourcent) { return std::max(1, hauteur * pourcent / 100); };
    const auto point = [&](int x, int y) { return auPourcent(s, hauteur, x, y); };
    s.parcours = {
        {SBX_HUMAIN, taille(4), taille(10), 2, -1, {point(10, 67), point(90, 67)}},
        {SBX_GRENOUILLE, taille(6), taille(4), 2, -1, {point(departGrenouille, 67), point(83, 67)}},
        volLibellule(s, hauteur, volEnPourcent),
    };
}

void berge(Scene& s) { remplirBerge(s, s.hauteur); }
void personnages(Scene& s) {
    berge(s);
    ajouterParcoursBerge(s, s.hauteur, 20, {{16, 36}, {47, 49}, {56, 90}, {85, 39}});
}

// Tube en U des vases communicants (implementations/vases-communicants/scene.cpp).
void tubeU(Scene& s, int x0, int y0, int w, int h, int wall, bool ferme) {
    auto set = [&](int x, int y, int m) { s.materiaux[std::size_t(y0 + y) * s.largeur + x0 + x] = std::uint8_t(m); };
    const int left = w / 8, right = w - left;
    const int innerLeft = w / 3, innerRight = w - innerLeft;
    const int top = h / 9, bottom = h * 7 / 8, bridge = h * 7 / 10;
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
void uOuvert(Scene& s) { tubeU(s, 0, 0, s.largeur, s.hauteur, std::max(1, s.hauteur / 45), false); }
void uFerme(Scene& s) { tubeU(s, 0, 0, s.largeur, s.hauteur, std::max(1, s.hauteur / 45), true); }

int hauteurPaysage(const Scene& s) { return s.hauteur - s.hauteur * 2 / 5; }

void decorConfluence(Scene& s) {
    const int w = s.largeur, h = hauteurPaysage(s);
    remplirBerge(s, h);
    auto pixel = [&](int x, int y) -> std::uint8_t& { return s.materiaux[std::size_t(y) * w + x]; };
    const auto graine = hash32(s.graine + 0x51u);
    const auto bruit = [&](int x, int y) { return hash32((std::uint32_t(y) * w + x) ^ graine); };

    // Un réservoir sans vanne se déverse de la rive droite vers le gué.
    for (int y = h / 4; y < h; ++y)
        for (int x = w * 85 / 100; x < w; ++x)
            if (pixel(x, y) == SBX_AIR) pixel(x, y) = SBX_EAU;

    // Nuage mêlé au-dessus de la rive gauche et chute de sable seule au-dessus de l'eau.
    const int cx = w * 29 / 100, cy = h / 4;
    const int rx = std::max(1, w * 14 / 100), ry = std::max(1, h * 16 / 100);
    // Tester l'ellipse en entiers pour inclure les mêmes pixels sur chaque plateforme.
    const std::int64_t produitRayons = std::int64_t(rx) * ry;
    for (int y = std::max(0, cy - ry); y < std::min(h, cy + ry + 1); ++y) {
        const std::int64_t dy = std::int64_t(y - cy) * rx;
        for (int x = std::max(0, cx - rx); x < std::min(w, cx + rx + 1); ++x) {
            const std::int64_t dx = std::int64_t(x - cx) * ry;
            if (dx * dx + dy * dy > produitRayons * produitRayons) continue;
            const auto r = bruit(x, y) % 10;
            pixel(x, y) = r < 4 ? SBX_SABLE : r < 7 ? SBX_EAU : SBX_AIR;
        }
    }
    const int jet = w * 55 / 100, depart = h / 3, fin = h * 2 / 3;
    for (int y = depart; y < fin; ++y) {
        const int rayon = 1 + (y - depart) * (w / 45) / (fin - depart);
        for (int x = std::max(0, jet - rayon); x < std::min(w, jet + rayon + 1); ++x)
            if (bruit(x, y) % 5 == 0) pixel(x, y) = SBX_SABLE;
    }

    // Une dalle sépare le bassin des deux tubes. L'épaisseur correspond à
    // environ une maille sur la grille physique de 48 × 27 au format 16:9.
    const int paroi = std::max(1, std::min(s.hauteur / 24, w / 40));
    std::fill(s.materiaux.begin() + std::size_t(std::max(0, h - paroi)) * w,
              s.materiaux.begin() + std::size_t(h) * w, SBX_ROCHE);
    const int largeurTube = w / 2, hauteurTube = s.hauteur - h;
    tubeU(s, 0, h, largeurTube, hauteurTube, paroi, false);
    tubeU(s, w - largeurTube, h, largeurTube, hauteurTube, paroi, true);
}

void confluence(Scene& s) {
    decorConfluence(s);
    // La grenouille part du gué, hors de la colonne de chute du nuage.
    // La libellule décolle à droite du jet puis redescend effleurer l'eau.
    ajouterParcoursBerge(s, hauteurPaysage(s), 45, {{76, 31}, {47, 12}, {64, 88}, {81, 39}});
}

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

// Réserves au chargement uniquement. Le front humide en altitude ne contient
// aucune goutte. La vapeur provient d'air plus chaud arrivé dans le paysage.
void climatConfluence(Scene& s) {
    etatInitial(s);
    auto climat = std::make_shared<ClimatInitial>();
    const int w = s.largeur, h = hauteurPaysage(s);
    climat->retenue.resize(s.materiaux.size());
    climat->vapeur.resize(s.materiaux.size());
    for (int x = 0; x < w; ++x) {
        int profondeur = 0;
        for (int y = 0; y < s.hauteur; ++y) {
            const auto i = std::size_t(y) * w + x;
            if (s.materiaux[i] == SBX_AIR) {
                profondeur = 0;
                // Air ambiant à 18–22 °C. Le front est plus humide au centre.
                const int dx = std::abs(100 * x / w - 68), dy = std::abs(100 * y / h - 25);
                const int front = std::max(0, 40 - 2 * dx - dy);
                climat->vapeur[i] = static_cast<std::uint16_t>(2 + 3 * y / s.hauteur + front);
            } else if (s.materiaux[i] == SBX_SABLE) {
                if (y < h && x < 74 * w / 100 && profondeur < std::max(4, h / 10))
                    climat->retenue[i] = 16;
                ++profondeur;
            } else {
                profondeur = 0;
            }
        }
    }
    climat->conditions.retained = climat->retenue.data();
    climat->conditions.vapor = climat->vapeur.data();
    s.climat = std::move(climat);
}

// Le bassin a une taille et une position fixes. Agrandir la chambre ajoute de
// l'air sec sous le fond. À largeur égale, les indices et les tirages restent
// identiques autour du bassin, y compris au-delà d'une frontière de tuile.
void bassinLocal(Scene& s) {
    // La chambre arrête aussi les gouttes qui débordent de la coupelle.
    // Son sol se trouve à la même altitude locale pour toutes les cartes.
    for (int y = 12; y < std::min(96, s.hauteur); ++y)
        for (int x = 20; x < std::min(112, s.largeur); ++x)
            if (x < 22 || x >= 110 || y < 14 || y >= 94) s.materiaux[y*s.largeur+x] = SBX_ROCHE;
    for (int y = 44; y < std::min(69, s.hauteur); ++y)
        for (int x = 50; x < std::min(82, s.largeur); ++x) {
            if (y == 68 || x == 50 || x == 81) s.materiaux[y*s.largeur+x] = SBX_ROCHE;
            else if (y >= 60) s.materiaux[y*s.largeur+x] = SBX_EAU;
        }
}
void sansTerrain(Scene&) {}
void airSec(Scene& s) { std::fill(s.temperature.begin(), s.temperature.end(), 200); }
void pluieEtendue(Scene& s) {
    airSec(s);
    auto climat = std::make_shared<ClimatInitial>();
    climat->vapeur.assign(s.materiaux.size(), 96); // air sursaturé partout à 20 °C
    climat->conditions.vapor = climat->vapeur.data();
    s.climat = std::move(climat);
}

// Des enceintes identiques permettent de distinguer la trace d'un survol,
// le dépôt sur une surface froide et la pluie d'un nuage déjà humide.
void solClimat(Scene& s) {
    for (int y = s.hauteur * 9 / 10; y < s.hauteur; ++y)
        std::fill_n(s.materiaux.begin() + std::size_t(y) * s.largeur, s.largeur, SBX_ROCHE);
}

void libelluleAuSec(Scene& s) {
    solClimat(s);
    s.parcours.push_back(volLibellule(s, s.hauteur, {{15, 42}, {71, 20}, {82, 61}, {39, 68}}));
}

template<class Vapeur>
void initialiserAir(Scene& s, Vapeur vapeur) {
    airSec(s);
    auto climat = std::make_shared<ClimatInitial>();
    climat->vapeur.resize(s.materiaux.size());
    for (int y = 0; y < s.hauteur; ++y) for (int x = 0; x < s.largeur; ++x) {
        const auto i = std::size_t(y) * s.largeur + x;
        if (s.materiaux[i] == SBX_AIR) climat->vapeur[i] = vapeur(x, y);
    }
    climat->conditions.vapor = climat->vapeur.data();
    s.climat = std::move(climat);
}

void atmosphereStable(Scene& s) { initialiserAir(s, [](int, int) { return 4; }); }

void panneauFroid(Scene& s) {
    solClimat(s);
    for (int y = s.hauteur / 3; y < s.hauteur * 9 / 10; ++y)
        for (int x = s.largeur / 2; x < std::min(s.largeur, s.largeur / 2 + std::max(1, s.largeur / 20)); ++x)
            s.materiaux[std::size_t(y) * s.largeur + x] = SBX_ROCHE;
}

void atmosphereParoi(Scene& s) {
    initialiserAir(s, [](int, int) { return 12; });
    for (int y = 0; y < s.hauteur * 9 / 10; ++y) for (int x = 0; x < s.largeur; ++x) {
        const auto i = std::size_t(y) * s.largeur + x;
        if (s.materiaux[i] == SBX_ROCHE) s.temperature[i] = -100;
    }
}

void frontHumide(Scene& s) {
    initialiserAir(s, [&](int x, int y) {
        const bool front = x >= s.largeur / 4 && x < s.largeur * 3 / 4 &&
                           y >= s.hauteur / 5 && y <= s.hauteur * 4 / 5;
        return front ? 80 : 12;
    });
}

} // namespace

unsigned Scene::materiauxPresents() const {
    unsigned bits = 0;
    for (auto m : materiaux) bits |= SBX_BIT(m & 3);
    return bits;
}

const std::vector<DefinitionScene>& scenes() {
    static const DefinitionScene temoinPersonnages{"personnages-temoin", "BERGE TEMOIN", berge};
    static const DefinitionScene temoinConfluence{"confluence-temoin", "CONFLUENCE TEMOIN", decorConfluence, nullptr, climatConfluence};
    static const std::vector<DefinitionScene> liste = {
        {"confluence", "CONFLUENCE", confluence, &temoinConfluence, climatConfluence},
        {"besoin", "BESOIN", besoin},
        {"chute", "CHUTE DE SABLE", chute},
        {"nuage", "NUAGE DENSE", nuage},
        {"barrage", "BARRAGE", barrage},
        {"u-ouvert", "U OUVERT", uOuvert},
        {"u-ferme", "U FERME", uFerme},
        {"personnages", "PERSONNAGES", personnages, &temoinPersonnages},
    };
    return liste;
}

const std::vector<DefinitionScene>& scenesJouables() {
    static const DefinitionScene temoinSec{"survol-sec-temoin", "SURVOL TEMOIN", solClimat, nullptr, atmosphereStable};
    static const std::vector<DefinitionScene> liste = [] {
        auto defs = scenes();
        defs.push_back({"survol-sec", "SURVOL SEC", libelluleAuSec, &temoinSec, atmosphereStable, SBX_CYCLE_EAU});
        defs.push_back({"paroi-froide", "PAROI FROIDE", panneauFroid, nullptr, atmosphereParoi, SBX_CYCLE_EAU});
        defs.push_back({"averse", "AVERSE", solClimat, nullptr, frontHumide, SBX_CYCLE_EAU});
        return defs;
    }();
    return liste;
}

const std::vector<DefinitionScene>& scenesClimat() {
    static const std::vector<DefinitionScene> liste = {
        {"air-sec", "AIR SEC", sansTerrain, nullptr, airSec},
        {"bassin-local", "BASSIN LOCAL", bassinLocal, nullptr, airSec},
        {"pluie-etendue", "PLUIE ETENDUE", sansTerrain, nullptr, pluieEtendue},
    };
    return liste;
}

const DefinitionScene* trouverScene(const std::string& id) {
    for (const auto& d : scenesJouables()) if (id == d.id) return &d;
    return nullptr;
}

const DefinitionScene* trouverSceneBanc(const std::string& id) {
    for (const auto& d : scenesJouables())
        if (d.temoin && id == d.temoin->id) return d.temoin;
    for (const auto& d : scenesClimat()) if (id == d.id) return &d;
    return trouverScene(id);
}

Scene construireScene(const DefinitionScene& def, int largeur, int hauteur, std::uint32_t graine) {
    Scene s;
    s.largeur = largeur; s.hauteur = hauteur; s.graine = graine;
    const std::size_t n = std::size_t(largeur) * hauteur;
    s.materiaux.assign(n, SBX_AIR);
    s.temperature.assign(n, 0);
    s.humidite.assign(n, 0);
    def.remplir(s);
    if (def.initialiserEtat) def.initialiserEtat(s);
    else etatInitial(s);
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
