#include "banc.hpp"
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
           a.sauts == b.sauts && a.appui == b.appui && a.mouille == b.mouille &&
           a.pasContreSable == b.pasContreSable && a.attentePlacement == b.attentePlacement &&
           a.altitude == b.altitude && a.vitesseImpact == b.vitesseImpact && a.vueDessus == b.vueDessus;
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
        if (gpu < 0 || (m.capacites & SBX_VUE_DESSUS)) continue;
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

// Suivre aussi les points atteints : deux acteurs qui oscillent entre deux
// pixels ont quitté leur position, mais n'ont pas repris leur trajet.
bool progression(const sbx::Configuration& c, int largeur, int hauteur, int pas) {
    const auto scene = sbx::construireScene(*sbx::trouverScene("personnages"), largeur, hauteur);
    const auto s = scene.contrat();
    const auto& m = *c.moteur;
    Monde monde(c.creer(s), m.detruire);
    if (!monde) return false;
    sbx::Personnages acteurs;
    acteurs.charger(s);
    std::vector<uint8_t> image(scene.materiaux.size());
    m.materiaux(monde.get(), image.data());
    const auto initial = masses(m, monde.get(), image);
    if (acteurs.liste().size() != 3 || !acteurs.placer(m, monde.get())) return false;
    struct Suivi { double x, y; int immobile = 0, passages = 0, dernierPassage = 0; };
    std::vector<Suivi> suivis;
    for (const auto& a : acteurs.liste()) suivis.push_back({a.x, a.y});
    for (int n = 1; n <= pas; ++n) {
        acteurs.avancer(m, monde.get());
        for (std::size_t i = 0; i < suivis.size(); ++i) {
            const auto& a = acteurs.liste()[i];
            auto& suivi = suivis[i];
            suivi.immobile = suivi.x == a.x && suivi.y == a.y ? suivi.immobile + 1 : 0;
            suivi.x = a.x; suivi.y = a.y;
            if (a.passages != suivi.passages) {
                suivi.passages = a.passages;
                suivi.dernierPassage = n;
            }
            // La grenouille peut se poser neuf pas entre deux sauts. Mille
            // pas laissent aussi le temps au marcheur de franchir un lit mobile.
            if (suivi.immobile > 60 || n - suivi.dernierPassage > 1000) {
                std::fprintf(stderr, "%s %d x %d au pas %d : %s immobile %d pas, dernier point au pas %d\n",
                             c.id().c_str(), largeur, hauteur, n, sbx::silhouette(a, n).nom,
                             suivi.immobile, suivi.dernierPassage);
                return false;
            }
        }
        if (n % 100 == 0) {
            m.materiaux(monde.get(), image.data());
            if (masses(m, monde.get(), image) != initial) {
                std::fprintf(stderr, "%s %d x %d : matière perdue au pas %d\n", c.id().c_str(), largeur, hauteur, n);
                return false;
            }
        }
    }
    return true;
}

bool parcoursLongs() {
    bool ok = true;
    for (const auto& c : sbx::prereglages()) {
        if (c.moteur->capacites & SBX_VUE_DESSUS) continue;
        const auto id = c.id();
        const bool parcoursEtendu = id == "cpp-pixels" || id == "cpp-flux-tuile" || id == "claude-margolus";
        ok &= progression(c, 320, 180, 4000);
        ok &= progression(c, 960, 540, parcoursEtendu ? 16000 : 4000);
        if (parcoursEtendu) ok &= progression(c, 1920, 1080, 4000);
    }
    return ok;
}

// Une goutte est enfermée entre deux contours qui se touchent. L'acteur
// mobile peut la repousser de l'autre côté de sa peau. Un objet fixe qui
// partage le même pixel doit encore fermer la poche.
bool pocheAuCroisement(const sbx::Configuration& c) {
    auto scene = sbx::construireScene(*sbx::trouverScene("personnages"), 32, 24);
    std::fill(scene.materiaux.begin(), scene.materiaux.end(), SBX_AIR);
    scene.materiaux[12 * 32 + 10] = SBX_EAU;
    for (int y = 0; y < 24; ++y) scene.materiaux[y * 32 + 14] = SBX_ROCHE;
    const auto s = scene.contrat();
    const auto& m = *c.moteur;
    enum Cas { pocheEntreActeurs, paroiFixeSuperposee, acteurHorsDeLaPoche };
    for (const auto cas : {pocheEntreActeurs, paroiFixeSuperposee, acteurHorsDeLaPoche}) {
        Monde monde(c.creer(s), m.detruire);
        if (!monde) return false;
        std::vector<SbxBande> contours{{11, 10, 11, SBX_BANDE_FIXE}, {13, 10, 11, SBX_BANDE_FIXE},
                                        {12, 9, 10, SBX_BANDE_FIXE}, {12, 11, 13, SBX_BANDE_FIXE}};
        if (cas == paroiFixeSuperposee) contours.push_back({12, 11, 12, SBX_BANDE_FIXE});
        if (cas == acteurHorsDeLaPoche) contours.push_back({11, 12, 13, SBX_BANDE_FIXE});
        auto poser = [&] { return m.occuper(monde.get(), contours.data(), int(contours.size())) != 0; };
        if (!poser()) return false;
        std::vector<uint8_t> avant(scene.materiaux.size()), apres(avant.size());
        m.materiaux(monde.get(), avant.data());
        contours[3] = {12, 10, 12, SBX_BANDE_MOBILE};
        if (poser()) return false;  // un corps seul conserve la poche
        m.materiaux(monde.get(), apres.data());
        if (apres != avant) return false;
        if (cas == acteurHorsDeLaPoche) contours.back().role = SBX_BANDE_AUTRE_ACTEUR;
        else contours[2].role = SBX_BANDE_AUTRE_ACTEUR;
        if (poser() != (cas == pocheEntreActeurs)) return false;
        m.materiaux(monde.get(), apres.data());
        if (cas != pocheEntreActeurs && apres != avant) return false;
        const auto eau = std::find(apres.begin(), apres.end(), SBX_EAU);
        if (std::count(apres.begin(), apres.end(), SBX_EAU) != 1 || (eau - apres.begin()) % 32 >= 14) return false;
        if (cas == pocheEntreActeurs && apres[12 * 32 + 10] != SBX_CORPS) return false;
    }
    return true;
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

// Un sol immobile permet de vérifier où et quand le contrôleur transmet une
// charge. Les tests de chaque moteur valident ensuite sa déformation effective.
struct SolInstrumente {
    const sbx::Scene& scene;
    std::vector<SbxAppuiSable> appuis;
    std::uint64_t soutenus = 0;
    bool acceptePose = true, valide = true, enCoupe = false;
    std::vector<SbxBande> occupation = {};
};

SbxMoteur instrumenterSol(bool enPlan) {
    SbxMoteur m{};
    m.capacites = enPlan ? SBX_VUE_DESSUS : 0;
    m.avancer = [](void*, int) {};
    m.inspecter = [](void* monde, int x, int y, SbxPixel* p) {
        const auto& s = static_cast<SolInstrumente*>(monde)->scene;
        p->materiau = s.materiaux[std::size_t(y) * s.largeur + x];
        return 1;
    };
    if (!enPlan)
        m.occuper = [](void* monde, const SbxBande* bandes, int n) {
            auto& sol = *static_cast<SolInstrumente*>(monde);
            sol.enCoupe = true;
            if (!sol.acceptePose) return 0;
            sol.occupation.clear();
            if (n) sol.occupation.assign(bandes, bandes + n);
            return 1;
        };
    m.appuyer_sable = [](void* monde, const SbxAppuiSable* appuis, int n) {
        auto& sol = *static_cast<SolInstrumente*>(monde);
        const auto& s = sol.scene;
        int acceptes = 0;
        for (int i = 0; i < n; ++i) {
            const auto& a = appuis[i];
            if (a.x0 < 0 || a.x1 > s.largeur || a.x0 >= a.x1 || a.y < 0 || a.y >= s.hauteur ||
                !std::isfinite(a.pression) || a.pression <= 0 || std::abs(a.sens) > 1) {
                sol.valide = false;
                continue;
            }
            sol.appuis.push_back(a);
            for (int x = a.x0; sol.enCoupe && x < a.x1; ++x) {
                if (std::none_of(sol.occupation.begin(), sol.occupation.end(), [&](SbxBande b) {
                        return b.y + 1 == a.y && b.x0 <= x && x < b.x1;
                    })) sol.valide = false;
            }
            const auto ligne = s.materiaux.begin() + std::size_t(a.y) * s.largeur;
            acceptes += std::find(ligne + a.x0, ligne + a.x1, SBX_SABLE) != ligne + a.x1;
        }
        sol.soutenus += acceptes;
        return acceptes;
    };
    return m;
}

bool verifierAppuisEnCoupe(const char* decor, int w, int h) {
    const int solY = h * 13 / 18;
    auto scene = sbx::construireScene(*sbx::trouverScene(decor), w, h);
    auto m = instrumenterSol(false);
    for (auto route : scene.parcours) {
        std::fill(scene.materiaux.begin(), scene.materiaux.end(), SBX_AIR);
        std::fill(scene.materiaux.begin() + w * solY, scene.materiaux.end(), SBX_SABLE);
        if (route.espece != SBX_LIBELLULE)
            for (int j = 0; j < route.nb_points; ++j) route.points[j].y = solY - 1;
        auto s = scene.contrat(SBX_EMPREINTES);
        s.parcours = &route; s.nb_parcours = 1;
        SolInstrumente sol{scene, {}};
        sol.acceptePose = false;
        sbx::Personnages acteurs;
        acteurs.charger(s, &m);
        if (acteurs.placer(m, &sol)) return false;
        acteurs.avancer(m, &sol, 10);
        if (!sol.appuis.empty()) return false;
        sol.acceptePose = true;
        acteurs.charger(s, &m);
        double chargeRepos = 0, picReception = 0;
        int enAir = 0;
        for (int i = 0; i < 180; ++i) {
            sol.appuis.clear();
            acteurs.avancer(m, &sol);
            const auto& a = acteurs.liste().front();
            if (!a.appui || a.vitesseY < 0 || route.espece == SBX_LIBELLULE) {
                if (!sol.appuis.empty()) return false;
                ++enAir;
                continue;
            }
            double charge = 0;
            for (const auto& appui : sol.appuis) {
                if (appui.y != solY) return false;
                int touches = 0;
                sbx::parcourirSilhouette(a, i, w, h, [&](int x, int y, char) {
                    if (y + 1 == appui.y && x >= appui.x0 && x < appui.x1) ++touches;
                });
                if (touches != appui.x1 - appui.x0) return false;
                charge += appui.pression * touches;
            }
            if (a.vitesseImpact > 0) picReception = std::max(picReception, charge);
            else if (charge > 0) {
                if (chargeRepos && std::abs(charge - chargeRepos) > .00001) return false;
                chargeRepos = charge;
            }
        }
        if (route.espece == SBX_HUMAIN && (enAir || !chargeRepos)) return false;
        if (route.espece == SBX_GRENOUILLE && (!enAir || !chargeRepos || picReception < 5 * chargeRepos)) return false;
        if (route.espece == SBX_LIBELLULE && (enAir != 180 || sol.soutenus)) return false;
        if (!sol.valide || acteurs.appuisSable() != sol.soutenus) return false;
        std::fill(scene.materiaux.begin() + w * solY, scene.materiaux.end(), SBX_ROCHE);
        sol.appuis.clear();
        acteurs.avancer(m, &sol, 180);
        if (!sol.appuis.empty()) return false;
    }
    return true;
}

bool verifierAppuisEnPlan() {
    const auto scene = sbx::construireScene(*sbx::trouverScene("confluence"), 320, 180);
    const auto m = instrumenterSol(true);
    SolInstrumente sol{scene, {}}, temoin{scene, {}};
    sbx::Personnages avec, sans;
    avec.charger(scene.contrat(SBX_ABSORPTION | SBX_EMPREINTES), &m);
    sans.charger(scene.contrat(SBX_ABSORPTION), &m);
    if (!avec.parcoursEnPlan() || !sans.parcoursEnPlan() || avec.liste().size() != 3 ||
        sans.liste().size() != 3 || !avec.placer(m, &sol) || !sans.placer(m, &temoin)) return false;
    for (int n = 0; n < 1000; ++n) {
        sol.appuis.clear();
        avec.avancer(m, &sol); sans.avancer(m, &temoin);
        for (std::size_t i = 0; i < avec.liste().size(); ++i)
            if (!memeActeur(avec.liste()[i], sans.liste()[i])) return false;
        for (const auto& appui : sol.appuis) {
            for (int x = appui.x0; x < appui.x1; ++x) {
                bool sousPatte = false;
                for (const auto& a : avec.liste()) {
                    if (!a.appui || a.altitude > 0 || a.parcours.espece == SBX_LIBELLULE) continue;
                    sbx::parcourirSilhouette(a, avec.pas(), scene.largeur, scene.hauteur, [&](int px, int py, char) {
                        if (px == x && py == appui.y) sousPatte = true;
                    });
                }
                if (!sousPatte) return false;
            }
        }
    }
    const auto& a = avec.liste();
    return sol.valide && sol.soutenus > 0 && avec.appuisSable() == sol.soutenus &&
           temoin.appuis.empty() && sans.appuisSable() == 0 && a[0].passages >= 2 && a[1].sauts >= 2 && a[2].passages >= 4;
}

bool verifierAppuis() {
    if (!verifierAppuisEnCoupe("personnages", 320, 180)) {
        std::fputs("Charge, réception ou contour de la semelle en coupe\n", stderr); return false;
    }
    if (!verifierAppuisEnPlan()) { std::fputs("Appuis ou trajectoires comparées en vue de dessus\n", stderr); return false; }
    // Le contrôleur doit charger sous un pixel à la fois dessiné et occupé,
    // y compris si toute la silhouette tient dans un seul pixel. Le banc
    // rejoue ensuite le décor complet en passant par le SDK de Pixels.
    for (const int w : {96, 144, 160, 320}) {
        const int h = w * 9 / 16;
        if (!verifierAppuisEnCoupe("confluence", w, h)) {
            std::fprintf(stderr, "Semelle sans support réel à %d × %d\n", w, h); return false;
        }
        sbx::ProtocoleBanc p;
        p.largeur = w; p.hauteur = h; p.echauffement = 100; p.mesures = 300;
        p.scenes = {"confluence"}; p.moteurs = {"cpp-pixels"};
        p.interactions = {0, SBX_ABSORPTION, SBX_EMPREINTES, SBX_ABSORPTION | SBX_EMPREINTES};
        sbx::Banc banc(p);
        while (!banc.travailler(.1)) {}
        if (!banc.reussi() || banc.resultats().size() != p.interactions.size()) return false;
        for (const auto& r : banc.resultats())
            if (!r.ok || (r.appuisMesures != 0) != ((r.interactions & SBX_EMPREINTES) != 0)) {
                std::fprintf(stderr, "Appuis Confluence à %d × %d, interactions %u : %llu\n",
                             w, h, r.interactions, static_cast<unsigned long long>(r.appuisMesures));
                return false;
            }
    }
    return true;
}
} // namespace

int main(int argc, char** argv) {
    sbx_fixer_fils(1);
    const auto scene = sbx::construireScene(*sbx::trouverScene("personnages"), 144, 81);
    if (argc == 2 && !std::strcmp(argv[1], "--exiger-gpu")) return basculesGpu(scene) ? 0 : 1;
    if (argc == 2 && !std::strcmp(argv[1], "--progression")) return parcoursLongs() ? 0 : 1;
    if (argc == 2 && !std::strcmp(argv[1], "--appuis")) return verifierAppuis() ? 0 : 1;
    if (argc != 1) return 2;
    // Les essais de sillage et d'occupation de cette matrice concernent la coupe.
    auto configs = sbx::matrice();
    configs.erase(std::remove_if(configs.begin(), configs.end(),
                                 [](const sbx::Configuration& c) { return (c.moteur->capacites & SBX_VUE_DESSUS) != 0; }),
                  configs.end());
    int indisponibles = 0;
    bool ok = !configs.empty() && verifierAppuis();
    for (const auto& c : configs) ok &= valider(c, scene, indisponibles);
    sbx::Configuration pixels;
    if (!sbx::lireConfiguration("cpp-pixels", pixels)) return 1;
    if (!obstacle(pixels)) {
        std::fputs("Collision avec la paroi d'un pixel en lecture groupée\n", stderr);
        ok = false;
    }
    if (!pocheAuCroisement(pixels)) {
        std::fputs("Poche comprimée ou paroi fixe au croisement des corps\n", stderr);
        ok = false;
    }
    std::printf("%zu configurations vérifiées, %d GPU indisponibles\n", configs.size() - indisponibles, indisponibles);
    return ok ? 0 : 1;
}
