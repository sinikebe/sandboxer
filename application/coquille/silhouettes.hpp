#pragma once
#include "personnages.hpp"
#include <algorithm>
#include <cmath>
#include <cstdint>

namespace {
struct Silhouette {
    const char* nom;
    std::uint32_t accent, secondaire;
    const char* dessin;
    int w, h;
};

// Petits sprites dans la texture du monde : zoom, recadrage et rotation de
// l'écran utilisent exactement la même transformation que les matériaux.
Silhouette silhouette(const sbx::Personnage& a, unsigned pas) {
    const bool phase = (pas / 7) % 2;
    if (a.parcours.espece == SBX_HUMAIN) {
        const char* marcheA = "..222..." "..222..." "...2...." "..1112.." ".211.2.." "..11...." "..33...." ".33.3..." ".3...3.." "33...33.";
        const char* marcheB = "..222..." "..222..." "...2...." "..111..." "..211..." "..11...." "..33...." "...33..." "...33..." "..33....";
        return {"HUMAIN", 0xfff58a57, 0xffffce9c, phase ? marcheA : marcheB, 8, 10};
    }
    if (a.parcours.espece == SBX_GRENOUILLE) {
        const char* posee = "......22.." "..1111232." ".11111112." "..21112..." ".332..233.";
        const char* saut = ".......22." "....111232" "..1111112." ".221.222.." "33...3....";
        return {"GRENOUILLE", 0xff9ddb5c, 0xffd5ec79, a.appui ? posee : saut, 10, 5};
    }
    const char* haut = "...22..22..." "....2222...." "11111111132." ".....33....." "............";
    const char* bas = "............" ".....22....." "11111111132." "...22222...." "..22...22...";
    return {"LIBELLULE", 0xffffad6b, 0xffd0eaf8, phase ? haut : bas, 12, 5};
}

void dessinerPersonnages(void* pixels, int pitch, int w, int h, const sbx::Personnages& personnages) {
    for (const auto& a : personnages.liste()) {
        const auto sprite = silhouette(a, personnages.pas());
        const int sw = a.parcours.largeur, sh = a.parcours.hauteur;
        const int left = int(std::lround(a.x)) - sw / 2, top = int(std::lround(a.y)) - sh + 1;
        for (int y = std::max(0, top); y < std::min(h, top + sh); ++y) {
            auto* ligne = reinterpret_cast<std::uint32_t*>(static_cast<std::uint8_t*>(pixels) + y * pitch);
            for (int x = std::max(0, left); x < std::min(w, left + sw); ++x) {
                int col = (x - left) * sprite.w / sw;
                if (a.sens < 0) col = sprite.w - 1 - col;
                const char ton = sprite.dessin[(y - top) * sprite.h / sh * sprite.w + col];
                if (ton != '.') ligne[x] = ton == '1' ? sprite.accent : ton == '2' ? sprite.secondaire : 0xff36313b;
            }
        }
    }
}
} // namespace
