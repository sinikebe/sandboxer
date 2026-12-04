#pragma once
#include "sbx_moteur.h"

#include <algorithm>
#include <cstdint>
#include <iterator>
#include <queue>
#include <vector>
#include <utility>

namespace sbx {
// Les deux listes sont des ensembles triés. Les bits distinguent le volume
// précédent (1) et le volume proposé (2), y compris pendant une transaction.
class Volume {
    std::vector<int> actuel_, propose_;
    std::vector<uint8_t> masque_;

  public:
    std::vector<int> entrees, sorties;
    bool contient(int i) const { return !masque_.empty() && (masque_[i] & 1); }
    bool reserve(int i) const { return masque_[i] & 2; }
    const std::vector<int>& pixels() const { return actuel_; }
    template <class Roche> bool preparer(int w, int h, const SbxBande* bandes, int n, Roche roche) {
        propose_.clear();
        for (int k = 0; k < n; ++k) {
            const auto b = bandes[k];
            if (b.y < 0 || b.y >= h) continue;
            for (int x = std::max(0, b.x0); x < std::min(w, b.x1); ++x) {
                const int i = b.y * w + x;
                if (contient(i) || !roche(i)) propose_.push_back(i);
            }
        }
        std::sort(propose_.begin(), propose_.end());
        propose_.erase(std::unique(propose_.begin(), propose_.end()), propose_.end());
        if (propose_ == actuel_) return false;
        if (masque_.empty()) masque_.resize(std::size_t(w) * h);
        entrees.clear();
        sorties.clear();
        std::set_difference(propose_.begin(), propose_.end(), actuel_.begin(), actuel_.end(),
                            std::back_inserter(entrees));
        std::set_difference(actuel_.begin(), actuel_.end(), propose_.begin(), propose_.end(),
                            std::back_inserter(sorties));
        for (int i : propose_)
            masque_[i] |= 2;
        return true;
    }
    void terminer(bool accepter) {
        for (int i : propose_)
            masque_[i] &= 1;
        if (!accepter) return;
        for (int i : sorties)
            masque_[i] = 0;
        for (int i : entrees)
            masque_[i] = 1;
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
    template <class Lire> int place(int source, int mat, int w, int h, Lire lire) {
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
                if (volume.contient(p) && volume.reserve(p)) return;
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
        for (size_t j = 0; j < file.size(); ++j) {
            const int p = file[j];
            if (volume.reserve(p))
                chassee.push_back(p);
            else if (p < w || air(p - w))
                surface.push(p);
            voisins(p, w, h, [&](int v) {
                if (pris[v] || (volume.contient(v) && volume.reserve(v))) return;
                if (!sortie(v) && lire(v) == SBX_EAU) {
                    if (nappe[v] == tour) return;
                    nappe[v] = tour;
                    file.push_back(v);
                } else
                    placeLibre(v);
            });
        }
        for (int p : chassee) {
            // Un petit paquet peut être pris entre le sol et le front du
            // corps. Les cases d'air que ce front balaie étaient ouvertes au
            // début du pas. Elles offrent une dernière voie de sortie.
            int dest;
            if (places.empty()) {
                dest = place(p, SBX_EAU, w, h, lire);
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
