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
    const bool phase = (a.pasDePose.value_or(pas) / 7) % 2;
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

// Lorsqu'un personnage tient dans un ou deux pixels de large, la lecture
// ponctuelle peut ne retenir que du transparent et effacer les deux pieds.
inline bool semelleEffacee(const Personnage& a, const Silhouette& dessin) {
    const int sw = a.parcours.largeur, sh = a.parcours.hauteur;
    if (a.vueDessus || a.parcours.espece == SBX_LIBELLULE || sw <= 0 || sh <= 0 || sw >= dessin.w) return false;
    const char* ligne = dessin.dessin + (sh - 1) * dessin.h / sh * dessin.w;
    for (int x = 0; x < sw; ++x)
        if (ligne[x * dessin.w / sw] != '.') return false;
    return true;
}

// Projeter la surface réellement dessinée dans chaque case réduite. La
// dernière ligne prend sa géométrie à la semelle du sprite, même pour 1 × 1.
inline char reduirePixel(const Silhouette& dessin, int x, int y, int sw, int sh) {
    const int x0 = x * dessin.w / sw, x1 = ((x + 1) * dessin.w + sw - 1) / sw;
    const int y0 = y == sh - 1 ? dessin.h - 1 : y * dessin.h / sh;
    const int y1 = ((y + 1) * dessin.h + sh - 1) / sh;
    int meilleurPoids = 0;
    char ton = '.';
    for (int v = y0; v < y1; ++v) {
        const int hauteur = std::min((v + 1) * sh, (y + 1) * dessin.h) - std::max(v * sh, y * dessin.h);
        for (int u = x0; u < x1; ++u) {
            const char c = dessin.dessin[v * dessin.w + u];
            const int largeur = std::min((u + 1) * sw, (x + 1) * dessin.w) - std::max(u * sw, x * dessin.w);
            if (c != '.' && largeur * hauteur > meilleurPoids) {
                meilleurPoids = largeur * hauteur;
                ton = c;
            }
        }
    }
    return ton;
}

template <class F> void parcourirLigne(const Personnage& a, const Silhouette& dessin, int localY, int sh,
                                       int y, int w, bool reduire, F visite) {
    const int sw = a.parcours.largeur, x0 = int(std::lround(a.x)) - sw / 2;
    const int row = a.vueDessus ? (2 * localY + 1) * dessin.h / (2 * sh) : localY * dessin.h / sh;
    for (int x = std::max(0, x0); x < std::min(w, x0 + sw); ++x) {
        const int local = a.sens < 0 ? sw - 1 - (x - x0) : x - x0;
        const int u = a.vueDessus ? (2 * local + 1) * dessin.w / (2 * sw) : local * dessin.w / sw;
        const char ton = reduire ? reduirePixel(dessin, local, localY, sw, sh) : dessin.dessin[row * dessin.w + u];
        if (ton != '.') visite(x, y, ton);
    }
}

// Même contour au pas physique et au rendu, trous entre les membres inclus.
template <class F> void parcourirSilhouette(const Personnage& a, unsigned pas, int w, int h, F visite) {
    const auto dessin = silhouette(a, pas);
    const int sh = a.vueDessus ? profondeurEnPlan(a) : a.parcours.hauteur;
    const int y0 = int(std::lround(a.y)) - (a.vueDessus ? sh / 2 : sh - 1);
    const bool reduire = semelleEffacee(a, dessin);
    for (int y = std::max(0, y0); y < std::min(h, y0 + sh); ++y) {
        parcourirLigne(a, dessin, y - y0, sh, y, w, reduire, visite);
    }
}
} // namespace sbx
