#pragma once
#include "personnages.hpp"
#include <algorithm>
#include <cmath>
#include <cstdint>

namespace sbx {
struct Silhouette {
    const char* nom;
    std::uint32_t accent, secondaire;
    const char* dessin;
    int w, h;
};

// Petits sprites dans la texture du monde : zoom, recadrage et rotation de
// l'écran utilisent exactement la même transformation que les matériaux.
inline Silhouette silhouette(const sbx::Personnage& a, unsigned pas) {
    const bool phase = (pas / 7) % 2;
    if (a.parcours.espece == SBX_HUMAIN) {
        const char* marcheA = "..222..."
                              "..222..."
                              "...2...."
                              "..111..."
                              "..211..."
                              "..11...."
                              "..13...."
                              "...31..."
                              "...33..."
                              "..33....";
        const char* marcheB = "..222..."
                              "..222..."
                              "...2...."
                              "..111..."
                              "..211..."
                              "..11...."
                              "..33...."
                              "...33..."
                              "...33..."
                              "..33....";
        return {"HUMAIN", 0xfff58a57, 0xffffce9c, phase ? marcheA : marcheB, 8, 10};
    }
    if (a.parcours.espece == SBX_GRENOUILLE) {
        const char* posee = "......22.."
                            "..1111232."
                            ".11111112."
                            "..21112..."
                            ".332..233.";
        const char* saut = "......22.."
                           "..2111232."
                           ".11111112."
                           "..21112..."
                           ".332..233.";
        return {"GRENOUILLE", 0xff9ddb5c, 0xffd5ec79, a.appui ? posee : saut, 10, 5};
    }
    const char* haut = "...22..22..."
                       "....2222...."
                       "11111111132."
                       ".....33....."
                       "............";
    const char* bas = "...22..22..."
                      "....2112...."
                      "11111111132."
                      ".....13....."
                      "............";
    return {"LIBELLULE", 0xffffad6b, 0xffd0eaf8, phase ? haut : bas, 12, 5};
}

// Même contour au pas physique et au rendu. Les bandes sont déjà découpées
// aux bords du monde et conservent les trous entre les membres.
template <class F> void parcourirSilhouette(const Personnage& a, unsigned pas, int w, int h, F visite) {
    const auto dessin = silhouette(a, pas);
    const int sw = a.parcours.largeur, sh = a.parcours.hauteur;
    const int x0 = int(std::lround(a.x)) - sw / 2, y0 = int(std::lround(a.y)) - sh + 1;
    for (int y = std::max(0, y0); y < std::min(h, y0 + sh); ++y) {
        const int row = ((y - y0) * dessin.h / sh) * dessin.w;
        for (int x = std::max(0, x0); x < std::min(w, x0 + sw); ++x) {
            const int local = x - x0;
            const int u = (a.sens < 0 ? sw - 1 - local : local) * dessin.w / sw;
            const char ton = dessin.dessin[row + u];
            if (ton != '.') visite(x, y, ton);
        }
    }
}
} // namespace sbx
