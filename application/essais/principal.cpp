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

// Cuve en U de 48 × 512 : deux bras de 6 pixels, le gauche fermé en haut à
// y = 70, le droit ouvert avec l'eau à y = 40 ; ils communiquent sous y = 500.
// Un objet est posé dans le bras gauche, puis retiré (formes dans
// `retraitsDansUnBrasCouvert`).
// Avec `cavite`, une petite poche d'air fermée, plus basse que l'objet, est
// reliée au bras gauche : sa surface ne peut pas remplir les cases quittées.
// À chaque étape, le bras gauche ne contient pas d'air, l'eau est conservée, et
// l'air de la cavité comme le niveau du bras ouvert sont ceux de la recherche
// complète (préréglage de référence, qui parcourt toute la nappe).
struct EtatU { long airGauche, airCavite, eau; int haut, bas; };

struct FormeU { const char* nom; int x0, x1, y0, y1; };

bool retraitDansUnBrasCouvert(const sbx::Configuration& config, bool cavite, const FormeU& forme, std::vector<EtatU>& etapes) {
    constexpr int w = 48, h = 512, plafond = 70, niveau = 40, jonction = 500, fond = 511;
    constexpr int gauche0 = 12, gauche1 = 18, droite0 = 20, droite1 = 26;
    sbx::Scene s;
    s.largeur = w; s.hauteur = h; s.graine = 1;
    s.materiaux.assign(std::size_t(w) * h, SBX_ROCHE);
    s.temperature.assign(s.materiaux.size(), 180);
    s.humidite.assign(s.materiaux.size(), 0);
    const auto mettre = [&](int x, int y, int m) { s.materiaux[std::size_t(y) * w + x] = std::uint8_t(m); };
    for (int y = 0; y < fond; ++y) {
        for (int x = gauche0; x < gauche1; ++x) if (y >= plafond) mettre(x, y, SBX_EAU);
        for (int x = droite0; x < droite1; ++x) mettre(x, y, y < niveau ? SBX_AIR : SBX_EAU);
        for (int x = gauche1; x < droite0; ++x) if (y >= jonction) mettre(x, y, SBX_EAU);
    }
    if (cavite) {
        for (int y = 191; y <= 207; ++y)
            for (int x = 4; x < 8; ++x) mettre(x, y, y <= 197 ? SBX_AIR : SBX_EAU);
        for (int x = 8; x < gauche0; ++x) mettre(x, 207, SBX_EAU);
    }
    const auto& moteur = *config.moteur;
    Monde monde(config.creer(s.contrat()), moteur.detruire);
    if (!monde) return false;
    std::vector<std::uint8_t> image(s.materiaux.size());
    std::vector<SbxBande> objet;
    for (int y = forme.y0; y < forme.y1; ++y) objet.push_back({y, forme.x0, forme.x1, SBX_BANDE_FIXE});
    const auto relever = [&](const char* moment) {
        moteur.materiaux(monde.get(), image.data());
        EtatU e{0, 0, long(std::count(image.begin(), image.end(), std::uint8_t(SBX_EAU))), h, 0};
        for (int y = plafond; y < jonction; ++y)
            for (int x = gauche0; x < gauche1; ++x) e.airGauche += image[std::size_t(y) * w + x] == SBX_AIR;
        for (int y = 180; y < 220; ++y)
            for (int x = 0; x < gauche0; ++x) e.airCavite += image[std::size_t(y) * w + x] == SBX_AIR;
        for (int x = droite0; x < droite1; ++x) {
            int y = 0;
            while (y < h && image[std::size_t(y) * w + x] != SBX_EAU) ++y;
            e.haut = std::min(e.haut, y);
            e.bas = std::max(e.bas, y);
        }
        (void)moment;
        etapes.push_back(e);
    };
    etapes.clear();
    moteur.avancer(monde.get(), 400);
    relever("au repos");
    if (!moteur.occuper(monde.get(), objet.data(), int(objet.size()))) return false;
    moteur.avancer(monde.get(), 400);
    relever("objet posé");
    if (!moteur.occuper(monde.get(), nullptr, 0)) return false;
    relever("objet retiré");
    moteur.avancer(monde.get(), 4000);
    relever("4 000 pas après le retrait");
    return true;
}

bool retraitsDansUnBrasCouvert(const sbx::Configuration& principal, const sbx::Configuration& reference) {
    // Trois formes : l'eau passe autour de l'objet, l'objet bouche le bras,
    // une bande d'un pixel est collée au plafond du bras.
    static const FormeU formes[] = {{"objet de 3 x 4", 13, 16, 180, 184}, {"objet de 6 x 4", 12, 18, 180, 184}, {"bande de 3 x 1 au plafond", 13, 16, 70, 71}};
    for (const FormeU& forme : formes)
    for (const bool cavite : {false, true}) {
        std::vector<EtatU> a, b;
        if (!retraitDansUnBrasCouvert(principal, cavite, forme, a) || !retraitDansUnBrasCouvert(reference, cavite, forme, b)) return false;
        for (std::size_t k = 0; k < a.size(); ++k) {
            const bool conforme = a[k].airGauche == 0 && a[k].eau == a[0].eau && a[k].airCavite == b[k].airCavite &&
                                  a[k].haut == b[k].haut && a[k].bas == b[k].bas;
            if (!conforme) {
                static const char* const moments[] = {"au repos", "objet posé", "objet retiré", "4 000 pas après le retrait"};
                std::fprintf(stderr, "U couvert, %s%s, %s : %ld pixels d'air dans le bras gauche (attendu 0), %ld dans la cavité (attendu %ld), "
                                     "bras droit entre y = %d et %d (attendu %d), %ld pixels d'eau (attendu %ld)\n",
                             forme.nom, cavite ? " avec cavité" : "", moments[k], a[k].airGauche, a[k].airCavite, b[k].airCavite, a[k].haut, a[k].bas,
                             b[k].haut, a[k].eau, a[0].eau);
                return false;
            }
        }
    }
    return true;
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
    if (!retraitsDansUnBrasCouvert(principal, margolus) || !translationSousLEau()) return 1;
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
