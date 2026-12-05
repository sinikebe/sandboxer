#include "volumes_cellules.h"
#include "volumes.hpp"
#include <new>
#include <utility>

struct SbxVolumesCellules : sbx::DeplacementVolume {};

extern "C" int sbx_volumes_cellules(SbxVolumesCellules** stock, int w, int h, const SbxBande* b, int n,
                                    const SbxAccesCellules* a, void* monde) {
    if (!*stock && !n) return 1;
    if (!*stock) *stock = new SbxVolumesCellules;
    auto& s = **stock;
    const auto lire = [&](int p) { return a->lire(monde, p); };
    if (!s.preparer(w, h, b, n, lire, [&](int p) { return lire(p) == SBX_ROCHE; }, [](bool possible) { return possible; })) return 0;
    if (s.change) {
        for (int p : s.volume.sorties)
            a->paroi(monde, p, 0);
        for (auto [de, vers] : s.mouvements)
            a->echanger(monde, de, vers);
        for (int p : s.volume.entrees)
            a->paroi(monde, p, 1);
    }
    return 1;
}
extern "C" void sbx_liberer_volumes(SbxVolumesCellules* s) { delete s; }

extern "C" int sbx_case_occupee(const SbxVolumesCellules* s, int p) { return s && s->volume.contient(p); }
extern "C" void sbx_marquer_corps(const SbxVolumesCellules* s, uint8_t* image) {
    if (s)
        for (int p : s->volume.pixels())
            image[p] = SBX_CORPS;
}
