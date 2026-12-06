#include "banc.hpp"

#include <array>
#include <cstdio>

namespace {
// Connexion par des pixels d'eau adjacents, indépendamment de la forme du tube.
bool communiquent(const sbx::Scene& s, int depart, int arrivee) {
    if (s.materiaux[depart] != SBX_EAU || s.materiaux[arrivee] != SBX_EAU) return false;
    std::vector<bool> visite(s.materiaux.size());
    std::vector<int> file{depart};
    visite[depart] = true;
    for (std::size_t i = 0; i < file.size(); ++i) {
        const int p = file[i], x = p % s.largeur, y = p / s.largeur;
        if (p == arrivee) return true;
        const auto ajouter = [&](int q) {
            if (!visite[q] && s.materiaux[q] == SBX_EAU) {
                visite[q] = true;
                file.push_back(q);
            }
        };
        if (x > 0) ajouter(p - 1);
        if (x + 1 < s.largeur) ajouter(p + 1);
        if (y > 0) ajouter(p - s.largeur);
        if (y + 1 < s.hauteur) ajouter(p + s.largeur);
    }
    return false;
}

bool verifier(int w, int h) {
    const auto* def = sbx::trouverScene("confluence");
    const auto* sansActeurs = sbx::trouverSceneBanc("confluence-temoin");
    const auto exiger = [&](bool ok, const char* nom) {
        if (!ok) std::fprintf(stderr, "%d x %d : %s\n", w, h, nom);
        return ok;
    };
    if (!exiger(def && sansActeurs && def->temoin == sansActeurs, "scène ou témoin absent")) return false;
    const auto s = sbx::construireScene(*def, w, h, 7);
    const auto temoin = sbx::construireScene(*sansActeurs, w, h, 7);
    const auto autre = sbx::construireScene(*sansActeurs, w, h, 19);
    auto point = [=](int x, int y) { return (h * y / 100) * w + w * x / 100; };
    const auto presents = [&](int x0, int y0, int x1, int y1) {
        unsigned bits = 0;
        for (int y = h * y0 / 100; y < h * y1 / 100; ++y)
            for (int x = w * x0 / 100; x < w * x1 / 100; ++x)
                bits |= SBX_BIT(s.materiaux[y * w + x]);
        return bits;
    };
    const unsigned sableEtAir = SBX_BIT(SBX_SABLE) | SBX_BIT(SBX_AIR);
    if (!exiger(temoin.parcours.empty() && s.materiaux == temoin.materiaux &&
                s.temperature == temoin.temperature && s.humidite == temoin.humidite, "le témoin change le décor") ||
        !exiger(s.parcours.size() == 3 && s.parcours[0].espece == SBX_HUMAIN &&
                s.parcours[1].espece == SBX_GRENOUILLE && s.parcours[2].espece == SBX_LIBELLULE, "parcours manquants") ||
        !exiger(s.materiaux != autre.materiaux && presents(22, 12, 35, 18) == (sableEtAir | SBX_BIT(SBX_EAU)),
                "nuage dense ou graine inopérante") ||
        !exiger(presents(53, 26, 57, 38) == sableEtAir && s.materiaux[point(55, 47)] == SBX_EAU,
                "chute de sable au-dessus du gué absente") ||
        !exiger(s.materiaux[point(90, 30)] == SBX_EAU && s.materiaux[point(80, 30)] == SBX_AIR,
                "front du barrage absent")) return false;

    for (int offset : {0, 50}) {
        if (!exiger(s.materiaux[point(offset + 11, 78)] == SBX_EAU &&
                    s.materiaux[point(offset + 38, 78)] == SBX_AIR &&
                    s.materiaux[point(offset + 38, 92)] == SBX_EAU, "niveaux initiaux des deux bras")) return false;
    }
    return exiger(communiquent(s, point(11, 92), point(38, 92)), "le U ouvert est bouché") &&
           exiger(!communiquent(s, point(61, 92), point(88, 92)), "le U fermé communique");
}
} // namespace

int main() {
    for (const auto taille : {std::array<int, 2>{201, 113}, {320, 180}, {960, 540}, {1920, 1080}})
        if (!verifier(taille[0], taille[1])) return 1;
    // Un moteur sans corps (Tuyaux) doit pouvoir mesurer le témoin après un refus.
    for (const auto& c : sbx::prereglages()) {
        if (c.moteur->occuper) continue;
        sbx::ProtocoleBanc p;
        p.largeur = 201; p.hauteur = 113; p.echauffement = 1; p.mesures = 2;
        p.moteurs = {c.id()}; p.scenes = {"confluence", "confluence-temoin"};
        sbx::Banc banc(p);
        while (!banc.travailler(1.0)) {}
        const auto& lignes = banc.resultats();
        if (!banc.reussi() || lignes.size() != 2 || !lignes[0].indisponible || !lignes[1].ok) {
            std::fputs(banc.rapport().c_str(), stderr);
            return 1;
        }
    }
    return 0;
}
