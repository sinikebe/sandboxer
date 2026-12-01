// Empreintes de référence des configurations (issue #33), sans fenêtre.
//
// Chaque préréglage doit redonner, pixel pour pixel, la grille de l'ancien
// moteur dont il porte le nom. Le fichier essais/empreintes-reference.tsv a été
// produit par les sept anciens moteurs (branche dev, commit f8c2f7c), dans leur
// mode par défaut et mode coupé ; ce programme rejoue chaque ligne et compare.
//
//   sandboxer-empreintes --verifier essais/empreintes-reference.tsv
//   sandboxer-empreintes --ecrire [--moteurs config,config]
//
// Une ligne : configuration, scène, largeur, hauteur, fils, scénario, pas,
// empreinte des matériaux, empreinte de l'état (température et humidité de
// chaque pixel, 00000000 sans état local). Graine 1.
// Scénarios :
//   libre    400 pas ;
//   jet      scène chute : 300 pas avec un dépôt de sable et un dépôt d'eau par
//            pas (pinceau de la coquille), puis 100 pas de repos ;
//   bascule  mise à niveau coupée pendant 150 pas, puis remise pour 250 pas
//            (changement d'un réglage à chaud).
// --verifier échoue (code 1) si une empreinte diffère, ou si un préréglage
// déterministe n'a aucune ligne dans le fichier.
#include "configuration.hpp"
#include "scenes.hpp"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <set>
#include <sstream>
#include <string>
#include <vector>

namespace {

std::vector<std::string> decouper(const std::string& t, char sep) {
    std::vector<std::string> r;
    std::stringstream s(t);
    std::string x;
    while (std::getline(s, x, sep)) r.push_back(x);
    return r;
}

struct Ligne {
    std::string config, scene, scenario;
    int largeur = 0, hauteur = 0, fils = 1, pas = 0;
    unsigned materiaux = 0, etat = 0;
};

// Indice du réglage de mise à niveau, modifiable à chaud, ou -1.
int reglageNiveau(const SbxMoteur& m) {
    for (int i = 0; i < m.nb_reglages; ++i)
        if (!std::strcmp(m.reglages[i].id, "niveau") && m.reglages[i].a_chaud) return i;
    return -1;
}

bool rejouer(Ligne& l, std::string& erreur) {
    sbx::Configuration c;
    if (!sbx::lireConfiguration(l.config, c, &erreur)) return false;
    const auto* def = sbx::trouverScene(l.scene);
    if (!def) { erreur = "scène inconnue : " + l.scene; return false; }
    const SbxMoteur& m = *c.moteur;
    const int w = l.largeur, h = l.hauteur;
    sbx_fixer_fils(l.fils);
    const sbx::Scene s = sbx::construireScene(*def, w, h, 1);
    const SbxScene contrat = s.contrat();
    void* monde = nullptr;
    if (l.scenario == "libre") {
        if ((monde = c.creer(contrat))) m.avancer(monde, l.pas);
    } else if (l.scenario == "jet") {
        if ((monde = c.creer(contrat))) {
            const int r = w / 384 > 1 ? w / 384 : 1, repos = l.pas / 4;
            for (int i = 0; i < l.pas - repos; ++i) {
                m.deposer(monde, w * 736 / 960, h * 9 / 540, r, SBX_SABLE);
                m.deposer(monde, w / 4, h * 9 / 540, r, SBX_EAU);
                m.avancer(monde, 1);
            }
            m.avancer(monde, repos);
        }
    } else if (l.scenario == "bascule") {
        const int niveau = reglageNiveau(m);
        if (niveau < 0) { erreur = "pas de mise à niveau à chaud pour " + l.config; return false; }
        sbx::Configuration coupe = c;
        coupe.valeurs[std::size_t(niveau)] = 0;
        if ((monde = coupe.creer(contrat))) {
            const int avant = l.pas * 3 / 8;
            m.avancer(monde, avant);
            if (m.reglage(monde, niveau, c.valeurs[std::size_t(niveau)]) != c.valeurs[std::size_t(niveau)]) {
                m.detruire(monde);
                erreur = "réglage refusé à chaud";
                return false;
            }
            m.avancer(monde, l.pas - avant);
        }
    } else { erreur = "scénario inconnu : " + l.scenario; return false; }
    if (!monde) { erreur = "création impossible"; return false; }

    std::vector<std::uint8_t> g(std::size_t(w) * h);
    m.materiaux(monde, g.data());
    l.materiaux = sbx::empreinte(g.data(), g.size());
    l.etat = 0;
    SbxPixel p{};
    if (m.inspecter && m.inspecter(monde, 0, 0, &p) && p.a_etat) {
        std::uint32_t e = 2166136261u;
        for (int y = 0; y < h; ++y)
            for (int x = 0; x < w; ++x) {
                m.inspecter(monde, x, y, &p);
                const std::uint8_t o[3] = {std::uint8_t(p.temperature & 255), std::uint8_t((p.temperature >> 8) & 255), p.humidite};
                for (auto b : o) { e ^= b; e *= 16777619u; }
            }
        l.etat = e;
    }
    m.detruire(monde);
    return true;
}

void ecrire(const Ligne& l) {
    std::printf("%s\t%s\t%d\t%d\t%d\t%s\t%d\t%08x\t%08x\n", l.config.c_str(), l.scene.c_str(), l.largeur, l.hauteur, l.fils,
                l.scenario.c_str(), l.pas, l.materiaux, l.etat);
}

} // namespace

int main(int argc, char** argv) {
    std::string fichier;
    std::vector<std::string> ids;
    bool ecrit = false;
    for (int i = 1; i < argc; ++i) {
        const char* a = argv[i];
        const char* v = i + 1 < argc ? argv[i + 1] : nullptr;
        if (!std::strcmp(a, "--verifier") && v) { fichier = v; ++i; }
        else if (!std::strcmp(a, "--ecrire")) ecrit = true;
        else if (!std::strcmp(a, "--moteurs") && v) { ids = decouper(v, ','); ++i; }
        else { std::fprintf(stderr, "Usage : %s --verifier fichier | --ecrire [--moteurs config,config]\n", argv[0]); return 2; }
    }
    // Préréglages dont la grille ne dépend pas du nombre de fils.
    std::vector<std::string> deterministes;
    for (const auto& c : sbx::prereglages()) if (c.moteur->capacites & SBX_DETERMINISTE) deterministes.push_back(c.id());

    if (ecrit) {
        if (ids.empty()) ids = deterministes;
        const int tailles[][2] = {{201, 113}, {320, 180}, {960, 540}};
        for (const auto& id : ids)
            for (const auto& t : tailles)
                for (int fils : {1, 2, 4})
                    for (const auto& def : sbx::scenes()) {
                        std::vector<std::string> scenarios{"libre"};
                        if (!std::strcmp(def.id, "chute")) scenarios.push_back("jet");
                        sbx::Configuration c;
                        std::string erreur;
                        if (!sbx::lireConfiguration(id, c, &erreur)) { std::fprintf(stderr, "%s\n", erreur.c_str()); return 2; }
                        const int niveau = reglageNiveau(*c.moteur);
                        if (niveau >= 0 && c.valeurs[std::size_t(niveau)] && (!std::strcmp(def.id, "barrage") || !std::strcmp(def.id, "u-ouvert")))
                            scenarios.push_back("bascule");
                        for (const auto& sc : scenarios) {
                            Ligne l{id, def.id, sc, t[0], t[1], fils, 400};
                            if (!rejouer(l, erreur)) { std::fprintf(stderr, "%s : %s\n", id.c_str(), erreur.c_str()); return 1; }
                            ecrire(l);
                        }
                    }
        return 0;
    }
    if (fichier.empty()) { std::fprintf(stderr, "Usage : %s --verifier fichier | --ecrire [--moteurs config,config]\n", argv[0]); return 2; }

    std::ifstream f(fichier);
    if (!f) { std::fprintf(stderr, "Fichier illisible : %s\n", fichier.c_str()); return 2; }
    int lignes = 0, echecs = 0;
    std::set<std::string> vus;
    std::string texte;
    while (std::getline(f, texte)) {
        if (texte.empty() || texte[0] == '#') continue;
        const auto c = decouper(texte, '\t');
        if (c.size() != 9) { std::fprintf(stderr, "Ligne mal formée : %s\n", texte.c_str()); return 2; }
        Ligne attendu{c[0], c[1], c[5], std::atoi(c[2].c_str()), std::atoi(c[3].c_str()), std::atoi(c[4].c_str()), std::atoi(c[6].c_str()),
                      unsigned(std::strtoul(c[7].c_str(), nullptr, 16)), unsigned(std::strtoul(c[8].c_str(), nullptr, 16))};
        Ligne obtenu = attendu;
        std::string erreur;
        ++lignes;
        vus.insert(attendu.config);
        if (!rejouer(obtenu, erreur)) {
            ++echecs;
            std::printf("ECHEC\t%s\t%s\n", texte.c_str(), erreur.c_str());
        } else if (obtenu.materiaux != attendu.materiaux || obtenu.etat != attendu.etat) {
            ++echecs;
            std::printf("DIFFERENT\t%s\tobtenu %08x %08x\n", texte.c_str(), obtenu.materiaux, obtenu.etat);
        }
    }
    for (const auto& id : deterministes)
        if (!vus.count(id)) { ++echecs; std::printf("MANQUE\t%s\taucune ligne de référence pour ce préréglage\n", id.c_str()); }
    std::printf("%d lignes rejouées, %d échecs\n", lignes, echecs);
    return echecs ? 1 : 0;
}
