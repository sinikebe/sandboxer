// Banc de mesure en ligne de commande, sans fenêtre (utilisable en CI).
//   sandboxer-banc [--largeur 960] [--hauteur 540] [--echauffement 200] [--mesures 1000]
//                  [--scenes confluence] [--moteurs config,config | --matrice]
//                  [--interactions temoin,cycle-eau,absorption+cycle-eau,...]
//                  [--echelle-cycle] [--fils N] [--graine 1] [--liste]
// Par défaut, le moteur principal est mesuré sans interaction puis avec chaque
// combinaison. --matrice conserve cette sélection et --interactions la filtre.
// Un moteur nommé avec --moteurs reçoit les combinaisons des règles qu'il
// porte ; une règle qu'il ne porte pas, demandée avec --interactions, est
// signalée et compte comme un échec.
// Échec (code 1) si une mesure échoue ou si une ligne attendue manque.
#include "banc.hpp"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <sstream>

static std::vector<std::string> decouper(const char* t) {
    std::vector<std::string> r;
    std::stringstream s(t);
    std::string x;
    while (std::getline(s, x, ',')) if (!x.empty()) r.push_back(x);
    return r;
}

int main(int argc, char** argv) {
    sbx::ProtocoleBanc p;
    bool matrice = false, dimensionsOuSelection = false;
    for (int i = 1; i < argc; ++i) {
        const char* a = argv[i];
        const char* v = i + 1 < argc ? argv[i + 1] : nullptr;
        auto entier = [&](int& cible) { if (!v) { std::fprintf(stderr, "%s attend une valeur\n", a); std::exit(2); } cible = std::atoi(v); ++i; };
        if (!std::strcmp(a, "--largeur") || !std::strcmp(a, "--hauteur") || !std::strcmp(a, "--scenes") ||
            !std::strcmp(a, "--moteurs") || !std::strcmp(a, "--interactions") || !std::strcmp(a, "--matrice"))
            dimensionsOuSelection = true;
        if (!std::strcmp(a, "--echelle-cycle")) p.echelleCycle = true;
        else if (!std::strcmp(a, "--liste")) {
            // « moteur » : chaque configuration nommée, acceptée par --moteur et --moteurs.
            for (const auto& c : sbx::prereglages()) std::printf("moteur %s\n", c.id().c_str());
            for (int k = 0; k < sbx_nb_moteurs; ++k) {
                const SbxMoteur& m = *sbx_moteurs[k];
                std::printf("modele %s\n", m.id);
                for (int r = 0; r < m.nb_reglages; ++r) {
                    std::printf("reglage %s %s %s", m.id, m.reglages[r].id, m.reglages[r].a_chaud ? "a-chaud" : "creation");
                    for (int v = 0; v < m.reglages[r].nb_valeurs; ++v) std::printf(" %s", m.reglages[r].valeurs[v]);
                    std::printf("\n");
                }
            }
            for (const auto& c : sbx::matriceBanc()) std::printf("combinaison %s\n", c.id().c_str());
            for (const auto& mode : sbx::modesBanc()) std::printf("interaction %s\n", mode.nom.c_str());
            for (const auto& s : sbx::scenes()) std::printf("scene %s\n", s.id);
            for (const auto& s : sbx::scenesClimat()) std::printf("scene %s\n", s.id);
            for (const auto& s : sbx::scenes()) if (s.temoin) std::printf("scene %s\n", s.temoin->id);
            return 0;
        }
        else if (!std::strcmp(a, "--largeur")) entier(p.largeur);
        else if (!std::strcmp(a, "--hauteur")) entier(p.hauteur);
        else if (!std::strcmp(a, "--echauffement")) entier(p.echauffement);
        else if (!std::strcmp(a, "--mesures")) entier(p.mesures);
        else if (!std::strcmp(a, "--graine")) { int g = 1; entier(g); p.graine = std::uint32_t(g); }
        else if (!std::strcmp(a, "--fils")) { int n = 0; entier(n); sbx_fixer_fils(n); }
        else if (!std::strcmp(a, "--interactions") && v) {
            const auto noms = decouper(v);
            if (noms.empty()) { std::fputs("--interactions attend une liste non vide\n", stderr); return 2; }
            const auto& modes = sbx::modesBanc();
            for (const auto& nom : noms) {
                const auto mode = std::find_if(modes.begin(), modes.end(),
                    [&](const sbx::ModeInteraction& m) { return nom == m.nom; });
                if (mode == modes.end()) {
                    std::fprintf(stderr, "Interaction inconnue : %s\n", nom.c_str()); return 2;
                }
                if (std::find(p.interactions.begin(), p.interactions.end(), mode->masque) != p.interactions.end()) {
                    std::fprintf(stderr, "Interaction deja selectionnee : %s\n", nom.c_str()); return 2;
                }
                p.interactions.push_back(mode->masque);
            }
            ++i;
        }
        else if ((!std::strcmp(a, "--scenes") || !std::strcmp(a, "--moteurs")) && v) {
            auto& selection = !std::strcmp(a, "--scenes") ? p.scenes : p.moteurs;
            selection = decouper(v);
            if (selection.empty()) { std::fprintf(stderr, "%s attend une liste non vide\n", a); return 2; }
            ++i;
        }
        else if (!std::strcmp(a, "--matrice")) matrice = true;
        else { std::fprintf(stderr, "Option inconnue : %s\n", a); return 2; }
    }
    if (p.echelleCycle && dimensionsOuSelection) {
        std::fprintf(stderr, "--echelle-cycle fixe les dimensions, le moteur, les interactions et les scènes.\n");
        return 2;
    }
    if (matrice && !p.moteurs.empty()) {
        std::fprintf(stderr, "--matrice et --moteurs sont deux sélections exclusives\n");
        return 2;
    }
    sbx::Banc banc(p);
    // Ce qui ne peut pas être mesuré est dit avant de chronométrer le reste.
    for (const auto& r : banc.resultats())
        std::fprintf(stderr, "%s, %s : %s\n", r.moteur.c_str(), r.scene.c_str(), r.remarque.c_str());
    while (!banc.travailler(1.0)) {
        std::fprintf(stderr, "\r%3d %%  %-40s", int(banc.progression() * 100), banc.etape().c_str());
    }
    std::fprintf(stderr, "\r%60s\r", "");
    std::fputs(banc.rapport().c_str(), stdout);
    if (banc.reussi()) return 0;
    std::fprintf(stderr, "Mesure incomplète ou en échec, voir le rapport\n");
    return 1;
}
