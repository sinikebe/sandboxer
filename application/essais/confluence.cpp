#include "banc.hpp"

#include <algorithm>
#include <array>
#include <cstdio>
#include <memory>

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

bool verifierEnMouvement(const sbx::Configuration& config, int w, int h, std::uint32_t graine) {
    const auto scene = sbx::construireScene(*sbx::trouverScene("confluence"), w, h, graine);
    const auto contrat = scene.contrat();
    const auto& moteur = *config.moteur;
    std::unique_ptr<void, void (*)(void*)> monde(config.creer(contrat), moteur.detruire);
    sbx::Personnages acteurs;
    acteurs.charger(contrat);
    if (!monde || acteurs.liste().size() != 3 || !acteurs.placer(moteur, monde.get())) {
        std::fprintf(stderr, "%s %d x %d, graine %u : placement initial refusé\n", moteur.id, w, h, graine);
        return false;
    }

    const int debutTubes = (h - h * 2 / 5) * w;
    const auto eauSousDalle = [debutTubes](const std::vector<std::uint8_t>& grille) {
        return std::count(grille.begin() + debutTubes, grille.end(), SBX_EAU);
    };
    const auto eauInitiale = eauSousDalle(scene.materiaux);
    std::vector<std::uint8_t> image(scene.materiaux.size());
    std::array<int, 3> passagesAMiParcours{};
    std::array<bool, 3> touchesEau{};
    constexpr int duree = 1500;
    for (int pas = 1; pas <= duree; ++pas) {
        acteurs.avancer(moteur, monde.get());
        for (std::size_t i = 0; i < acteurs.liste().size(); ++i) {
            const auto& a = acteurs.liste()[i];
            if (a.mouille) touchesEau[i] = true;
            if (pas == duree / 2) passagesAMiParcours[i] = a.passages;
        }
        if (pas % 100 == 0) {
            moteur.materiaux(monde.get(), image.data());
            const auto eauMesuree = eauSousDalle(image);
            if (eauMesuree != eauInitiale) {
                std::fprintf(stderr, "%s %d x %d, graine %u : eau sous la dalle au pas %d, %td pixels au lieu de %td\n",
                             moteur.id, w, h, graine, pas, eauMesuree, eauInitiale);
                return false;
            }
        }
    }
    const char* noms[] = {"humain", "grenouille", "libellule"};
    for (std::size_t i = 0; i < acteurs.liste().size(); ++i) {
        const auto& a = acteurs.liste()[i];
        if (a.passages < a.parcours.nb_points || a.passages == passagesAMiParcours[i] || !touchesEau[i]) {
            std::fprintf(stderr, "%s %d x %d, graine %u, %s : %d puis %d passages, contact avec l'eau %s\n",
                         moteur.id, w, h, graine, noms[i], passagesAMiParcours[i], a.passages, touchesEau[i] ? "oui" : "non");
            return false;
        }
    }
    return true;
}
// Une petite bulle sous un pied ou une aile n'immobilise pas les autres
// personnages dans la partie chronométrée du banc.
bool verifierParcoursSousLaPluie(const sbx::Configuration& config, unsigned masque) {
    constexpr int w = 320, h = 180;
    const auto scene = sbx::construireScene(*sbx::trouverScene("confluence"), w, h);
    const auto contrat = scene.contrat(masque);
    const auto& moteur = *config.moteur;
    std::unique_ptr<void, decltype(moteur.detruire)> monde(config.creer(contrat), moteur.detruire);
    sbx::Personnages acteurs;
    acteurs.charger(contrat, &moteur);
    if (!monde || !acteurs.placer(moteur, monde.get()) || acteurs.liste().size() != 3) return false;
    acteurs.avancer(moteur, monde.get(), 100);
    const auto debutAppuis = acteurs.appuisSable();
    std::array<double, 3> xmin{w, w, w}, xmax{};
    for (int i = 0; i < 300; ++i) {
        acteurs.avancer(moteur, monde.get());
        if (i < 100) continue;
        for (std::size_t j = 0; j < xmin.size(); ++j) {
            xmin[j] = std::min(xmin[j], acteurs.liste()[j].x);
            xmax[j] = std::max(xmax[j], acteurs.liste()[j].x);
        }
    }
    for (std::size_t j = 0; j < xmin.size(); ++j) {
        if (xmax[j] - xmin[j] >= 4) continue;
        std::fprintf(stderr, "Confluence, masque %u : personnage %zu immobilisé en présence de pluie\n", masque, j);
        return false;
    }
    return acteurs.appuisSable() > debutAppuis;
}
} // namespace

int main() {
    for (const auto taille : {std::array<int, 2>{201, 113}, {320, 180}, {960, 540}, {1920, 1080}})
        if (!verifier(taille[0], taille[1])) return 1;
    sbx_fixer_fils(1);
    sbx::Configuration principal;
    if (!sbx::lireConfiguration("principal", principal) ||
        !verifierParcoursSousLaPluie(principal, SBX_CYCLE_EAU | SBX_EMPREINTES) ||
        !verifierParcoursSousLaPluie(principal, SBX_CYCLE_EAU | SBX_ABSORPTION | SBX_EMPREINTES)) return 1;
    sbx::Configuration margolus;
    if (!sbx::lireConfiguration("claude-margolus", margolus)) return 1;
    for (const auto taille : {std::array<int, 2>{320, 180}, {960, 540}})
        for (const auto graine : {1u, 2u, 7u})
            if (!verifierEnMouvement(margolus, taille[0], taille[1], graine)) return 1;
    if (!verifierEnMouvement(margolus, 1920, 1080, 1)) return 1;
    sbx::Configuration lgca;
    if (!sbx::lireConfiguration("lgca-thermique", lgca) || !verifierEnMouvement(lgca, 960, 540, 1)) return 1;
    // Sur le même décor en vue de dessus, seuls les personnages présents
    // peuvent fournir du travail, et seulement si les empreintes sont actives.
    for (const auto& c : sbx::prereglages()) {
        if (!(c.moteur->capacites & SBX_VUE_DESSUS)) continue;
        sbx::ProtocoleBanc p;
        p.largeur = 201; p.hauteur = 113; p.echauffement = 1; p.mesures = 2;
        p.moteurs = {c.id()}; p.scenes = {"confluence", "confluence-temoin"};
        p.interactions = {0, SBX_EMPREINTES};
        sbx::Banc banc(p);
        while (!banc.travailler(1.0)) {}
        const auto& lignes = banc.resultats();
        bool valide = banc.reussi() && lignes.size() == 4;
        for (const auto& ligne : lignes) {
            const bool avecActeurs = ligne.scene == "confluence";
            const bool enPlan = avecActeurs && c.moteur->appuyer_sable;
            const bool charge = enPlan && (ligne.interactions & SBX_EMPREINTES);
            valide &= ligne.ok && ligne.bilanAppuis == (c.moteur->energie_appuis != nullptr) &&
                ((ligne.remarque.find("parcours au sol") != std::string::npos) == enPlan) &&
                ((ligne.remarque.find("decor sans personnages") != std::string::npos) == (avecActeurs && !enPlan)) &&
                (charge ? (ligne.bilanAppuis && ligne.appuisMesures > 0 && ligne.travailAppuis > 0)
                        : (ligne.appuisMesures == 0 && ligne.travailAppuis == 0));
        }
        if (!valide) {
            std::fputs(banc.rapport().c_str(), stderr);
            return 1;
        }
    }
    return 0;
}
