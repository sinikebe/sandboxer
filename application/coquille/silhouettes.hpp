#pragma once
#include "formes_personnages.hpp"

namespace {
void dessinerPersonnages(void* pixels, int pitch, int w, int h, const sbx::Personnages& personnages) {
    // Vue de dessus : l'ombre reste à la projection du centre au sol pendant
    // le saut. Dessiner ensuite tous les corps garde les autres acteurs visibles.
    for (const auto& a : personnages.liste()) {
        if (!a.vueDessus || a.altitude < 1.) continue;
        sbx::parcourirSilhouette(a, personnages.pas(), w, h, [&](int x, int y, char) {
            auto* ligne = reinterpret_cast<std::uint32_t*>(static_cast<std::uint8_t*>(pixels) + y * pitch);
            ligne[x] = 0xff000000u | ((ligne[x] >> 1) & 0x007f7f7fu);
        });
    }
    for (const auto& a : personnages.liste()) {
        const auto sprite = silhouette(a, personnages.pas());
        auto dessiner = [&](int x, int y, char ton) {
            auto* ligne = reinterpret_cast<std::uint32_t*>(static_cast<std::uint8_t*>(pixels) + y * pitch);
            ligne[x] = ton == '1' ? sprite.accent : ton == '2' ? sprite.secondaire : 0xff36313b;
        };
        if (a.vueDessus && a.altitude >= 1.) {
            auto leve = a;
            leve.y -= .35 * a.altitude;
            sbx::parcourirSilhouette(leve, personnages.pas(), w, h, dessiner);
        } else sbx::parcourirSilhouette(a, personnages.pas(), w, h, dessiner);
    }
}
} // namespace
