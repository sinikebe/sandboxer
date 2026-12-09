// Empreintes de référence des configurations (issue #33), sans fenêtre.
//
// Le fichier essais/empreintes-reference.tsv fixe la grille attendue de chaque
// préréglage ; ce programme rejoue chaque ligne et compare. LBM : les lignes
// viennent de l'ancien moteur (branche dev, commit f8c2f7c), que le préréglage
// doit redonner pixel pour pixel. Margolus et Pixels : leurs règles ont changé
// (issues #40 et #44), les lignes ont été relevées sur les nouveaux moteurs
// avec --ecrire.
// Quand un changement voulu modifie des grilles, régénérer les lignes
// concernées avec --ecrire et vérifier que les autres ne bougent pas.
//
//   sandboxer-empreintes --verifier essais/empreintes-reference.tsv
//   sandboxer-empreintes --verifier essais/empreintes-reference.tsv --gpu
//   sandboxer-empreintes --ecrire [--moteurs config,config]
//
// --gpu rejoue, avec le réglage « gpu » à « oui », les lignes à un fil des
// moteurs qui ont ce réglage : la carte graphique doit donner les mêmes
// empreintes que le CPU. Code 3 si aucun GPU n'est disponible.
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
// --verifier échoue (code 1) si une empreinte diffère, si une ligne est en
// double, ou s'il manque dans le fichier une des simulations que --ecrire
// produit pour les préréglages déterministes. Il vérifie aussi qu'un moteur
// créé sans valeurs prend bien son premier préréglage.
#include "configuration.hpp"
#include "scenes.hpp"
#include "personnages.hpp"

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

int reglageGpu(const SbxMoteur& m) {
    for (int i = 0; i < m.nb_reglages; ++i)
        if (!std::strcmp(m.reglages[i].id, "gpu")) return i;
    return -1;
}

bool rejouer(Ligne& l, std::string& erreur, bool gpu = false) {
    sbx::Configuration c;
    if (!sbx::lireConfiguration(l.config, c, &erreur)) return false;
    if (gpu) c.valeurs[std::size_t(reglageGpu(*c.moteur))] = 1;
    const auto* def = sbx::trouverScene(l.scene);
    if (!def) { erreur = "scène inconnue : " + l.scene; return false; }
    const SbxMoteur& m = *c.moteur;
    const int w = l.largeur, h = l.hauteur;
    sbx_fixer_fils(l.fils);
    const sbx::Scene s = sbx::construireScene(*def, w, h, 1);
    const SbxScene contrat = s.contrat();
    sbx::Personnages personnages;
    personnages.charger(contrat);
    auto creer = [&](const sbx::Configuration& configuration) -> void* {
        void* w = configuration.creer(contrat);
        if (w && !personnages.placer(m,w)) { m.detruire(w); return nullptr; }
        return w;
    };
    void* monde = nullptr;
    if (l.scenario == "libre") {
        if ((monde = creer(c))) personnages.avancer(m, monde, l.pas);
    } else if (l.scenario == "jet") {
        if ((monde = creer(c))) {
            const int r = w / 384 > 1 ? w / 384 : 1, repos = l.pas / 4;
            for (int i = 0; i < l.pas - repos; ++i) {
                m.deposer(monde, w * 736 / 960, h * 9 / 540, r, SBX_SABLE);
                m.deposer(monde, w / 4, h * 9 / 540, r, SBX_EAU);
                personnages.avancer(m, monde, 1);
            }
            personnages.avancer(m, monde, repos);
        }
    } else if (l.scenario == "bascule") {
        const int niveau = reglageNiveau(m);
        if (niveau < 0) { erreur = "pas de mise à niveau à chaud pour " + l.config; return false; }
        sbx::Configuration coupe = c;
        coupe.valeurs[std::size_t(niveau)] = 0;
        if ((monde = creer(coupe))) {
            const int avant = l.pas * 3 / 8;
            personnages.avancer(m, monde, avant);
            if (m.reglage(monde, niveau, c.valeurs[std::size_t(niveau)]) != c.valeurs[std::size_t(niveau)]) {
                m.detruire(monde);
                erreur = "réglage refusé à chaud";
                return false;
            }
            personnages.avancer(m, monde, l.pas - avant);
        }
    } else { erreur = "scénario inconnu : " + l.scenario; return false; }
    if (!monde) { erreur = "création impossible"; return false; }
    if (gpu && (!m.reglage || m.reglage(monde, reglageGpu(m), -1) != 1)) {
        m.detruire(monde);
        erreur = "GPU indisponible";
        return false;
    }

    std::vector<std::uint8_t> g(std::size_t(w) * h);
    m.materiaux(monde, g.data());
    l.materiaux = sbx::empreinte(g.data(), g.size());
    l.etat = sbx::empreinteEtat(m, monde, w, h);
    m.detruire(monde);
    return true;
}

void ecrire(const Ligne& l) {
    std::printf("%s\t%s\t%d\t%d\t%d\t%s\t%d\t%08x\t%08x\n", l.config.c_str(), l.scene.c_str(), l.largeur, l.hauteur, l.fils,
                l.scenario.c_str(), l.pas, l.materiaux, l.etat);
}

// Les simulations de référence attendues pour ces configurations : c'est la
// liste que --ecrire produit et que --verifier exige en entier dans le fichier.
bool attendues(const std::vector<std::string>& ids, std::vector<Ligne>& lignes, std::string& erreur) {
    const int tailles[][2] = {{201, 113}, {320, 180}, {960, 540}};
    for (const auto& id : ids) {
        sbx::Configuration c;
        if (!sbx::lireConfiguration(id, c, &erreur)) return false;
        const int niveau = reglageNiveau(*c.moteur);
        // À cette échelle, le pixel de semelle conservé depuis le build 150
        // modifie l'eau déplacée par les personnages, même sans interaction.
        if (id == "principal") lignes.push_back(Ligne{id, "confluence", "libre", 144, 81, 1, 400});
        for (const auto& t : tailles)
            for (int fils : {1, 2, 4})
                for (const auto& def : sbx::scenes()) {
                    // Une scène à personnages demande au moteur de leur faire de la
                    // place (occuper) : sans cela, pas de référence pour cette scène.
                    if (!c.moteur->occuper && !sbx::construireScene(def, 64, 36, 1).parcours.empty()) continue;
                    std::vector<std::string> scenarios{"libre"};
                    if (!std::strcmp(def.id, "chute")) scenarios.push_back("jet");
                    if (niveau >= 0 && c.valeurs[std::size_t(niveau)] && (!std::strcmp(def.id, "barrage") || !std::strcmp(def.id, "u-ouvert")))
                        scenarios.push_back("bascule");
                    for (const auto& sc : scenarios) lignes.push_back(Ligne{id, def.id, sc, t[0], t[1], fils, 400});
                }
    }
    return true;
}

// Contrat : créé sans valeurs, un moteur prend son premier préréglage. Un
// moteur qui sait relire ses réglages (reglage, facultatif) est comparé valeur
// par valeur ; tous sont comparés par la grille obtenue après 100 pas, sur la
// même scène et la même graine, avec et sans les valeurs du premier préréglage.
// Rend le nombre d'écarts.
int verifierDefauts() {
    int echecs = 0;
    const int w = 64, h = 36;
    const sbx::Scene s = sbx::construireScene(*sbx::trouverScene("chute"), w, h, 1);
    const SbxScene contrat = s.contrat();
    sbx_fixer_fils(1);
    for (int k = 0; k < sbx_nb_moteurs; ++k) {
        const SbxMoteur& m = *sbx_moteurs[k];
        void* defaut = m.creer(&contrat, nullptr);
        void* premier = m.creer(&contrat, m.prereglages[0].valeurs);
        if (!defaut || !premier) {
            ++echecs;
            std::printf("DEFAUT\t%s\tcréation impossible %s\n", m.id, defaut ? "avec le premier préréglage" : "sans valeurs");
            if (defaut) m.detruire(defaut);
            if (premier) m.detruire(premier);
            continue;
        }
        if (m.reglage)
            for (int i = 0; i < m.nb_reglages; ++i) {
                const int obtenu = m.reglage(defaut, i, -1), voulu = m.prereglages[0].valeurs[i];
                if (obtenu == voulu) continue;
                ++echecs;
                std::printf("DEFAUT\t%s\t%s\tobtenu %s, préréglage %s : %s\n", m.id, m.reglages[i].id,
                            obtenu >= 0 && obtenu < m.reglages[i].nb_valeurs ? m.reglages[i].valeurs[obtenu] : "?",
                            m.prereglages[0].id, m.reglages[i].valeurs[voulu]);
            }
        std::vector<std::uint8_t> a(std::size_t(w) * h), b(a.size());
        m.avancer(defaut, 100);
        m.avancer(premier, 100);
        m.materiaux(defaut, a.data());
        m.materiaux(premier, b.data());
        if (a != b) {
            ++echecs;
            std::printf("DEFAUT\t%s\tgrille différente du préréglage %s après 100 pas\n", m.id, m.prereglages[0].id);
        }
        m.detruire(defaut);
        m.detruire(premier);
    }
    return echecs;
}

std::string cle(const Ligne& l) {
    // Un ancien relevé peut omettre un réglage ajouté depuis, par exemple gpu=non.
    // Les deux écritures désignent le même essai, y compris pour les doublons.
    sbx::Configuration c;
    const auto id = sbx::lireConfiguration(l.config, c) ? c.id() : l.config;
    return id + "\t" + l.scene + "\t" + std::to_string(l.largeur) + "\t" + std::to_string(l.hauteur) + "\t" +
           std::to_string(l.fils) + "\t" + l.scenario + "\t" + std::to_string(l.pas);
}

} // namespace

int main(int argc, char** argv) {
    std::string fichier;
    std::vector<std::string> ids;
    bool ecrit = false, gpu = false;
    for (int i = 1; i < argc; ++i) {
        const char* a = argv[i];
        const char* v = i + 1 < argc ? argv[i + 1] : nullptr;
        if (!std::strcmp(a, "--verifier") && v) { fichier = v; ++i; }
        else if (!std::strcmp(a, "--ecrire")) ecrit = true;
        else if (!std::strcmp(a, "--gpu")) gpu = true;
        else if (!std::strcmp(a, "--moteurs") && v) { ids = decouper(v, ','); ++i; }
        else { std::fprintf(stderr, "Usage : %s --verifier fichier | --ecrire [--moteurs config,config]\n", argv[0]); return 2; }
    }
    // Configurations de référence : les préréglages dont la grille ne dépend pas
    // du nombre de fils,
    std::vector<std::string> deterministes;
    for (const auto& c : sbx::prereglages()) if (c.moteur->capacites & SBX_DETERMINISTE) deterministes.push_back(c.id());
    // Les anciens moteurs dans leur mode coupé (tuiles, passe de mise à niveau
    // ou passe de surface coupées), désignés par la configuration équivalente.
    for (const char* id : {"margolus:etat=non+tuiles=non+surface=non+niveau=aucun",
                           "margolus:etat=oui+tuiles=non+surface=oui+niveau=aucun",
                           "margolus:etat=oui+tuiles=oui+surface=oui+niveau=aucun", "pixels:niveau=aucun"})
        deterministes.push_back(id);

    if (ecrit) {
        if (ids.empty()) ids = deterministes;
        std::vector<Ligne> lignes;
        std::string erreur;
        if (!attendues(ids, lignes, erreur)) { std::fprintf(stderr, "%s\n", erreur.c_str()); return 2; }
        for (auto& l : lignes) {
            if (!rejouer(l, erreur)) { std::fprintf(stderr, "%s : %s\n", l.config.c_str(), erreur.c_str()); return 1; }
            ecrire(l);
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
        if (gpu) {
            // Même référence, calculée par la carte graphique.
            sbx::Configuration c;
            if (attendu.fils != 1 || !sbx::lireConfiguration(attendu.config, c) || reglageGpu(*c.moteur) < 0) continue;
            ++lignes;
            if (!rejouer(obtenu, erreur, true)) {
                if (erreur == "GPU indisponible") { std::printf("GPU indisponible : rien n'est vérifié\n"); return 3; }
                ++echecs;
                std::printf("ECHEC GPU\t%s\t%s\n", texte.c_str(), erreur.c_str());
            } else if (obtenu.materiaux != attendu.materiaux || obtenu.etat != attendu.etat) {
                ++echecs;
                std::printf("DIFFERENT GPU\t%s\tobtenu %08x %08x\n", texte.c_str(), obtenu.materiaux, obtenu.etat);
            }
            continue;
        }
        ++lignes;
        if (!vus.insert(cle(attendu)).second) {
            ++echecs;
            std::printf("DOUBLON\t%s\n", texte.c_str());
            continue;
        }
        if (!rejouer(obtenu, erreur)) {
            ++echecs;
            std::printf("ECHEC\t%s\t%s\n", texte.c_str(), erreur.c_str());
        } else if (obtenu.materiaux != attendu.materiaux || obtenu.etat != attendu.etat) {
            ++echecs;
            std::printf("DIFFERENT\t%s\tobtenu %08x %08x\n", texte.c_str(), obtenu.materiaux, obtenu.etat);
        }
    }
    if (gpu) {
        std::printf("GPU : %d lignes rejouées sur la carte graphique, %d échecs\n", lignes, echecs);
        return echecs ? 1 : 0;
    }
    // Couverture : chaque simulation attendue doit avoir sa ligne de référence.
    std::vector<Ligne> voulues;
    std::string erreur;
    if (!attendues(deterministes, voulues, erreur)) { std::fprintf(stderr, "%s\n", erreur.c_str()); return 2; }
    int manquantes = 0;
    for (const auto& l : voulues)
        if (!vus.count(cle(l))) {
            ++echecs;
            ++manquantes;
            std::printf("MANQUE\t%s\n", cle(l).c_str());
        }
    const int defauts = verifierDefauts();
    echecs += defauts;
    std::printf("Préréglage par défaut : %d moteurs créés sans valeurs, %d écarts\n", sbx_nb_moteurs, defauts);
    std::printf("Couverture : %zu références attendues, %d manquantes\n", voulues.size(), manquantes);
    std::printf("%d lignes rejouées, %d échecs\n", lignes, echecs);
    return echecs ? 1 : 0;
}
