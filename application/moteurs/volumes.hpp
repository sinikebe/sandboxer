#pragma once
#include "sbx_moteur.h"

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
    // le parcours s'arrête après ce nombre de pixels d'eau quand il a trouvé
    // de quoi équilibrer le déplacement près du corps :
    //   - une surface libre (de l'air qui n'est pas une case que le corps
    //     quitte) : l'eau déplacée y monte, l'eau qui remplit une case quittée
    //     en vient, et le moteur étale ensuite la bosse ou le creux ;
    //   - ou autant de cases quittées sous l'eau que de cases d'eau chassées
    //     (corps qui se déplace sous l'eau à volume constant) : l'eau passe de
    //     l'avant à l'arrière du corps, sans chercher la surface.
    // Sinon le parcours continue dans la nappe jusqu'à une surface libre : un
    // corps profond qui grossit ou rétrécit, ou une poche fermée, demandent
    // un parcours plus long que la limite. Il continue aussi tant qu'une case
    // quittée reste à remplir sous de l'eau dont le sommet n'a pas été
    // atteint : une surface plus basse que cette case (une cavité voisine)
    // ne peut pas la remplir, la vraie surface de la nappe est plus loin.
    std::size_t limite = 0;
    std::size_t parcourus = 0;  // pixels d'eau enfilés par le dernier appel de preparer (mesure)
    std::vector<int> refuses;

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
        // Parcours borné : vrai tant que la limite peut arrêter le parcours.
        bool borne = limite != 0, surfaceLibre = false;
        std::size_t seuil = limite;
        int hautEau = h;  // ligne la plus haute de l'eau parcourue
        refuses.clear();
        auto sortie = [&](int p) { return volume.contient(p) && !volume.reserve(p); };
        auto air = [&](int p) { return sortie(p) || (!volume.contient(p) && lire(p) == SBX_AIR); };
        auto placeLibre = [&](int p) {
            if (bord[p] == bassin || volume.reserve(p) || pris[p] || !air(p)) return;
            bord[p] = bassin;
            places.push(p);
            if (sortie(p)) liberees.push(p);
        };
        file.assign(1, depart);
        nappe[depart] = tour;
        for (size_t j = 0;; ++j) {
            if (j == file.size()) {
                // Arrêté par la limite sans surface libre : acceptable seulement
                // si les cases quittées et l'eau chassée s'équilibrent.
                // Avec une surface libre, il faut encore que les cases quittées
                // qui restent à remplir aient une source au-dessus d'elles : si
                // l'eau parcourue monte plus haut que toutes les surfaces trouvées,
                // son sommet, seul capable de les remplir, n'est pas encore atteint.
                if (!borne || refuses.empty()) break;
                const bool equilibre = chassee.size() == liberees.size();
                const bool sommetManquant = liberees.size() > chassee.size() && liberees.top() / w > hautEau &&
                                            (surface.empty() || surface.top() / w > hautEau);
                if (surfaceLibre ? !sommetManquant : equilibre) break;
                seuil = file.size() + limite;
                for (const int v : refuses)
                    if (nappe[v] != tour) {
                        nappe[v] = tour;
                        file.push_back(v);
                    }
                refuses.clear();
                if (j == file.size()) break;
            }
            const int p = file[j];
            if (volume.reserve(p))
                chassee.push_back(p);
            else {
                hautEau = std::min(hautEau, p / w);
                if (p < w || air(p - w)) {
                    surface.push(p);
                    surfaceLibre |= p < w || !sortie(p - w);
                }
            }
            voisins(p, w, h, [&](int v) {
                if (pris[v]) return;
                if (volume.contient(v) && volume.reserve(v)) {
                    contreAutreActeur |= volume.aUnAutreActeur(v);
                    return;
                }
                if (!sortie(v) && lire(v) == SBX_EAU) {
                    if (nappe[v] == tour) return;
                    if (borne && file.size() >= seuil && !places.empty() && (surfaceLibre || !liberees.empty())) {
                        refuses.push_back(v);
                        return;
                    }
                    nappe[v] = tour;
                    file.push_back(v);
                } else
                    placeLibre(v);
            });
        }
        parcourus += file.size();
        for (int p : chassee) {
            // Un petit paquet peut être pris entre le sol et le front du
            // corps. Les cases d'air que ce front balaie étaient ouvertes au
            // début du pas. Elles offrent une dernière voie de sortie.
            int dest;
            if (places.empty()) {
                dest = place(p, SBX_EAU, w, h, lire);
                if (dest < 0 && contreAutreActeur && volume.mobileSeul(p))
                    dest = place(p, SBX_EAU, w, h, lire, true);
                if (dest < 0) return false;
            } else {
                dest = places.top();
                places.pop();
            }
            mouvements.emplace_back(p, dest);
            pris[dest] = 1;
            voisins(dest, w, h, placeLibre);
        }
        while (!liberees.empty() && !surface.empty()) {
            const int dest = liberees.top();
            liberees.pop();
            if (pris[dest]) continue;
            while (!surface.empty() && pris[surface.top()])
                surface.pop();
            if (surface.empty() || surface.top() / w >= dest / w) break;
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
        return true;
    }

    template <class Lire, class Roche, class Valider>
    bool preparer(int w, int h, const SbxBande* b, int n, Lire lire, Roche roche, Valider valider) {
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
        for (int i : volume.entrees) {
            if (lire(i) != SBX_SABLE) continue;
            const int dest = place(i, SBX_SABLE, w, h, lire);
            if (dest < 0) {
                accepte = false;
                break;
            }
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
