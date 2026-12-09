#include "configuration.hpp"
#include "formes_personnages.hpp"
#include "scenes.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <memory>
#include <vector>

namespace {
constexpr int largeur = 128, hauteur = 96, cloison = 96;
using Monde = std::unique_ptr<void, void (*)(void*)>;
using Bandes = std::vector<SbxBande>;

sbx::Scene cuve(int profondeur) {
    sbx::Scene s;
    s.largeur = largeur;
    s.hauteur = hauteur;
    s.graine = 1;
    s.materiaux.assign(largeur * hauteur, SBX_AIR);
    s.temperature.assign(s.materiaux.size(), 180);
    s.humidite.assign(s.materiaux.size(), 0);
    for (int y = 0; y < hauteur; ++y) {
        for (int x = 0; x < largeur; ++x) {
            if (x == cloison)
                s.materiaux[y * largeur + x] = SBX_ROCHE;
            else if (y >= hauteur - profondeur)
                s.materiaux[y * largeur + x] = SBX_EAU;
        }
    }
    return s;
}
void rectangle(Bandes& b, int gauche, int droite, int haut, int bas) {
    for (int y = haut; y < bas; ++y)
        b.push_back({y, gauche, droite});
}

struct Cuve {
    const SbxMoteur& m;
    Monde monde;
    std::vector<uint8_t> image;
    Cuve(const sbx::Configuration& c, const sbx::Scene& s)
        : m(*c.moteur), monde(c.creer(s.contrat()), m.detruire), image(s.materiaux.size()) {}
    void lire() { m.materiaux(monde.get(), image.data()); }
    std::array<int64_t, 2> masses() const {
        return {m.masse_eau ? m.masse_eau(monde.get()) : std::count(image.begin(), image.end(), SBX_EAU),
                m.masse_sable ? m.masse_sable(monde.get())
                              : std::count(image.begin(), image.end(), SBX_SABLE)};
    }
    // La plus grande nappe reste identifiable lorsqu'un lit de sable isole
    // les petites poches d'eau du fond. Les gouttes en vol ne servent pas de jauge.
    double niveau(int gauche, int droite) const {
        std::vector<uint8_t> vus(image.size());
        std::vector<int> file, nappe;
        auto ajouter = [&](int p) {
            if (!vus[p] && image[p] == SBX_EAU) {
                vus[p] = 1;
                file.push_back(p);
            }
        };
        for (int y = 0; y < hauteur; ++y)
            for (int x = gauche; x < droite; ++x) {
                const int debut = y * largeur + x;
                if (vus[debut] || image[debut] != SBX_EAU) continue;
                file.clear();
                ajouter(debut);
                for (size_t j = 0; j < file.size(); ++j) {
                    const int p = file[j], col = p % largeur;
                    if (col > gauche) ajouter(p - 1);
                    if (col + 1 < droite) ajouter(p + 1);
                    if (p >= largeur) ajouter(p - largeur);
                    if (p < (hauteur - 1) * largeur) ajouter(p + largeur);
                }
                if (file.size() > nappe.size()) nappe.swap(file);
            }
        std::vector<int> surface(droite - gauche, hauteur);
        for (int p : nappe) {
            auto& y = surface[p % largeur - gauche];
            y = std::min(y, p / largeur);
        }
        double somme = 0;
        int jauges = 0;
        for (int x = gauche; x < droite; ++x) {
            const int y = surface[x - gauche];
            bool emerge = false;
            for (int j = 0; j < y && !emerge; ++j)
                emerge = image[j * largeur + x] == SBX_CORPS;
            if (!emerge) {
                somme += hauteur - y;
                ++jauges;
            }
        }
        return jauges ? somme / jauges : 0.;
    }
};
bool personnagesEtObjet(const sbx::Configuration& c) {
    const auto base = cuve(72);
    auto scene = base;
    for (int x : {22, 72}) {
        const SbxPoint pied{x, hauteur - 1};
        scene.parcours.push_back({SBX_HUMAIN, 32, 40, 2, -1, {pied, pied}});
    }
    Cuve bassin(c, scene), reference(c, base);
    if (!bassin.monde || !reference.monde) return false;
    const auto& m = bassin.m;
    sbx::Personnages acteurs;
    acteurs.charger(scene.contrat());
    Bandes arche;
    rectangle(arche, 38, 56, 64, 68);
    rectangle(arche, 38, 42, 68, 80);
    rectangle(arche, 52, 56, 68, 80);
    acteurs.fixerObjets(arche);
    reference.lire();
    const auto initial = reference.masses();
    const double maille =
        m.grille_physique ? double(hauteur) / m.grille_physique(bassin.monde.get()).hauteur : 1.;
    for (int phase = 0; phase < 3; ++phase) {
        if (phase == 1) {
            arche.clear();
            acteurs.fixerObjets({});
        }
        if (phase == 2) acteurs.charger(base.contrat());
        if (!acteurs.placer(m, bassin.monde.get())) return false;
        if (phase == 0) {
            // Le pinceau ne peut ajouter de matière à l'intérieur du linteau.
            m.deposer(bassin.monde.get(), 47, 66, 1, SBX_EAU);
            m.deposer(bassin.monde.get(), 47, 66, 1, SBX_SABLE);
        }
        acteurs.avancer(m, bassin.monde.get(), 400);
        m.avancer(reference.monde.get(), 400);
        bassin.lire();
        reference.lire();
        std::vector<uint8_t> forme(bassin.image.size());
        for (auto bande : arche)
            for (int x = bande.x0; x < bande.x1; ++x)
                forme[bande.y * largeur + x] = 1;
        for (const auto& a : acteurs.liste())
            sbx::parcourirSilhouette(a, acteurs.pas(), largeur, hauteur,
                                     [&](int x, int y, char) { forme[y * largeur + x] = 1; });
        for (size_t i = 0; i < forme.size(); ++i)
            if (bool(forme[i]) != (bassin.image[i] == SBX_CORPS)) return false;
        const double cible = double(std::count(forme.begin(), forme.end(), 1)) / cloison;
        const double hausse = bassin.niveau(0, cloison) - reference.niveau(0, cloison);
        if (bassin.masses() != initial || std::abs(hausse - cible) > maille) {
            std::fprintf(stderr, "%s : humains et arche, phase %d, hausse %.2f px pour %.2f attendus\n",
                         c.id().c_str(), phase, hausse, cible);
            return false;
        }
    }
    return true;
}

enum class EssaiMatiere { roche, sableEnChute, objetDansLitDeSable };

bool cloisonRapportee(const sbx::Configuration& c) {
    auto scene = cuve(0);
    for (int y = 0; y < hauteur; ++y) {
        scene.materiaux[y * largeur + cloison] = SBX_AIR;
        if (y >= hauteur / 2) std::fill_n(scene.materiaux.begin() + y * largeur, cloison, SBX_EAU);
    }
    Cuve bassin(c, scene);
    if (!bassin.monde) return false;
    bassin.lire();
    const auto initial = bassin.masses();
    Bandes paroi;
    rectangle(paroi, cloison, cloison + 1, 0, hauteur);
    const auto& m = bassin.m;
    if (!m.occuper(bassin.monde.get(), paroi.data(), int(paroi.size()))) return false;
    for (int n = 0; n < 8; ++n) {
        m.avancer(bassin.monde.get(), 60);
        bassin.lire();
        if (bassin.masses() != initial) return false;
        for (int y = 0; y < hauteur; ++y) {
            const auto debut = bassin.image.begin() + y * largeur;
            if (std::find(debut + cloison + 1, debut + largeur, SBX_EAU) != debut + largeur) {
                std::fprintf(stderr, "%s : eau de l’autre côté de la cloison rapportée au pas %d\n",
                             c.id().c_str(), (n + 1) * 60);
                return false;
            }
        }
    }
    return true;
}

bool materiauxNatifs(const sbx::Configuration& c, EssaiMatiere essai) {
    auto base = cuve(48);
    auto scene = base;
    const bool lit = essai == EssaiMatiere::objetDansLitDeSable;
    const bool chute = essai == EssaiMatiere::sableEnChute;
    if (chute) {
        for (int y = 8; y < 32; ++y)
            for (int x = 32; x < 64; ++x)
                scene.materiaux[y * largeur + x] = SBX_SABLE;
    } else {
        for (int x = 0; x < cloison; ++x)
            for (int j = 0; j < 8; ++j) {
                scene.materiaux[(hauteur - 8 + j) * largeur + x] = lit ? SBX_SABLE : SBX_ROCHE;
                scene.materiaux[(40 + j) * largeur + x] = SBX_EAU;
            }
        if (lit) base = scene;
    }
    Cuve bassin(c, scene), temoin(c, base);
    if (!bassin.monde || !temoin.monde) return false;
    bassin.lire();
    temoin.lire();
    const auto initial = bassin.masses();
    if (initial[0] != temoin.masses()[0]) return false;
    const auto& m = bassin.m;
    if (lit) {
        m.avancer(bassin.monde.get(), 300);
        m.avancer(temoin.monde.get(), 300);
        Bandes bloc;
        rectangle(bloc, 24, 72, 80, 95);  // traverse l'eau et les grains du fond
        if (!m.occuper(bassin.monde.get(), bloc.data(), int(bloc.size()))) return false;
    }
    const double maille =
        m.grille_physique ? double(hauteur) / m.grille_physique(bassin.monde.get()).hauteur : 1.;
    double hausse = 0, droite = 0;
    for (int i = 0; i < 10; ++i) {
        const int pas = i ? 12 : (lit ? 600 : 1600);
        m.avancer(bassin.monde.get(), pas);
        m.avancer(temoin.monde.get(), pas);
        bassin.lire();
        temoin.lire();
        if (bassin.masses() != initial) return false;
        const double niveau = bassin.niveau(0, cloison);
        if (chute) {
            for (int y = 0; y < int(hauteur - niveau) - 1; ++y)
                for (int x = 0; x < cloison; ++x)
                    if (bassin.image[y * largeur + x] == SBX_SABLE) {
                        std::fprintf(stderr, "%s : un grain reste émergé\n", c.id().c_str());
                        return false;
                    }
        }
        hausse += niveau - temoin.niveau(0, cloison);
        droite += bassin.niveau(cloison + 1, largeur) - temoin.niveau(cloison + 1, largeur);
    }
    const double cible = (lit ? 48. * 15 : 32. * 24) / cloison;
    if (std::abs(hausse / 10 - cible) <= maille && std::abs(droite / 10) <= maille) return true;
    std::fprintf(stderr, "%s %s : %+0.2f px, attendu %.2f, autre bassin %+0.2f, maille %.2f\n",
                 c.id().c_str(), lit ? "objet dans le sable" : chute ? "sable" : "roche", hausse / 10, cible, droite / 10,
                 maille);
    return false;
}
bool essai(const sbx::Configuration& c, bool exigerGpu, int& indisponibles) {
    const auto scene = cuve(48);
    Cuve bassin(c, scene), temoin(c, scene);
    const auto& m = bassin.m;
    if (!m.occuper || !bassin.monde || !temoin.monde) return false;
    for (int i = 0; i < m.nb_reglages; ++i)
        if (!std::strcmp(m.reglages[i].id, "gpu") && c.valeurs[i] &&
            m.reglage(bassin.monde.get(), i, -1) != c.valeurs[i]) {
            ++indisponibles;
            return !exigerGpu;
        }
    bassin.lire();
    const auto initial = bassin.masses();
    const double maille =
        m.grille_physique ? double(hauteur) / m.grille_physique(bassin.monde.get()).hauteur : 1.;
    const double tolerance = std::max(1., maille);
    bool ok = true;
    auto phase = [&](const char* nom, const Bandes& b, int largeurCorps, int haut, int bas) {
        if (!m.occuper(bassin.monde.get(), b.data(), int(b.size()))) {
            std::fprintf(stderr, "%s : %s refusé\n", c.id().c_str(), nom);
            return false;
        }
        double ecart = 0, droite = 0, cible = 0;
        for (int n = 0; n < 10; ++n) {
            m.avancer(bassin.monde.get(), n ? 12 : 360);
            m.avancer(temoin.monde.get(), n ? 12 : 360);
            bassin.lire();
            temoin.lire();
            if (bassin.masses() != initial) {
                std::fprintf(stderr, "%s : matière modifiée (%s)\n", c.id().c_str(), nom);
                return false;
            }
            for (auto v : b)
                for (int x = v.x0; x < v.x1; ++x) {
                    const int p = v.y * largeur + x;
                    SbxPixel px{};
                    if (bassin.image[p] != SBX_CORPS ||
                        (m.inspecter &&
                         (!m.inspecter(bassin.monde.get(), x, v.y, &px) || px.materiau != SBX_CORPS)))
                        return false;
                }
            const double h0 = temoin.niveau(0, cloison);
            double basNiveau = 0, hautNiveau = hauteur - h0;
            for (int j = 0; j < 36; ++j) {
                const double dh = .5 * (basNiveau + hautNiveau);
                const double aire =
                    largeurCorps * std::clamp(bas - (hauteur - h0 - dh), 0., double(bas - haut));
                if (cloison * dh < aire)
                    basNiveau = dh;
                else
                    hautNiveau = dh;
            }
            cible += .5 * (basNiveau + hautNiveau);
            ecart += bassin.niveau(0, cloison) - h0;
            droite += bassin.niveau(cloison + 1, largeur) - temoin.niveau(cloison + 1, largeur);
        }
        ecart /= 10;
        cible /= 10;
        droite /= 10;
        const bool conforme = std::abs(ecart - cible) <= tolerance && std::abs(droite) <= tolerance;
        if (!conforme)
            std::fprintf(stderr, "%s %s : %+0.2f px, attendu %+0.2f, autre bassin %+0.2f, tolérance %.2f\n",
                         c.id().c_str(), nom, ecart, cible, droite, tolerance);
        return conforme;
    };
    Bandes un;
    rectangle(un, 16, 48, 64, 88);
    Bandes air;
    rectangle(air, 16, 48, 0, 10);
    Bandes partiel;
    rectangle(partiel, 16, 48, 28, 64);
    Bandes deux = un;
    rectangle(deux, 55, 87, 64, 88);
    // L'ajout d'une bande à l'intérieur d'un corps ne change pas l'aire.
    rectangle(deux, 21, 32, 70, 78);
    ok &= phase("hors de l'eau", air, 32, 0, 10);
    ok &= phase("immersion partielle", partiel, 32, 28, 64);
    ok &= phase("immersion complète", un, 32, 64, 88);
    ok &= phase("deux éléments et recouvrement", deux, 64, 64, 88);
    ok &= phase("retrait", {}, 0, 0, 0);
    // Cuve saturée. La géométrie refusée doit rester sans effet.
    auto pleine = cuve(hauteur);
    for (int y = 0; y < hauteur; ++y)
        for (int x = cloison + 1; x < largeur; ++x)
            pleine.materiaux[y * largeur + x] = SBX_AIR;
    Cuve ferme(c, pleine);
    if (!ferme.monde) return false;
    ferme.lire();
    const auto avant = ferme.image;
    if (m.occuper(ferme.monde.get(), un.data(), int(un.size()))) {
        std::fprintf(stderr, "%s : insertion acceptée dans une cuve pleine\n", c.id().c_str());
        ok = false;
    }
    ferme.lire();
    ok &= ferme.image == avant;
    // Les variantes de réglage parcourent toutes le même protocole.
    for (auto sceneMatiere : {EssaiMatiere::roche, EssaiMatiere::sableEnChute, EssaiMatiere::objetDansLitDeSable})
        ok &= materiauxNatifs(c, sceneMatiere);
    ok &= personnagesEtObjet(c);
    ok &= cloisonRapportee(c);
    return ok;
}
} // namespace
int main(int argc, char** argv) {
    const int fils = sbx_fils();
    bool ok = true;
    int nombre = 0, indisponibles = 0;
    // --exiger-gpu : seulement les configurations avec le réglage gpu en marche,
    // et l'échec si la carte manque. --sans-gpu : toutes les autres. Les deux
    // ensemble couvrent la matrice ; sans argument, tout est essayé d'un coup.
    const bool gpu = argc == 2 && !std::strcmp(argv[1], "--exiger-gpu");
    const bool sansGpu = argc == 2 && !std::strcmp(argv[1], "--sans-gpu");
    for (const auto& c : sbx::matrice()) {
        // Vue de dessus : pas de coupe verticale où plonger un corps.
        if (c.moteur->capacites & SBX_VUE_DESSUS) continue;
        if (gpu || sansGpu) {
            bool demande = false;
            for (int i = 0; i < c.moteur->nb_reglages; ++i)
                if (!std::strcmp(c.moteur->reglages[i].id, "gpu")) demande = c.valeurs[i] != 0;
            if (demande != gpu) continue;
        } else if (argc == 2 && c.id() != argv[1])
            continue;
        ++nombre;
        // Un moteur déterministe donne la même grille quel que soit le nombre
        // de fils : il les prend tous, le résultat de l'essai n'en dépend pas.
        sbx_fixer_fils(c.moteur->capacites & SBX_DETERMINISTE ? fils : 1);
        ok &= essai(c, gpu, indisponibles);
    }
    std::printf("%d configurations de déplacement de volume vérifiées, %d GPU indisponibles\n",
                nombre - indisponibles, indisponibles);
    return nombre > indisponibles && ok ? 0 : 1;
}
