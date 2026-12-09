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
    if (a.vueDessus) {
        // Les zones « p » sont les semelles et les pattes vues du dessus.
        // Le même dessin fournit leur aire au sol et leur couleur à l'écran.
        if (a.parcours.espece == SBX_HUMAIN) {
            const char* gauche = "..pp..." "..111.." ".11221." ".11221." "..112.." "...33.." ".......";
            const char* droite = "...33.." "..111.." ".11221." ".11221." "..112.." "..pp..." ".......";
            return {"HUMAIN", 0xfff58a57, 0xffffce9c, phase ? gauche : droite, 7, 7};
        }
        if (a.parcours.espece == SBX_GRENOUILLE) {
            const char* posee = ".pp..pp." "..11112." ".1111122" ".1111122" "..11112." ".pp..pp.";
            const char* saut = "33......" ".311112." ".1111122" ".1111122" ".311112." "33......";
            return {"GRENOUILLE", 0xff9ddb5c, 0xffd5ec79, a.appui ? posee : saut, 8, 6};
        }
        const char* ailesA = ".22..22." "..2222.." "11111132" "..2222.." ".22..22.";
        const char* ailesB = "..2..2.." "..2222.." "11111132" "..2222.." "..2..2..";
        return {"LIBELLULE", 0xffffad6b, 0xffd0eaf8, phase ? ailesA : ailesB, 8, 5};
    }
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

inline int profondeurEnPlan(const Personnage& a) { return std::max(1, a.parcours.largeur * 3 / 4); }

template <class F> void parcourirLigne(const Personnage& a, const Silhouette& dessin, int row,
                                       int y, int w, F visite) {
    const int sw = a.parcours.largeur, x0 = int(std::lround(a.x)) - sw / 2;
    for (int x = std::max(0, x0); x < std::min(w, x0 + sw); ++x) {
        const int local = a.sens < 0 ? sw - 1 - (x - x0) : x - x0;
        const int u = a.vueDessus ? (2 * local + 1) * dessin.w / (2 * sw) : local * dessin.w / sw;
        const char ton = dessin.dessin[row * dessin.w + u];
        if (ton != '.') visite(x, y, ton);
    }
}

// Même contour au pas physique et au rendu, trous entre les membres inclus.
template <class F> void parcourirSilhouette(const Personnage& a, unsigned pas, int w, int h, F visite) {
    const auto dessin = silhouette(a, pas);
    const int sh = a.vueDessus ? profondeurEnPlan(a) : a.parcours.hauteur;
    const int y0 = int(std::lround(a.y)) - (a.vueDessus ? sh / 2 : sh - 1);
    for (int y = std::max(0, y0); y < std::min(h, y0 + sh); ++y) {
        const int row = a.vueDessus ? (2 * (y - y0) + 1) * dessin.h / (2 * sh) : (y - y0) * dessin.h / sh;
        parcourirLigne(a, dessin, row, y, w, visite);
    }
}
} // namespace sbx
