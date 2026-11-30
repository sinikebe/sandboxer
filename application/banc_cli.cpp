// Banc de mesure en ligne de commande, sans fenêtre (utilisable en CI).
//   sandboxer-banc [--largeur 960] [--hauteur 540] [--echauffement 200] [--mesures 1000]
//                  [--scenes chute,nuage] [--moteurs id,id] [--fils N] [--graine 1] [--liste]
#include "banc.hpp"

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
    for (int i = 1; i < argc; ++i) {
        const char* a = argv[i];
        const char* v = i + 1 < argc ? argv[i + 1] : nullptr;
        auto entier = [&](int& cible) { if (!v) { std::fprintf(stderr, "%s attend une valeur\n", a); std::exit(2); } cible = std::atoi(v); ++i; };
        if (!std::strcmp(a, "--liste")) {
            for (int k = 0; k < sbx_nb_moteurs; ++k) std::printf("moteur %s\n", sbx_moteurs[k]->id);
            for (const auto& s : sbx::scenes()) std::printf("scene %s\n", s.id);
            return 0;
        }
        else if (!std::strcmp(a, "--largeur")) entier(p.largeur);
        else if (!std::strcmp(a, "--hauteur")) entier(p.hauteur);
        else if (!std::strcmp(a, "--echauffement")) entier(p.echauffement);
        else if (!std::strcmp(a, "--mesures")) entier(p.mesures);
        else if (!std::strcmp(a, "--graine")) { int g = 1; entier(g); p.graine = std::uint32_t(g); }
        else if (!std::strcmp(a, "--fils")) { int n = 0; entier(n); sbx_fixer_fils(n); }
        else if (!std::strcmp(a, "--scenes") && v) { p.scenes = decouper(v); ++i; }
        else if (!std::strcmp(a, "--moteurs") && v) { p.moteurs = decouper(v); ++i; }
        else { std::fprintf(stderr, "Option inconnue : %s\n", a); return 2; }
    }
    sbx::Banc banc(p);
    while (!banc.travailler(1.0)) {
        std::fprintf(stderr, "\r%3d %%  %-40s", int(banc.progression() * 100), banc.etape().c_str());
    }
    std::fprintf(stderr, "\r%60s\r", "");
    std::fputs(banc.rapport().c_str(), stdout);
    for (const auto& r : banc.resultats()) if (!r.ok) return 1;
    return 0;
}
