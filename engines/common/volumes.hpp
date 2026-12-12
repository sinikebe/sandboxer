#pragma once
#include "sbx_interne.h"

#include <algorithm>
#include <cstdint>
#include <iterator>
#include <queue>
#include <vector>
#include <utility>

namespace sbx {
// Les deux listes sont des ensembles triés. Les rôles ne sont valides que
// pendant la proposition de mouvement, avant sa validation par le moteur.
class Volume {
    enum : uint8_t { present = 1, propose = 2, fixe = 4, mobile = 8, autreActeur = 16 };
    std::vector<int> actuel_, propose_;
    std::vector<uint8_t> masque_;
    bool croisement_ = false;

    bool toucheAutreActeur(int i, int w, int h) const {
        const int x = i % w, y = i / w;
        // Deux contours en diagonale peuvent aussi fermer un passage d'eau.
        for (int v = std::max(0, y - 1); v <= std::min(h - 1, y + 1); ++v)
            for (int u = std::max(0, x - 1); u <= std::min(w - 1, x + 1); ++u)
                if (masque_[v * w + u] & autreActeur) return true;
        return false;
    }

  public:
    std::vector<int> entrees, sorties;
    bool contient(int i) const { return !masque_.empty() && (masque_[i] & present); }
    bool reserve(int i) const { return masque_[i] & propose; }
    bool mobileSeul(int i) const { return croisement_ && (masque_[i] & (fixe | mobile | autreActeur)) == mobile; }
    bool aUnAutreActeur(int i) const { return masque_[i] & autreActeur; }
    const std::vector<int>& pixels() const { return actuel_; }
    template <class Roche> bool preparer(int w, int h, const SbxBande* bandes, int n, Roche roche) {
        propose_.clear();
        if (n && masque_.empty()) masque_.resize(std::size_t(w) * h);
        bool individuel = false;
        for (int k = 0; k < n; ++k) {
            const auto b = bandes[k];
            if (b.y < 0 || b.y >= h) continue;
            auto role = fixe;
            if (b.role == SBX_BANDE_MOBILE) role = mobile;
            if (b.role == SBX_BANDE_AUTRE_ACTEUR) role = autreActeur;
            individuel |= role == mobile;
            for (int x = std::max(0, b.x0); x < std::min(w, b.x1); ++x) {
                const int i = b.y * w + x;
                if (!contient(i) && roche(i)) continue;
                if (!reserve(i)) propose_.push_back(i);
                masque_[i] |= propose | role;
            }
        }
        std::sort(propose_.begin(), propose_.end());
        if (propose_ == actuel_) {
            terminer(false);
            return false;
        }
        croisement_ = individuel && std::any_of(propose_.begin(), propose_.end(), [&](int i) {
            return (masque_[i] & mobile) && toucheAutreActeur(i, w, h);
        });
        entrees.clear();
        sorties.clear();
        std::set_difference(propose_.begin(), propose_.end(), actuel_.begin(), actuel_.end(),
                            std::back_inserter(entrees));
        std::set_difference(actuel_.begin(), actuel_.end(), propose_.begin(), propose_.end(),
                            std::back_inserter(sorties));
        return true;
    }
    void terminer(bool accepter) {
        for (int i : propose_)
            masque_[i] &= present;
        if (!accepter) return;
        for (int i : sorties)
            masque_[i] = 0;
        for (int i : entrees)
            masque_[i] = present;
        actuel_.swap(propose_);
    }
};

template <class F> void voisins(int i, int w, int h, F f) {
    if (i >= w) f(i - w);
    if (i % w) f(i - 1);
    if (i % w + 1 < w) f(i + 1);
    if (i < (h - 1) * w) f(i + w);
}
class DeplacementVolume {
  public:
    Volume volume;
    bool change = false;
    std::vector<int> file;
    std::vector<unsigned> visite;
    std::vector<uint8_t> pris;
    std::vector<std::pair<int, int>> mouvements;
    unsigned passage = 0;

    // Cherche une place dans la même nappe. Une paroi ou un massif de sable
    // ne transmet pas un transfert d'eau au bassin de l'autre côté.
    template <class Lire> int place(int source, int mat, int w, int h, Lire lire, bool croisement = false) {
        if (++passage == 0) {
            std::fill(visite.begin(), visite.end(), 0);
            ++passage;
        }
        file.assign(1, source);
        visite[source] = passage;
        for (std::size_t j = 0; j < file.size(); ++j) {
            int destination = -1;
            voisins(file[j], w, h, [&](int p) {
                if (destination >= 0 || visite[p] == passage) return;
                visite[p] = passage;
                if (volume.contient(p) && volume.reserve(p)) {
                    // Au croisement, une poche sans issue peut se vider sur
                    // l'autre face de l'acteur mobile, avec sa matière et son état.
                    if (croisement && volume.mobileSeul(p)) file.push_back(p);
                    return;
                }
                const int autre = volume.contient(p) ? int(SBX_AIR) : lire(p);
                if (autre == SBX_ROCHE || (autre == SBX_SABLE && mat != SBX_SABLE)) return;
                if (!volume.reserve(p) && !pris[p] && autre == SBX_AIR)
                    destination = p;
                else if (autre != SBX_AIR || pris[p] || volume.reserve(p))
                    file.push_back(p);
            });
            if (destination >= 0) return destination;
        }
        return -1;
    }

    std::vector<unsigned> nappe, bord;
    unsigned tour = 0, bassin = 0;
    // 0 : toute la nappe est parcourue à chaque déplacement (défaut). Sinon,
    // le parcours s'arrête après ce nombre de pixels d'eau dès qu'il connaît
    // une place, puis l'eau chassée et les cases quittées sont traitées avec
    // ce qui a été trouvé près du corps : l'eau déplacée monte à la surface
    // voisine et le moteur étale ensuite la bosse ou le creux ; un corps qui
    // se déplace sous l'eau à volume constant fait passer l'eau de l'avant à
    // l'arrière. Le parcours reprend dans la même nappe, par tranches de la
    // même taille, tant que le résultat serait faux : de l'eau chassée sans
    // place, ou une case quittée qui resterait une bulle enfermée (sous l'eau
    // ou sous un plafond) faute de surface plus haute qu'elle dans ce qui a
    // été parcouru. Une case quittée qui touche l'air libre peut rester vide.
    std::size_t limite = 0;
    std::size_t parcourus = 0;  // pixels d'eau enfilés par le dernier appel de preparer (mesure)
    std::vector<int> refuses, quittees, vues;

    // La pression transmet seulement la variation de volume à la surface
    // libre de cette nappe. Une sortie immergée reçoit l'eau de sa propre
    // surface. La gravité et les vagues restantes relèvent du pas du moteur.
    template <class Lire> bool projeterEau(int depart, int w, int h, Lire lire) {
        if (nappe[depart] == tour) return true;
        if (++bassin == 0) {
            std::fill(bord.begin(), bord.end(), 0);
            ++bassin;
        }
        std::priority_queue<int> places, liberees;
        std::priority_queue<int, std::vector<int>, std::greater<int>> surface;
        std::vector<int> chassee;
        bool contreAutreActeur = false;
        const bool borne = limite != 0;
        std::size_t seuil = limite;
        refuses.clear();
        quittees.clear();
        auto sortie = [&](int p) { return volume.contient(p) && !volume.reserve(p); };
        auto air = [&](int p) { return sortie(p) || (!volume.contient(p) && lire(p) == SBX_AIR); };
        auto placeLibre = [&](int p) {
            if (bord[p] == bassin || volume.reserve(p) || pris[p] || !air(p)) return;
            bord[p] = bassin;
            places.push(p);
            if (sortie(p)) {
                liberees.push(p);
                quittees.push_back(p);
            }
        };
        file.assign(1, depart);
        nappe[depart] = tour;
        std::size_t j = 0, c = 0;
        // Parcours de la nappe en largeur. Avec une limite, les pixels d'eau
        // atteints après le seuil sont mis de côté (refuses) dès qu'une place
        // est connue : le parcours pourra reprendre par là.
        auto explorer = [&] {
            for (; j < file.size(); ++j) {
                const int p = file[j];
                if (volume.reserve(p))
                    chassee.push_back(p);
                else if (p < w || air(p - w))
                    surface.push(p);
                voisins(p, w, h, [&](int v) {
                    if (pris[v]) return;
                    if (volume.contient(v) && volume.reserve(v)) {
                        contreAutreActeur |= volume.aUnAutreActeur(v);
                        return;
                    }
                    if (!sortie(v) && lire(v) == SBX_EAU) {
                        if (nappe[v] == tour) return;
                        if (borne && file.size() >= seuil && !places.empty()) {
                            refuses.push_back(v);
                            return;
                        }
                        nappe[v] = tour;
                        file.push_back(v);
                    } else
                        placeLibre(v);
                });
            }
        };
        // Les cases quittées sous l'eau reçoivent l'eau de la surface la plus
        // haute. La boucle s'arrête quand aucune surface connue n'est plus
        // haute que la case à remplir ; cette case reste alors à remplir.
        auto remplir = [&] {
            while (!liberees.empty() && !surface.empty()) {
                const int dest = liberees.top();
                if (pris[dest]) {
                    liberees.pop();
                    continue;
                }
                while (!surface.empty() && pris[surface.top()])
                    surface.pop();
                if (surface.empty() || surface.top() / w >= dest / w) break;
                liberees.pop();
                const int de = surface.top();
                surface.pop();
                mouvements.emplace_back(de, dest);
                pris[dest] = 1;
                pris[de] = 2;
                voisins(dest, w, h, [&](int p) {
                    if (sortie(p)) placeLibre(p);
                });
                if (de + w < w * h && nappe[de + w] == tour && !volume.reserve(de + w) && !pris[de + w] &&
                    !sortie(de + w) && lire(de + w) == SBX_EAU)
                    surface.push(de + w);
            }
        };
        // Vrai s'il reste une case quittée, non remplie, enfermée : ni elle ni
        // les cases quittées qui la touchent ne touchent de l'air libre. Elle
        // deviendrait une bulle prise sous l'eau ou sous un plafond, que le
        // moteur ne sait pas toujours évacuer : il lui faut une source.
        auto resteUneBulle = [&] {
            vues.clear();
            for (const int q : quittees) {
                if (pris[q] || std::find(vues.begin(), vues.end(), q) != vues.end()) continue;
                bool ouverte = false;
                const std::size_t debut = vues.size();
                vues.push_back(q);
                for (std::size_t k = debut; k < vues.size(); ++k)
                    voisins(vues[k], w, h, [&](int v) {
                        if (pris[v]) return;
                        if (sortie(v)) {
                            if (std::find(vues.begin(), vues.end(), v) == vues.end()) vues.push_back(v);
                        } else if (!volume.contient(v) && lire(v) == SBX_AIR)
                            ouverte = true;
                    });
                if (!ouverte) return true;
            }
            return false;
        };
        for (;;) {
            explorer();
            for (; c < chassee.size(); ++c) {
                const int p = chassee[c];
                while (!places.empty() && pris[places.top()])
                    places.pop();
                // Un petit paquet peut être pris entre le sol et le front du
                // corps. Les cases d'air que ce front balaie étaient ouvertes au
                // début du pas. Elles offrent une dernière voie de sortie.
                int dest;
                if (places.empty()) {
                    // Parcours borné : chercher d'abord plus loin dans la nappe.
                    if (borne && !refuses.empty()) break;
                    parcourus += file.size();
                    dest = place(p, SBX_EAU, w, h, lire);
                    if (dest < 0 && contreAutreActeur && volume.mobileSeul(p))
                        dest = place(p, SBX_EAU, w, h, lire, true);
                    if (dest < 0) return false;
                    // place() réutilise la file : le parcours de la nappe est terminé.
                    j = file.size();
                } else {
                    dest = places.top();
                    places.pop();
                }
                mouvements.emplace_back(p, dest);
                pris[dest] = 1;
                voisins(dest, w, h, placeLibre);
            }
            const bool tousPlaces = c == chassee.size();
            if (tousPlaces) remplir();
            if (!borne || refuses.empty()) break;
            if (tousPlaces && !resteUneBulle()) break;
            // Reprise : une tranche de plus dans la même nappe.
            seuil = file.size() + limite;
            for (const int v : refuses)
                if (nappe[v] != tour) {
                    nappe[v] = tour;
                    file.push_back(v);
                }
            refuses.clear();
        }
        parcourus += file.size();
        return true;
    }

    // Pour réessayer la même pose, le moteur peut fournir le préfixe des
    // destinations de sable encore valides. Une pose nouvelle part à vide.
    template <class Lire, class Roche, class Valider>
    bool preparer(int w, int h, const SbxBande* b, int n, Lire lire, Roche roche, Valider valider,
                  std::vector<int>* destinationsSable = nullptr) {
        change = false;
        if (n < 0 || (n > 0 && !b)) return false;
        change = volume.preparer(w, h, b, n, roche);
        parcourus = 0;
        if (!change) return true;
        if (visite.empty()) {
            visite.resize(std::size_t(w) * h);
            pris.resize(visite.size());
            nappe.resize(visite.size());
            bord.resize(visite.size());
        }
        if (++tour == 0) {
            std::fill(nappe.begin(), nappe.end(), 0);
            ++tour;
        }
        mouvements.clear();
        bool accepte = true;
        std::size_t grain = 0;
        for (int i : volume.entrees) {
            if (lire(i) != SBX_SABLE) continue;
            const bool connue = destinationsSable && grain < destinationsSable->size();
            const int dest = connue ? (*destinationsSable)[grain] : place(i, SBX_SABLE, w, h, lire);
            if (dest < 0) {
                accepte = false;
                break;
            }
            if (destinationsSable && !connue) destinationsSable->push_back(dest);
            ++grain;
            pris[dest] = 1;
            mouvements.emplace_back(i, dest);
        }
        for (int i : volume.entrees)
            if (accepte && lire(i) == SBX_EAU) accepte = projeterEau(i, w, h, lire);
        for (int i : volume.sorties)
            voisins(i, w, h, [&](int p) {
                if (accepte && !volume.contient(p) && !pris[p] && lire(p) == SBX_EAU)
                    accepte = projeterEau(p, w, h, lire);
            });
        for (auto [de, vers] : mouvements) {
            pris[de] = 0;
            pris[vers] = 0;
        }
        // Un solveur à masse fractionnaire peut résoudre un placement refusé
        // par les pixels affichés. Il repart alors de ses propres volumes.
        if (!accepte) mouvements.clear();
        accepte = valider(accepte);
        volume.terminer(accepte);
        change = accepte;
        return accepte;
    }
};
} // namespace sbx
