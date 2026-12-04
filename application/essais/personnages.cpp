#include "configuration.hpp"
#include "formes_personnages.hpp"
#include "personnages.hpp"
#include "scenes.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <memory>

namespace {
using Monde = std::unique_ptr<void, void (*)(void*)>;
std::array<int64_t, 2> masses(const SbxMoteur& m, void* w, const std::vector<uint8_t>& image) {
    return {m.masse_eau ? m.masse_eau(w) : std::count(image.begin(), image.end(), SBX_EAU),
            m.masse_sable ? m.masse_sable(w) : std::count(image.begin(), image.end(), SBX_SABLE)};
}

bool memeActeur(const sbx::Personnage& a, const sbx::Personnage& b) {
    return a.x == b.x && a.y == b.y && a.vitesseY == b.vitesseY && a.cible == b.cible &&
           a.sens == b.sens && a.attente == b.attente && a.passages == b.passages &&
           a.sauts == b.sauts && a.appui == b.appui && a.mouille == b.mouille;
}

int reglageGpu(const SbxMoteur& m) {
    for (int i = 0; i < m.nb_reglages; ++i)
        if (!std::strcmp(m.reglages[i].id, "gpu")) return i;
    return -1;
}

bool valider(const sbx::Configuration& c, const sbx::Scene& scene, int& indisponibles) {
    const auto& m = *c.moteur;
    const auto s = scene.contrat();
    const auto echec = [&](const char* description) {
        std::fprintf(stderr, "%s : %s\n", c.id().c_str(), description);
        return false;
    };
    if (!m.remuer_eau) return echec("sillage absent");
    Monde monde(c.creer(s), m.detruire), temoin(c.creer(s), m.detruire);
    if (!monde || !temoin) return echec("création impossible");
    const int gpu = reglageGpu(m);
    if (gpu >= 0 && c.valeurs[gpu] && m.reglage(monde.get(), gpu, -1) != c.valeurs[gpu]) {
        ++indisponibles;
        return true;
    }
    sbx::Personnages acteurs;
    acteurs.charger(s);
    if (acteurs.liste().size() != 3) return echec("trois parcours attendus");
    std::vector<uint8_t> image(scene.materiaux.size()), sansSillage(image.size());
    m.materiaux(monde.get(), image.data());
    const auto initial = masses(m, monde.get(), image);
    if (!acteurs.placer(m, monde.get())) return echec("placement initial refusé");
    const auto contoursOccupes = [&]() {
        bool ok = true;
        for (const auto& acteur : acteurs.liste())
            sbx::parcourirSilhouette(acteur, acteurs.pas(), s.largeur, s.hauteur, [&](int x, int y, char) {
                const int i = y * s.largeur + x;
                if (image[i] != SBX_CORPS && scene.materiaux[i] != SBX_ROCHE) ok = false;
            });
        return ok;
    };
    m.materiaux(monde.get(), image.data());
    if (!contoursOccupes()) return echec("silhouette non occupée au chargement");
    std::array<int, 3> touches{}, secs{}, passages{};
    bool sable = false, envol = false, atterrissage = false, sillage = false;
    for (int n = 1; n <= 1000; ++n) {
        acteurs.avancer(m, monde.get());
        for (int i = 0; i < 3; ++i) {
            const auto& a = acteurs.liste()[i];
            if (a.mouille) ++touches[i];
            else ++secs[i];
            if (a.passages != passages[i]) {
                if (a.passages != ++passages[i] || a.cible != (1 + passages[i]) % a.parcours.nb_points)
                    return echec("ordre des points du parcours");
                const int atteint = passages[i] % a.parcours.nb_points;
                const auto point = a.parcours.points[atteint];
                if (std::abs(a.x - point.x) > 1.1 ||
                    (i == SBX_LIBELLULE && atteint != a.parcours.point_surface && std::abs(a.y - point.y) > 1.1))
                    return echec("point validé hors de sa position");
            }
            if (i == SBX_HUMAIN && a.appui && !a.mouille) sable = true;
            if (i == SBX_GRENOUILLE && a.sauts) {
                envol |= !a.appui && a.vitesseY < 0;
                atterrissage |= envol && a.appui;
            }
        }
        // Un même monde évolue aussi sans commandes : au moins un contact
        // doit avoir une conséquence matérielle discernable sur la berge.
        if (!sillage) {
            m.avancer(temoin.get(), 1);
            if (n % 5 == 0) {
                m.materiaux(monde.get(), image.data());
                m.materiaux(temoin.get(), sansSillage.data());
                for (std::size_t p = 0; p < image.size() && !sillage; ++p)
                    sillage = image[p] != SBX_CORPS && image[p] != sansSillage[p];
            }
        }
        if (n % 25 == 0) {
            m.materiaux(monde.get(), image.data());
            if (!contoursOccupes()) return echec("silhouette traversée pendant le parcours");
            if (masses(m, monde.get(), image) != initial) return echec("masse de sable ou d'eau modifiée");
        }
    }
    if (!sillage) return echec("berge identique au témoin sans personnages");
    if (passages[0] < 2 || passages[1] < 2 || passages[2] < 4) return echec("boucle inachevée");
    if (!sable || !envol || !atterrissage) return echec("appui, saut ou atterrissage absent");
    for (int i = 0; i < 3; ++i)
        if (!touches[i] || !secs[i]) return echec("un personnage ne rencontre pas les deux milieux");

    // Recharger les mêmes commandes après un parcours, puis comparer pas
    // groupés, pas unique et pause avec un groupe fraîchement créé.
    monde.reset(c.creer(s)); temoin.reset(c.creer(s));
    if (!monde || !temoin) return echec("rechargement impossible");
    acteurs.charger(s);
    sbx::Personnages frais;
    frais.charger(s);
    acteurs.avancer(m, monde.get(), 0);
    if (acteurs.pas() != 0) return echec("le temps de pause avance");
    acteurs.avancer(m, monde.get(), 180);
    for (int n = 0; n < 180; ++n) frais.avancer(m, temoin.get());
    for (int i = 0; i < 3; ++i)
        if (!memeActeur(acteurs.liste()[i], frais.liste()[i])) return echec("parcours différent après rechargement");
    m.materiaux(monde.get(), image.data()); m.materiaux(temoin.get(), sansSillage.data());
    return image == sansSillage || echec("matière différente après rechargement");
}

// Le moteur GPU peut arriver dans une autre branche. Un essai explicite doit
// échouer si le backend demandé a tourné en repli CPU, même si les images coïncident.
bool basculesGpu(const sbx::Scene& scene) {
    int verifies = 0;
    for (int i = 0; i < sbx_nb_moteurs; ++i) {
        const auto& m = *sbx_moteurs[i];
        const int gpu = reglageGpu(m);
        if (gpu < 0) continue;
        auto c = sbx::configurationDuPrereglage(m, 0);
        c.valeurs[gpu] = 0;
        const auto s = scene.contrat();
        Monde cpu(c.creer(s), m.detruire), mixte(c.creer(s), m.detruire);
        if (!cpu || !mixte || !m.reglage || m.reglage(cpu.get(), gpu, -1) != 0) return false;
        sbx::Personnages a, b;
        a.charger(s); b.charger(s);
        std::vector<uint8_t> imageA(scene.materiaux.size()), imageB(imageA.size());
        for (int n = 0; n < 350; ++n) {
            if (n == 80 || n == 165 || n == 230) {
                const int demande = n != 165;
                if (m.reglage(mixte.get(), gpu, demande) != demande) {
                    std::fprintf(stderr, "%s : bascule GPU=%d refusée au pas %d\n", m.id, demande, n);
                    return false;
                }
            }
            a.avancer(m, cpu.get()); b.avancer(m, mixte.get());
            for (std::size_t k = 0; k < a.liste().size(); ++k)
                if (!memeActeur(a.liste()[k], b.liste()[k])) {
                    std::fprintf(stderr, "%s : trajectoire CPU/GPU différente au pas %d\n", m.id, n + 1);
                    return false;
                }
            if ((n + 1) % 25) continue;
            m.materiaux(cpu.get(), imageA.data()); m.materiaux(mixte.get(), imageB.data());
            if (imageA != imageB || sbx::empreinteEtat(m, cpu.get(), s.largeur, s.hauteur) !=
                                    sbx::empreinteEtat(m, mixte.get(), s.largeur, s.hauteur)) {
                std::fprintf(stderr, "%s : matériaux ou état CPU/GPU différents au pas %d\n", m.id, n + 1);
                return false;
            }
        }
        ++verifies;
    }
    std::printf("%d moteurs vérifiés avec la bascule CPU/GPU active\n", verifies);
    return verifies > 0;
}

// Une paroi verticale d'un pixel, plus haute que la marche de l'humain.
// Le repli par lecture groupée doit également la détecter, sans inspecter().
bool obstacle(sbx::Configuration c) {
    auto scene = sbx::construireScene(*sbx::trouverScene("personnages"), 320, 180);
    for (int y = 0; y < scene.hauteur; ++y) scene.materiaux[y * scene.largeur + 67] = SBX_ROCHE;
    const auto s = scene.contrat();
    SbxMoteur m = *c.moteur;
    m.inspecter = nullptr;
    Monde w(c.creer(s), m.detruire);
    if (!w) return false;
    sbx::Personnages acteurs;
    acteurs.charger(s);
    acteurs.avancer(m, w.get(), 180);
    const auto& humain = acteurs.liste()[0];
    return humain.x > 60 && humain.x + humain.parcours.largeur / 3 < 67.5 && humain.passages == 0;
}
} // namespace

int main(int argc, char** argv) {
    sbx_fixer_fils(1);
    const auto scene = sbx::construireScene(*sbx::trouverScene("personnages"), 144, 81);
    if (argc == 2 && !std::strcmp(argv[1], "--exiger-gpu")) return basculesGpu(scene) ? 0 : 1;
    if (argc != 1) return 2;
    const auto configs = sbx::matrice();
    int indisponibles = 0;
    bool ok = !configs.empty();
    for (const auto& c : configs) ok &= valider(c, scene, indisponibles);
    sbx::Configuration pixels;
    if (!sbx::lireConfiguration("cpp-pixels", pixels) || !obstacle(pixels)) {
        std::fputs("Collision avec la paroi d'un pixel en lecture groupée\n", stderr);
        ok = false;
    }
    std::printf("%zu configurations vérifiées, %d GPU indisponibles\n", configs.size() - indisponibles, indisponibles);
    return ok ? 0 : 1;
}
