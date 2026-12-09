#pragma once
#include "sbx_interne.h"
#include <algorithm>

namespace sbx {
// Chaque colonne pousse au plus un pixel de la surface vers l'air adjacent.
// Parcourir le front en premier évite de reprendre le pixel qui vient de bouger.
template<class Lire, class Echanger>
void sillagePixels(int w, int h, SbxContactEau c, Lire lire, Echanger echanger) {
    for (int i = c.rayon; i >= -c.rayon; --i) {
        const int x = c.x + i * c.sens, nx = x + c.sens;
        if (x < 0 || nx < 0 || x >= w || nx >= w) continue;
        for (int y = std::max(1, c.y - c.rayon); y <= std::min(h - 1, c.y + c.rayon); ++y) {
            if (lire(x, y) != SBX_EAU || lire(x, y - 1) != SBX_AIR) continue;
            if (lire(nx, y - 1) == SBX_AIR) echanger(x, y, nx, y - 1);
            break;
        }
    }
}
} // namespace sbx
