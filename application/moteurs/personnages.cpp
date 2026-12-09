#include "personnages.hpp"
#include "formes_personnages.hpp"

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
    const std::vector<SbxBande>& objets;

    int at(int x, int y) const {
        if (x < 0 || x >= w || y >= h) return SBX_ROCHE;
        if (y < 0) return SBX_AIR;
        if (grille) return grille[std::size_t(y) * w + x];
        SbxPixel p{};
        return moteur.inspecter(monde, x, y, &p) ? p.materiau : int(SBX_ROCHE);
    }
    bool solide(int x, int y, bool avecSable = true) const {
        const int m = at(x, y);
        if (m != SBX_CORPS) return (avecSable && m == SBX_SABLE) || m == SBX_ROCHE;
        return std::any_of(objets.begin(), objets.end(),
                           [&](SbxBande b) { return b.y == y && x >= b.x0 && x < b.x1; });
    }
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
bool faceSolide(const Terrain& t, const Personnage& a, int bord, int pieds, bool avecSable = true) {
    for (int y = pieds - a.parcours.hauteur + 1; y <= pieds; ++y)
        if (t.solide(bord, y, avecSable)) return true;
    return false;
}

SbxContactEau toucherEau(const Terrain& t, Personnage& a) {
    SbxContactEau contact{};
    const int r = demiSemelle(a);
    a.mouille = false;
    // La sonde suit le contour réellement occupé, y compris au simple
    // effleurement. Une poche d'air entre deux membres reste libre.
    parcourirSilhouette(a, 0, t.w, t.h, [&](int px, int py, char) {
        if (a.mouille) return;
        const SbxPoint sondes[] = {
            {px, py}, {px + a.sens, py}, {px - a.sens, py}, {px, py + 1}, {px, py - 1}};
        for (auto v : sondes) {
            if (t.at(v.x, v.y) != SBX_EAU) continue;
            a.mouille = true;
            contact = {v.x, v.y, std::max(1, r), a.sens};
            return;
        }
    });
    return contact;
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
    a.vitesseY = a.appui && a.vitesseY >= 0 ? 0 : std::min(a.vitesseY + gravite, .035 * t.h);
    const double dy = a.vitesseY;
    const int n = std::max(1, int(std::ceil(std::max(std::abs(dx), std::abs(dy)))));
    constexpr int delaiPoussee = 12;
    const double departX = a.x;
    bool vertical = true, pousse = false;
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
            else if (a.pasContreSable >= delaiPoussee && !faceSolide(t, a, bord, y, false)) {
                // Une motte mobile peut dépasser la hauteur de marche. Le
                // moteur doit accepter et déplacer les grains avant la pose.
                a.x = nx;
                pousse = true;
            }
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
    if (pousse) a.pasContreSable = delaiPoussee;
    else if (a.x != departX) a.pasContreSable = 0;
    else if (dx != 0 || a.pasContreSable > 0)
        a.pasContreSable = std::min(a.pasContreSable + 1, delaiPoussee);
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

void Personnages::charger(const SbxScene& s, const SbxMoteur* moteur) {
    largeur_ = s.largeur; hauteur_ = s.hauteur; pas_ = 0;
    volumesAPlacer_ = !acteurs_.empty() || !objets_.empty() || s.nb_parcours > 0;
    objets_.clear(); acteurs_.clear(); contacts_.clear(); lecture_.clear(); bandes_.clear(); proposes_.clear();
    decorSeul_ = s.nb_parcours > 0 && moteur && (moteur->capacites & SBX_VUE_DESSUS) && !moteur->occuper;
    if (decorSeul_) return;
    for (int i = 0; i < s.nb_parcours; ++i) {
        const auto& p = s.parcours[i];
        if (p.largeur <= 0 || p.hauteur <= 0 || p.nb_points < 2 || p.nb_points > SBX_MAX_POINTS) continue;
        Personnage a;
        a.parcours = p;
        a.x = p.points[0].x; a.y = p.points[0].y;
        acteurs_.push_back(a);
    }
}

void Personnages::fixerObjets(std::vector<SbxBande> objets) {
    for (auto& b : objets) b.role = SBX_BANDE_FIXE;
    objets_ = std::move(objets);
    volumesAPlacer_ = true;
}

bool Personnages::occuper(const SbxMoteur& m, void* monde, const std::vector<Personnage>& corps,
                          const Personnage* mobile) {
    if (!m.occuper) return corps.empty() && objets_.empty();
    bandes_ = objets_;
    for (const auto& a : corps) {
        int role = SBX_BANDE_FIXE;
        if (mobile) role = &a == mobile ? SBX_BANDE_MOBILE : SBX_BANDE_AUTRE_ACTEUR;
        parcourirSilhouette(a, pas_, largeur_, hauteur_, [&](int x, int y, char) {
            if (!bandes_.empty() && bandes_.back().y == y && bandes_.back().x1 == x && bandes_.back().role == role)
                ++bandes_.back().x1;
            else
                bandes_.push_back({y, x, x + 1, role});
        });
    }
    return m.occuper(monde, bandes_.data(), int(bandes_.size()));
}

bool Personnages::placer(const SbxMoteur& m, void* monde) {
    if (!volumesAPlacer_ && acteurs_.empty()) return true;
    const bool accepte = occuper(m, monde, acteurs_);
    if (volumesAPlacer_) {
        if (accepte) objetsEnPlace_ = objets_;
        else objets_ = objetsEnPlace_;
    }
    volumesAPlacer_ = false;
    return accepte;
}

void Personnages::avancer(const SbxMoteur& m, void* monde, int pas) {
    if (pas <= 0) return;
    if (volumesAPlacer_) placer(m, monde);
    if (acteurs_.empty()) {
        m.avancer(monde, pas);
        return;
    }
    const bool groupe = !m.inspecter;
    for (int k = 0; k < pas; ++k) {
        if (groupe) {
            lecture_.resize(std::size_t(largeur_) * hauteur_);
            m.materiaux(monde, lecture_.data());
        }
        Terrain terrain{m, monde, largeur_, hauteur_, groupe ? lecture_.data() : nullptr, objetsEnPlace_};
        contacts_.clear();
        proposes_ = acteurs_;
        for (auto& a : proposes_) {
            const double x = a.x, y = a.y;
            if (a.attentePlacement > 0) --a.attentePlacement;
            else if (a.parcours.espece == SBX_LIBELLULE) voler(terrain, a);
            else terrestre(terrain, a);
            auto contact = toucherEau(terrain, a);
            if (a.x == x && a.y == y) contact.rayon = 0;
            contacts_.push_back(contact);
        }
        if (occuper(m, monde, proposes_)) {
            acteurs_.swap(proposes_);
        } else {
            // Le refus groupé laisse la géométrie intacte. Tester chaque
            // acteur contre les positions effectivement acceptées des autres.
            for (std::size_t i = 0; i < acteurs_.size(); ++i) {
                auto& a = acteurs_[i];
                const auto avant = a;
                a = proposes_[i];
                if (occuper(m, monde, acteurs_, &a)) continue;
                // Une poche réellement pleine peut interdire la pose. Essayer
                // un dégagement d'un pixel en arrière, sans franchir de paroi.
                a = avant;
                a.vitesseY = 0;
                a.attentePlacement = 4;
                const int arriere = pixel(a.x) - proposes_[i].sens;
                if (!faceSolide(terrain, a, arriere - proposes_[i].sens * demiSemelle(a), pixel(a.y))) {
                    a.x = arriere;
                    if (!occuper(m, monde, acteurs_, &a)) a.x = avant.x;
                }
                contacts_[i] = toucherEau(terrain, a);
                if (a.x == avant.x) contacts_[i].rayon = 0;
            }
        }
        contacts_.erase(std::remove_if(contacts_.begin(), contacts_.end(),
                                       [](SbxContactEau c) { return c.rayon == 0; }), contacts_.end());
        if (m.remuer_eau && !contacts_.empty())
            m.remuer_eau(monde, contacts_.data(), int(contacts_.size()));
        m.avancer(monde, 1);
        ++pas_;
    }
}
} // namespace sbx
