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
#include "configuration.hpp"
#include "personnages.hpp"
#include "scenes.hpp"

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
} // namespace

int main() {
    sbx::Configuration principal, margolus;
    if (!sbx::lireConfiguration("principal", principal) || !sbx::lireConfiguration("cpp-flux-tuile", margolus)) return 1;
    // Le moteur principal est celui que la coquille et le banc ouvrent en premier.
    if (!(sbx::prereglages().front() == principal)) {
        std::fputs("le moteur principal n'est pas le premier préréglage\n", stderr);
        return 1;
    }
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
