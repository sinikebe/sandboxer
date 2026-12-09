// Les quatre variations d'énergie sont comptabilisées sur les transferts
// effectivement acceptés. Une paire RGBA par carré de 8×8 contient les
// parties basse et haute de chaque compteur signé (base 2^20).
#pragma once
#include "noyau.hpp"
#include "sbx_interne.h"
#include <cstdint>

namespace sbx::noyau {
class ChaleurPores {
public:
    Champ totaux;
    static constexpr int cote = 8, base = 1 << 20;
    void creer(int w, int h) { totaux.creer(2 * ((w + cote - 1) / cote), (h + cote - 1) / cote); }
    void ajouter(int x, int y, const ivec4& delta) {
        if (delta == ivec4(0)) return;
        const auto i = std::size_t(y / cote) * totaux.w + 2 * (x / cote);
        auto& bas = totaux.lu[i];
        auto& haut = totaux.lu[i + 1];
        ajouter(bas.x, haut.x, delta.x); ajouter(bas.y, haut.y, delta.y);
        ajouter(bas.z, haut.z, delta.z); ajouter(bas.w, haut.w, delta.w);
    }
    template<class ChampMateriaux, class Effet>
    void appliquer(ChampMateriaux& matieres, Effet effet) {
        // Un carré de compteurs appartient à un seul fil.
#pragma omp parallel for schedule(static)
        for (int by = 0; by < matieres.h; by += cote) {
            for (int y = by; y < std::min(by + cote, matieres.h); ++y)
                for (int x = 0; x < matieres.w; ++x) {
                    const auto r = effet(ivec2(x, y));
                    matieres.ecrit[std::size_t(y) * matieres.w + x] = r.matiere;
                    ajouter(x, y, r.energie);
                }
        }
        matieres.echanger(false);
    }
    SbxEnergieMouillage bilan(bool gpu) {
        if (gpu && !totaux.lu.empty()) { sbx::gpu::Session session; totaux.versCpu(); }
        SbxEnergieMouillage b{};
        for (std::size_t i = 0; i < totaux.lu.size(); i += 2) {
            const ivec4 bas = totaux.lu[i], haut = totaux.lu[i+1];
            b.potential += double(haut.x) * base + bas.x; b.kinetic += double(haut.y) * base + bas.y;
            b.surface += double(haut.z) * base + bas.z; b.thermal += double(haut.w) * base + bas.w;
        }
        return b;
    }
private:
    static void ajouter(int& bas, int& haut, int delta) {
        haut += delta / base;
        bas += delta % base;
        if (bas < 0) { bas += base; --haut; }
        if (bas >= base) { bas -= base; ++haut; }
    }
};

// GLSL ES 3 ne garantit pas les accumulateurs 64 bits. Chaque fragment
// réduit les transactions de son carré à partir du même état avant transfert.
// Le résultat reste sur le GPU jusqu'à une inspection ou un changement de GPU.
inline constexpr const char* REDUIRE_CHALEUR =
    "ivec4 passeChaleur(ivec2 p) {"
    "ivec2 bloc = ivec2(p.x / 2, p.y); ivec2 ancien = ivec2(bloc.x * 2, p.y);"
    "ivec4 bas = texelFetch(E, ancien, 0), haut = texelFetch(E, ancien + ivec2(1,0), 0);"
    "for(int y = 0; y < 8; ++y) for(int x = 0; x < 8; ++x) {"
    "ivec2 c = bloc * 8 + ivec2(x,y); if(any(greaterThanEqual(c,taille))) continue;"
    "ivec4 d = energieAuPixel(c); ivec4 ent = sign(d) * (abs(d)/1048576); haut += ent; bas += d - ent*1048576;"
    "ivec4 retenue = ivec4(lessThan(bas,ivec4(0))) * -1 + ivec4(greaterThanEqual(bas,ivec4(1048576)));"
    "haut += retenue; bas -= retenue * 1048576; }"
    "return (p.x & 1) == 0 ? bas : haut; }";
}
