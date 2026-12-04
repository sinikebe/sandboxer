#include "personnages.hpp"

#include <algorithm>
#include <cmath>

namespace sbx {
namespace {
int pixel(double n) { return int(std::lround(n)); }

struct Terrain {
    const SbxMoteur& moteur;
    void* monde;
    int w, h;
    const uint8_t* grille;

    int at(int x, int y) const {
        if (x < 0 || x >= w || y >= h) return SBX_ROCHE;
        if (y < 0) return SBX_AIR;
        if (grille) return grille[std::size_t(y) * w + x];
        SbxPixel p{};
        return moteur.inspecter(monde, x, y, &p) ? p.materiau : int(SBX_ROCHE);
    }
    bool solide(int x, int y) const { return at(x, y) >= SBX_SABLE; }
};

int demiSemelle(const Personnage& a) { return a.parcours.largeur / 3; }

// Une ligne continue empêche un pied de franchir une paroi d'un pixel, même
// quand la vitesse dépasse un pixel par pas. Le dessin peut dépasser la semelle.
bool ligneSolide(const Terrain& t, const Personnage& a, int x, int y) {
    const int r = demiSemelle(a);
    for (int i = x - r; i <= x + r; ++i)
        if (t.solide(i, y)) return true;
    return false;
}
bool faceSolide(const Terrain& t, const Personnage& a, int bord, int pieds) {
    for (int y = pieds - a.parcours.hauteur + 1; y <= pieds; ++y)
        if (t.solide(bord, y)) return true;
    return false;
}

void toucherEau(const Terrain& t, Personnage& a, std::vector<SbxContactEau>& contacts) {
    const int x = pixel(a.x), bas = pixel(a.y), haut = bas - a.parcours.hauteur + 1;
    const int r = demiSemelle(a);
    a.mouille = false;
    // Première eau réellement rencontrée sous le corps, en privilégiant l'avant.
    for (int y = std::max(0, haut); y <= std::min(t.h - 1, bas + 1); ++y)
        for (int i : {x + a.sens * r, x, x - a.sens * r}) {
            if (t.at(i, y) != SBX_EAU) continue;
            a.mouille = true;
            contacts.push_back({i, y, std::max(1, r), a.sens});
            return;
        }
}

void changerCible(Personnage& a) {
    a.cible = (a.cible + 1) % a.parcours.nb_points;
    ++a.passages;
}

void terrestre(const Terrain& t, Personnage& a) {
    const bool grenouille = a.parcours.espece == SBX_GRENOUILLE;
    int x = pixel(a.x), y = pixel(a.y);
    // Un tas déposé ou mobile peut remonter entre deux pas.
    while (y > 0 && ligneSolide(t, a, x, y)) a.y = --y;
    a.appui = ligneSolide(t, a, x, y + 1);
    const double gravite = t.h * (a.mouille ? .00058 : .00094);
    if (a.appui && a.vitesseY >= 0) {
        a.vitesseY = 0;
        if (grenouille && a.attente == 0) {
            a.vitesseY = -t.h * (a.mouille ? .013 : .016);
            ++a.sauts;
            a.attente = 9;
        } else if (a.attente > 0) --a.attente;
    }
    const double cible = a.parcours.points[a.cible].x;
    a.sens = cible >= a.x ? 1 : -1;
    double vitesse = t.w * (grenouille ? .0044 : .0029) * (a.mouille ? .60 : 1.);
    if (grenouille && a.appui && a.vitesseY == 0) vitesse = 0;
    const double dx = a.sens * std::min(std::abs(cible - a.x), vitesse);
    a.vitesseY = std::min(a.vitesseY + gravite, .035 * t.h);
    const double dy = a.vitesseY;
    const int n = std::max(1, int(std::ceil(std::max(std::abs(dx), std::abs(dy)))));
    bool vertical = true;
    for (int i = 0; i < n; ++i) {
        const double nx = a.x + dx / n;
        const int bord = pixel(nx) + a.sens * demiSemelle(a);
        y = pixel(a.y);
        if (pixel(nx) != pixel(a.x) && faceSolide(t, a, bord, y)) {
            // Monter une marche, seulement à partir d'un appui et avec la tête libre.
            const int marche = std::max(1, a.parcours.hauteur / 3);
            int leve = 0;
            if (a.appui)
                while (leve < marche && faceSolide(t, a, bord, y - leve) &&
                       !ligneSolide(t, a, pixel(a.x), y - a.parcours.hauteur - leve)) ++leve;
            if (!faceSolide(t, a, bord, y - leve)) { a.x = nx; a.y = y - leve; }
        } else a.x = nx;
        if (!vertical) continue;
        const double ny = a.y + dy / n;
        const int bordY = pixel(ny) - (dy < 0 ? a.parcours.hauteur - 1 : 0);
        if (pixel(ny) != pixel(a.y) && (bordY < 0 || ligneSolide(t, a, pixel(a.x), bordY))) {
            a.vitesseY = 0;
            a.appui = dy > 0;
            vertical = false;
        } else a.y = ny;
    }
    a.appui = ligneSolide(t, a, pixel(a.x), pixel(a.y) + 1);
    if (std::abs(a.x - cible) < .001) changerCible(a);
}

void voler(const Terrain& t, Personnage& a) {
    const auto point = a.parcours.points[a.cible];
    const bool plonge = a.cible == a.parcours.point_surface;
    double dx = point.x - a.x, dy = point.y - a.y;
    if (dx != 0) a.sens = dx > 0 ? 1 : -1;
    const double distance = std::hypot(dx, dy), vitesse = std::max(.3, t.w * .004);
    const double fraction = distance > vitesse ? vitesse / distance : 1.;
    dx *= fraction; dy *= fraction;
    const int n = std::max(1, int(std::ceil(std::max(std::abs(dx), std::abs(dy)))));
    for (int i = 0; i < n; ++i) {
        const double nx = a.x + dx / n, ny = a.y + dy / n;
        const int bord = pixel(nx) + a.sens * demiSemelle(a);
        // Une libellule suit la surface jusqu'à l'abscisse prévue si elle
        // rencontre l'eau ou une berge avant le fond de son passage bas.
        if (faceSolide(t, a, bord, pixel(a.y))) {
            if (!ligneSolide(t, a, pixel(a.x), pixel(a.y) - a.parcours.hauteur))
                a.y = std::max(double(a.parcours.hauteur - 1), a.y - 1);
            continue;
        }
        a.x = nx;
        const int x = pixel(a.x), y = pixel(ny);
        if (dy >= 0) {
            // Le ventre se pose exactement au-dessus de la matière. Conserver
            // la position du pas précédent laisserait un pixel d'air et aucun contact.
            const bool occupe = ligneSolide(t, a, x, y) || t.at(x, y) == SBX_EAU;
            if (!occupe) a.y = ny;
            const int sous = pixel(a.y) + 1;
            const bool surface = ligneSolide(t, a, x, sous) || t.at(x, sous) == SBX_EAU;
            if (plonge && surface && std::abs(point.x - a.x) < 1.) { changerCible(a); return; }
        } else if (!ligneSolide(t, a, x, y - a.parcours.hauteur + 1)) a.y = ny;
    }
    if (std::hypot(point.x - a.x, point.y - a.y) < .01) changerCible(a);
}
} // namespace

const char* Personnage::etat() const {
    if (parcours.espece == SBX_LIBELLULE) return mouille ? "EFFLEURE L EAU" : "VOLE";
    if (parcours.espece == SBX_HUMAIN) return mouille ? "A GUE" : appui ? "MARCHE" : "TOMBE";
    return mouille ? "DANS L EAU" : appui ? "POSEE" : "SAUTE";
}

void Personnages::charger(const SbxScene& s) {
    largeur_ = s.largeur; hauteur_ = s.hauteur; pas_ = 0;
    acteurs_.clear(); contacts_.clear(); lecture_.clear();
    for (int i = 0; i < s.nb_parcours; ++i) {
        const auto& p = s.parcours[i];
        if (p.nb_points < 2 || p.nb_points > SBX_MAX_POINTS) continue;
        Personnage a;
        a.parcours = p;
        a.x = p.points[0].x; a.y = p.points[0].y;
        acteurs_.push_back(a);
    }
}

void Personnages::avancer(const SbxMoteur& m, void* monde, int pas) {
    if (acteurs_.empty()) { m.avancer(monde, pas); return; }
    const bool groupe = !m.inspecter;
    for (int k = 0; k < pas; ++k) {
        if (groupe) {
            lecture_.resize(std::size_t(largeur_) * hauteur_);
            m.materiaux(monde, lecture_.data());
        }
        Terrain terrain{m, monde, largeur_, hauteur_, groupe ? lecture_.data() : nullptr};
        contacts_.clear();
        for (auto& a : acteurs_) {
            if (a.parcours.espece == SBX_LIBELLULE) voler(terrain, a);
            else terrestre(terrain, a);
            toucherEau(terrain, a, contacts_);
        }
        if (m.remuer_eau && !contacts_.empty())
            m.remuer_eau(monde, contacts_.data(), int(contacts_.size()));
        m.avancer(monde, 1);
        ++pas_;
    }
}
} // namespace sbx
