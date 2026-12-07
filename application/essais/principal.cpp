// Essais du moteur principal (issue #69).
//
// 1. Sans corps, il donne la même grille (matériaux et état) que Margolus avec
//    état, tuiles, surface et flux (préréglage cpp-flux-tuile), dont il reprend
//    la règle : ses accélérations ne doivent rien changer à ce qui est calculé.
//    Quand la règle du moteur principal changera volontairement, cet essai sera
//    remplacé par ses propres empreintes de référence.
// 2. Avec les personnages, où il ne consulte que l'eau proche d'un corps, la
//    matière se conserve au pixel près, les acteurs avancent, et la grille est
//    la même quel que soit le nombre de fils.
// 3. Recherche bornée de volumes.hpp (revue de la PR #71) : un corps retiré
//    d'un bras couvert ne laisse pas de poche d'air, et un corps qui se
//    déplace sous l'eau à volume constant ne parcourt pas plus d'eau en
//    profondeur que près de la surface.
#include "configuration.hpp"
#include "personnages.hpp"
#include "scenes.hpp"
#include "volumes.hpp"

#include <algorithm>
#include <array>
#include <cstdio>
#include <memory>
#include <vector>

namespace {
using Monde = std::unique_ptr<void, void (*)(void*)>;

bool memeGrilleQueMargolus(const sbx::Configuration& principal, const sbx::Configuration& margolus,
                           const sbx::DefinitionScene& def, int w, int h, int fils) {
    sbx_fixer_fils(fils);
    const auto scene = sbx::construireScene(def, w, h, 1);
    const auto contrat = scene.contrat();
    Monde a(principal.creer(contrat), principal.moteur->detruire), b(margolus.creer(contrat), margolus.moteur->detruire);
    if (!a || !b) {
        std::fprintf(stderr, "%s %d x %d : création refusée\n", def.id, w, h);
        return false;
    }
    std::vector<std::uint8_t> ga(scene.materiaux.size()), gb(ga.size());
    for (int pas = 1; pas <= 400; ++pas) {
        // Dépôts au pinceau pendant la première moitié, comme dans la coquille.
        if (pas <= 200 && pas % 3 == 0) {
            for (const auto* m : {&principal, &margolus}) {
                void* monde = m == &principal ? a.get() : b.get();
                m->moteur->deposer(monde, w / 3, h / 8, 3, SBX_SABLE);
                m->moteur->deposer(monde, 2 * w / 3, h / 8, 3, SBX_EAU);
            }
        }
        principal.moteur->avancer(a.get(), 1);
        margolus.moteur->avancer(b.get(), 1);
        if (pas % 50) continue;
        principal.moteur->materiaux(a.get(), ga.data());
        margolus.moteur->materiaux(b.get(), gb.data());
        if (ga != gb || sbx::empreinteEtat(*principal.moteur, a.get(), w, h) != sbx::empreinteEtat(*margolus.moteur, b.get(), w, h)) {
            std::fprintf(stderr, "%s %d x %d, %d fil(s) : grille différente de cpp-flux-tuile au pas %d\n", def.id, w, h, fils, pas);
            return false;
        }
    }
    return true;
}

struct Bilan {
    bool ok = false;
    std::uint32_t empreinte = 0;
};

Bilan avecPersonnages(const sbx::Configuration& config, const char* idScene, int w, int h, int fils) {
    sbx_fixer_fils(fils);
    const auto scene = sbx::construireScene(*sbx::trouverScene(idScene), w, h, 1);
    const auto contrat = scene.contrat();
    const auto& moteur = *config.moteur;
    Monde monde(config.creer(contrat), moteur.detruire);
    sbx::Personnages acteurs;
    acteurs.charger(contrat);
    if (!monde || acteurs.liste().empty() || !acteurs.placer(moteur, monde.get())) {
        std::fprintf(stderr, "%s %d x %d : placement initial refusé\n", idScene, w, h);
        return {};
    }
    std::vector<std::uint8_t> image(scene.materiaux.size());
    const auto compter = [&](int m) { return std::count(image.begin(), image.end(), std::uint8_t(m)); };
    moteur.materiaux(monde.get(), image.data());
    const auto eau = compter(SBX_EAU), sable = compter(SBX_SABLE);
    constexpr int duree = 1500;
    std::vector<int> aMiParcours(acteurs.liste().size());
    for (int pas = 1; pas <= duree; ++pas) {
        acteurs.avancer(moteur, monde.get());
        if (pas == duree / 2)
            for (std::size_t i = 0; i < aMiParcours.size(); ++i) aMiParcours[i] = acteurs.liste()[i].passages;
        if (pas % 100) continue;
        moteur.materiaux(monde.get(), image.data());
        if (compter(SBX_EAU) != eau || compter(SBX_SABLE) != sable) {
            std::fprintf(stderr, "%s %d x %d, pas %d : %td pixels d'eau au lieu de %td, %td de sable au lieu de %td\n",
                         idScene, w, h, pas, compter(SBX_EAU), eau, compter(SBX_SABLE), sable);
            return {};
        }
    }
    for (std::size_t i = 0; i < aMiParcours.size(); ++i) {
        const auto& acteur = acteurs.liste()[i];
        if (acteur.passages == aMiParcours[i]) {
            std::fprintf(stderr, "%s %d x %d : l'acteur %zu n'avance plus après %d passages\n", idScene, w, h, i, acteur.passages);
            return {};
        }
    }
    return {true, sbx::empreinte(image.data(), image.size())};
}

// Cuve en U de 32 × 512 : deux bras de 6 pixels, le gauche fermé en haut à
// y = 70, le droit ouvert avec l'eau à y = 40 ; ils communiquent sous y = 500.
// Un objet de 3 × 4 est posé dans le bras gauche à y = 180, puis retiré.
bool retraitDansUnBrasCouvert(const sbx::Configuration& config) {
    constexpr int w = 32, h = 512, plafond = 70, niveau = 40, jonction = 500;
    constexpr int gauche0 = 8, gauche1 = 14, droite0 = 18, droite1 = 24;
    sbx::Scene s;
    s.largeur = w; s.hauteur = h; s.graine = 1;
    s.materiaux.assign(std::size_t(w) * h, SBX_ROCHE);
    s.temperature.assign(s.materiaux.size(), 180);
    s.humidite.assign(s.materiaux.size(), 0);
    for (int y = 0; y < h - 2; ++y)
        for (int x = gauche0; x < droite1; ++x) {
            const bool brasGauche = x < gauche1, brasDroit = x >= droite0;
            if (!brasGauche && !brasDroit && y < jonction) continue;
            if (brasGauche && y < plafond) continue;
            s.materiaux[std::size_t(y) * w + x] = (brasDroit || y >= jonction) && y < niveau ? SBX_AIR : SBX_EAU;
        }
    const auto& moteur = *config.moteur;
    Monde monde(config.creer(s.contrat()), moteur.detruire);
    if (!monde) return false;
    std::vector<std::uint8_t> image(s.materiaux.size());
    const auto eau = std::count(s.materiaux.begin(), s.materiaux.end(), std::uint8_t(SBX_EAU));
    std::vector<SbxBande> objet;
    for (int y = 180; y < 184; ++y) objet.push_back({y, gauche0 + 1, gauche0 + 4});
    const auto verifier = [&](const char* moment, int niveauAttendu) {
        moteur.materiaux(monde.get(), image.data());
        long airGauche = 0;
        for (int y = plafond; y < jonction; ++y)
            for (int x = gauche0; x < gauche1; ++x) airGauche += image[std::size_t(y) * w + x] == SBX_AIR;
        int haut = h, bas = 0;
        for (int x = droite0; x < droite1; ++x) {
            int y = 0;
            while (y < h && image[std::size_t(y) * w + x] != SBX_EAU) ++y;
            haut = std::min(haut, y);
            bas = std::max(bas, y);
        }
        const auto eauVue = std::count(image.begin(), image.end(), std::uint8_t(SBX_EAU));
        if (airGauche == 0 && haut == niveauAttendu && bas == niveauAttendu && eauVue == eau) return true;
        std::fprintf(stderr, "U couvert, %s : %ld pixels d'air dans le bras gauche, bras droit entre y = %d et %d (attendu %d), %td pixels d'eau (attendu %td)\n",
                     moment, airGauche, haut, bas, niveauAttendu, eauVue, eau);
        return false;
    };
    if (!moteur.occuper(monde.get(), objet.data(), int(objet.size()))) return false;
    moteur.avancer(monde.get(), 400);
    if (!verifier("objet posé", niveau - 2)) return false;
    if (!moteur.occuper(monde.get(), nullptr, 0)) return false;
    if (!verifier("objet retiré", niveau)) return false;
    moteur.avancer(monde.get(), 400);
    return verifier("400 pas après le retrait", niveau);
}

// Cuve ouverte de 512 × 512 : un carré de 4 × 4 descend d'un pixel sous l'eau.
// Le nombre de pixels d'eau parcourus ne doit pas dépendre de la profondeur.
bool translationSousLEau() {
    constexpr int w = 512, h = 512, surface = 128, limite = 2048;
    for (const int profondeur : {8, 128, 256}) {
        std::vector<std::uint8_t> grille(std::size_t(w) * h, SBX_AIR);
        for (int y = surface; y < h; ++y) std::fill_n(grille.begin() + std::size_t(y) * w, w, std::uint8_t(SBX_EAU));
        sbx::DeplacementVolume corps;
        corps.limite = limite;
        const auto lire = [&](int p) { return int(grille[std::size_t(p)]); };
        const auto roche = [&](int p) { return grille[std::size_t(p)] == SBX_ROCHE; };
        const auto poser = [&](int haut) {
            std::vector<SbxBande> carre;
            for (int y = haut; y < haut + 4; ++y) carre.push_back({y, 254, 258});
            if (!corps.preparer(w, h, carre.data(), int(carre.size()), lire, roche, [](bool ok) { return ok; })) return false;
            for (const int p : corps.volume.sorties) grille[std::size_t(p)] = SBX_AIR;
            for (const auto& [de, vers] : corps.mouvements) std::swap(grille[std::size_t(de)], grille[std::size_t(vers)]);
            for (const int p : corps.volume.entrees) grille[std::size_t(p)] = SBX_ROCHE;
            return true;
        };
        if (!poser(surface + profondeur)) return false;
        const auto eau = std::count(grille.begin(), grille.end(), std::uint8_t(SBX_EAU));
        if (!poser(surface + profondeur + 1)) return false;
        long bulles = 0;
        for (int y = surface + 2; y < h; ++y)
            for (int x = 0; x < w; ++x) bulles += grille[std::size_t(y) * w + x] == SBX_AIR;
        const auto eauApres = std::count(grille.begin(), grille.end(), std::uint8_t(SBX_EAU));
        if (corps.parcourus > 2 * limite || bulles || eauApres != eau) {
            std::fprintf(stderr, "translation à %d pixels sous la surface : %zu pixels d'eau parcourus (limite %d), %ld bulles, %td pixels d'eau au lieu de %td\n",
                         profondeur, corps.parcourus, limite, bulles, eauApres, eau);
            return false;
        }
    }
    return true;
}
} // namespace

int main() {
    sbx::Configuration principal, margolus;
    if (!sbx::lireConfiguration("principal", principal) || !sbx::lireConfiguration("cpp-flux-tuile", margolus)) return 1;
    // Le moteur principal est celui que la coquille et le banc ouvrent en premier.
    if (!(sbx::prereglages().front() == principal)) {
        std::fputs("le moteur principal n'est pas le premier préréglage\n", stderr);
        return 1;
    }
    if (!retraitDansUnBrasCouvert(principal) || !translationSousLEau()) return 1;
    const int tousLesFils = std::max(4, sbx_fils());
    for (const auto& def : sbx::scenes())
        for (const auto taille : {std::array<int, 2>{320, 180}, {960, 540}})
            for (const int fils : {1, tousLesFils})
                if (!memeGrilleQueMargolus(principal, margolus, def, taille[0], taille[1], fils)) return 1;
    for (const char* scene : {"personnages", "confluence"})
        for (const auto taille : {std::array<int, 2>{320, 180}, {960, 540}}) {
            const Bilan un = avecPersonnages(principal, scene, taille[0], taille[1], 1);
            const Bilan plusieurs = avecPersonnages(principal, scene, taille[0], taille[1], tousLesFils);
            if (!un.ok || !plusieurs.ok) return 1;
            if (un.empreinte != plusieurs.empreinte) {
                std::fprintf(stderr, "%s %d x %d : la grille dépend du nombre de fils\n", scene, taille[0], taille[1]);
                return 1;
            }
        }
    return 0;
}
