#pragma once
#include "formes_personnages.hpp"

namespace {
void dessinerPersonnages(void* pixels, int pitch, int w, int h, const sbx::Personnages& personnages) {
    for (const auto& a : personnages.liste()) {
        const auto sprite = silhouette(a, personnages.pas());
        sbx::parcourirSilhouette(a, personnages.pas(), w, h, [&](int x, int y, char ton) {
            auto* ligne = reinterpret_cast<std::uint32_t*>(static_cast<std::uint8_t*>(pixels) + y * pitch);
            ligne[x] = ton == '1' ? sprite.accent : ton == '2' ? sprite.secondaire : 0xff36313b;
        });
    }
}
} // namespace
