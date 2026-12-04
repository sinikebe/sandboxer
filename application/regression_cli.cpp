// Vérifications de régression sans fenêtre (utilisables en CI).
//
// Scénario « eau-sable » (issue #14) : scène « chute », graine 1, un dépôt de
// sable par pas au-dessus du bassin (au point de la coquille, rayon du
// pinceau : largeur / 384), puis un pas de simulation. Ensuite, des pas de
// repos sans pinceau. Le sable doit traverser l'eau et la déplacer sans
// l'entraîner le long du jet.
//
//   sandboxer-regression [--largeur 960] [--hauteur 540] [--pas 750] [--repos 500]
//                        [--vitesse 1] [--x 736] [--moteurs config,config] [--fils N] [--images prefixe]
//
// Sans --moteurs : tous les préréglages (les anciens identifiants de moteurs).
//
// --vitesse reproduit la vitesse de lecture de la coquille : un dépôt par image
// et « vitesse » pas par image (0.5 : deux dépôts par pas, 4 : un dépôt tous
// les 4 pas). --x place le jet (en pixels d'une largeur de 960).
//
// Colonnes (y croît vers le bas, « surface » = plus haute ligne contenant de l'eau) :
//   depart   surface au début ;
//   sans     surface après le même nombre de pas, sans pinceau ;
//   jet      surface à la fin du versement ;
//   repos    surface après les pas de repos ;
//   haute    cellules d'eau dans le tiers supérieur du monde à la fin du
//            versement (la surface de départ est à 64 % de la hauteur). Une
//            bosse autour du jet reste en dessous, même dans les moteurs qui ne
//            mettent pas l'eau à niveau ; une colonne d'eau le long du jet y
//            monte ;
//   relief   écart entre la plus haute et la plus basse surface du bassin
//            (colonnes qui avaient de l'eau au début) à la fin du versement :
//            l'eau réelle reste plane, une bosse ou un cône autour du jet le
//            fait monter ;
//   eau      variation du nombre de cellules d'eau visibles ;
//   sable    sable ajouté par le pinceau (cellules) ;
//   ms/pas   temps moyen d'un pas pendant le versement (pinceau compris) ;
//   masse    statistique du moteur au début et à la fin, s'il en donne une.
// Échec si « haute » n'est pas nul, si « relief » dépasse hauteur / 12, ou si le nombre de cellules d'eau change.
//
// Scénario « étalement » (issue #40) : dans un monde de 480 × 270, une tour de
// sable de 16 pixels de large posée au fond d'un bassin d'eau. Elle doit
// s'écrouler en un tas : on relève le nombre de pas avant que le profil du
// sable n’ait plus de marche de plus de deux mailles entre colonnes voisines.
// Mesure tous les 25 pas, délai de 1 000 pas, avec conservation du sable et de l’eau.
//
// Scénario « niveau » (issue #40) : sur le barrage 480 × 270, toutes les colonnes
// doivent contenir de l’eau et leurs niveaux doivent être à deux mailles près
// en 1 500 pas. Le temps de nivellement du LBM reste indicatif (issue #48).
// Une maille correspond à un pixel pour les moteurs cellulaires. Pour les
// moteurs à grille plus grossière, une maille est occupée lorsque le matériau
// couvre au moins la moitié de sa surface. Les deux essais affichent également
// l’écart brut en pixels et vérifient la quantité de chaque matériau.
#include "configuration.hpp"
#include "scenes.hpp"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <sstream>
#include <string>
#include <vector>

namespace {

std::vector<std::string> decouper(const char* t) {
    std::vector<std::string> r;
    std::stringstream s(t);
    std::string x;
    while (std::getline(s, x, ',')) if (!x.empty()) r.push_back(x);
    return r;
}

struct Etat {
    int surface = -1;  // plus haute ligne avec de l'eau, -1 sans eau
    long eau = 0, sable = 0;
};

Etat mesurer(const std::vector<std::uint8_t>& g, int w, int h) {
    Etat e;
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x) {
            const std::uint8_t m = g[std::size_t(y) * w + x];
            if (m == SBX_EAU) { ++e.eau; if (e.surface < 0) e.surface = y; }
            else if (m == SBX_SABLE) ++e.sable;
        }
    return e;
}

long eauAuDessus(const std::vector<std::uint8_t>& g, int w, int limite) {
    long n = 0;
    for (int y = 0; y < limite; ++y)
        for (int x = 0; x < w; ++x) n += g[std::size_t(y) * w + x] == SBX_EAU;
    return n;
}

std::string statistique(const SbxMoteur& m, void* monde) {
    if (!m.statistique) return "-";
    char t[96] = {0};
    m.statistique(monde, t, sizeof t);
    return t[0] ? t : "-";
}

void ecrireImage(const std::string& chemin, const std::vector<std::uint8_t>& g, int w, int h) {
    static const unsigned char couleurs[4][3] = {{20, 20, 30}, {40, 110, 230}, {220, 190, 110}, {110, 110, 110}};
    std::FILE* f = std::fopen(chemin.c_str(), "wb");
    if (!f) return;
    std::fprintf(f, "P6 %d %d 255\n", w, h);
    for (std::uint8_t m : g) std::fwrite(couleurs[m & 3], 1, 3, f);
    std::fclose(f);
}

// Plus haute ligne d'eau de chaque colonne, -1 sans eau.
std::vector<int> surfaces(const std::vector<std::uint8_t>& g, int w, int h) {
    std::vector<int> r(w, -1);
    for (int x = 0; x < w; ++x)
        for (int y = 0; y < h; ++y)
            if (g[std::size_t(y) * w + x] == SBX_EAU) { r[x] = y; break; }
    return r;
}

// Pour des grains dessinés à l'échelle, une ligne de visée peut rencontrer
// du sable puis de l'eau interstitielle. La surface libre est en contact avec
// l'air extérieur et couvre une colonne d'eau, hors films d'un seul pixel.
// Le contrôle indépendant de l'eau dans le jet compte toujours chaque pixel.
std::vector<int> surfacesLibres(const std::vector<std::uint8_t>& g,int w,int h) {
    std::vector<int> libre(w,-1);
    const int profondeur=std::max(2,h/64);
    for(int x=0;x<w;++x) {
        int y=0;
        while(y<h && g[std::size_t(y)*w+x]==SBX_AIR) ++y;
        int fin=y;
        while(fin<h && fin<y+profondeur && g[std::size_t(fin)*w+x]==SBX_EAU) ++fin;
        if(fin-y==profondeur) libre[x]=y;
    }
    return libre;
}

// Sommet du matériau par colonne, ou grille.hauteur si la colonne est vide.
// Les bornes affectent le centre de chaque pixel à une et une seule maille.
std::vector<int> profil(const std::vector<std::uint8_t>& image, int w, int h, SbxGrille grille, int materiau) {
    std::vector<int> sommets(grille.largeur, grille.hauteur);
    if (grille.largeur == w && grille.hauteur == h) {
        for (int x = 0; x < w; ++x)
            for (int y = 0; y < h; ++y)
                if (image[std::size_t(y) * w + x] == materiau) { sommets[x] = y; break; }
        return sommets;
    }
    auto borne = [](int i, int pixels, int mailles) {
        return int((2LL * i * pixels + mailles - 1) / (2LL * mailles));
    };
    for (int x = 0; x < grille.largeur; ++x) {
        const int x0 = borne(x, w, grille.largeur), x1 = borne(x + 1, w, grille.largeur);
        for (int y = 0; y < grille.hauteur; ++y) {
            const int y0 = borne(y, h, grille.hauteur), y1 = borne(y + 1, h, grille.hauteur);
            int compte = 0;
            for (int j = y0; j < y1; ++j) {
                const auto debut = image.begin() + std::size_t(j) * w + x0;
                compte += int(std::count(debut, debut + (x1 - x0), materiau));
            }
            if (compte && 2 * compte >= (x1 - x0) * (y1 - y0)) { sommets[x] = y; break; }
        }
    }
    return sommets;
}

int marcheMax(const std::vector<int>& sommets, int hauteur) {
    if (*std::min_element(sommets.begin(), sommets.end()) == hauteur) return hauteur;
    int marche = 0;
    for (std::size_t x = 1; x < sommets.size(); ++x)
        marche = std::max(marche, std::abs(sommets[x] - sommets[x - 1]));
    return marche;
}

int ecartNiveau(const std::vector<int>& sommets, int hauteur) {
    const auto bornes = std::minmax_element(sommets.begin(), sommets.end());
    return *bornes.second == hauteur ? hauteur : *bornes.second - *bornes.first;
}

// Pour les solides rasterisés et les liquides fractionnaires, la masse portée
// par les éléments physiques est exacte même quand un contour tourne ou bouge.
struct Quantites {
    std::int64_t eau, sable;
    bool conservees(const Quantites& depart) const {
        return eau > 0 && sable > 0 && eau == depart.eau && sable == depart.sable;
    }
};
Quantites quantites(const SbxMoteur& m, void* monde, const Etat& image) {
    return {m.masse_eau ? m.masse_eau(monde) : image.eau, m.masse_sable ? m.masse_sable(monde) : image.sable};
}

// Scénario « étalement ». Rend le nombre d'échecs.
int etalement(const std::vector<sbx::Configuration>& configs) {
    const int w = 480, h = 270, limite = 1000, maximum = 4000;
    sbx::Scene scene;
    scene.largeur = w; scene.hauteur = h; scene.graine = 1;
    scene.materiaux.assign(std::size_t(w) * h, SBX_AIR);
    scene.temperature.assign(scene.materiaux.size(), 0);
    scene.humidite.assign(scene.materiaux.size(), 0);
    for (int y = h / 5; y < h; ++y)
        for (int x = 0; x < w; ++x)
            scene.materiaux[std::size_t(y) * w + x] = y >= h / 4 && x >= w / 2 - 8 && x < w / 2 + 8 ? SBX_SABLE : SBX_EAU;
    const SbxScene contrat = scene.contrat();
    std::printf("\nScénario étalement : tour de sable de 16 x %d dans un bassin d'eau, %dx%d ; limite %d pas\n", h - h / 4, w, h, limite);
    std::printf("%-18s %6s %11s %10s %10s %s\n", "moteur", "pas", "marche (m.)", "marche px", "hauteur px", "verdict");
    int echecs = 0;
    std::vector<std::uint8_t> g(std::size_t(w) * h);
    for (const auto& config : configs) {
        const SbxMoteur& m = *config.moteur;
        const std::string nom = config.id();
        if (m.capacites & SBX_VUE_DESSUS) { std::printf("%-18s sans objet (vue de dessus)\n", nom.c_str()); continue; }
        void* monde = config.creer(contrat);
        if (!monde) { std::printf("%-18s création impossible\n", nom.c_str()); ++echecs; continue; }
        m.materiaux(monde, g.data());
        const Quantites depart = quantites(m, monde, mesurer(g, w, h));
        const SbxGrille grille = m.grille_physique ? m.grille_physique(monde) : SbxGrille{w, h};
        int pas = 0, marche = grille.hauteur;
        while (pas < maximum && marche > 2) {
            m.avancer(monde, 25);
            pas += 25;
            m.materiaux(monde, g.data());
            marche = marcheMax(profil(g, w, h, grille, SBX_SABLE), grille.hauteur);
        }
        const auto brut = profil(g, w, h, {w, h}, SBX_SABLE);
        const int sommet = *std::min_element(brut.begin(), brut.end());
        const Quantites fin = quantites(m, monde, mesurer(g, w, h));
        const bool compte = fin.conservees(depart);
        m.detruire(monde);
        const bool lent = marche > 2 || pas > limite;
        echecs += !compte || lent;
        std::printf("%-18s %5d%s %11d %10d %10d %s\n", nom.c_str(), pas, marche > 2 ? "+" : " ",
                    marche, marcheMax(brut, h), h - sommet,
                    !compte ? "ECHEC compte" : lent ? "ECHEC profil de la tour" : "ok");
    }
    return echecs;
}

// Scénario « niveau ». Rend le nombre d'échecs.
int niveau(const std::vector<sbx::Configuration>& configs) {
    const int w = 480, h = 270, limite = 1500, maximum = 4000;
    const sbx::Scene scene = sbx::construireScene(*sbx::trouverScene("barrage"), w, h, 1);
    const SbxScene contrat = scene.contrat();
    std::printf("\nScénario niveau : barrage %dx%d, sans pinceau ; limite %d pas\n", w, h, limite);
    std::printf("%-18s %6s %10s %10s %11s %9s %s\n", "moteur", "pas", "ecart (m.)", "ecart px", "col. en eau", "delta px", "verdict");
    int echecs = 0;
    std::vector<std::uint8_t> g(std::size_t(w) * h);
    for (const auto& config : configs) {
        const SbxMoteur& m = *config.moteur;
        const std::string nom = config.id();
        void* monde = config.creer(contrat);
        if (!monde) { std::printf("%-18s création impossible\n", nom.c_str()); ++echecs; continue; }
        m.materiaux(monde, g.data());
        const Etat imageDepart = mesurer(g, w, h);
        const Quantites depart = quantites(m, monde, imageDepart);
        const SbxGrille grille = m.grille_physique ? m.grille_physique(monde) : SbxGrille{w, h};
        int pas = 0, ecart = grille.hauteur;
        // Vue de dessus : l'eau doit couvrir toutes les colonnes de l'image et sa
        // surface (relief_eau, en niveaux) être plane à deux niveaux près.
        const bool dessus = (m.capacites & SBX_VUE_DESSUS) && m.relief_eau;
        while (pas < maximum && ecart > 2) {
            m.avancer(monde, 25);
            pas += 25;
            m.materiaux(monde, g.data());
            ecart = ecartNiveau(profil(g, w, h, grille, SBX_EAU), grille.hauteur);
            if (dessus && ecart != grille.hauteur) { const int r = m.relief_eau(monde); ecart = r < 0 ? grille.hauteur : r; }
        }
        auto surfacesBrutes = profil(g, w, h, {w, h}, SBX_EAU);
        surfacesBrutes.erase(std::remove(surfacesBrutes.begin(), surfacesBrutes.end(), h), surfacesBrutes.end());
        const int brut = surfacesBrutes.empty() ? -1 : ecartNiveau(surfacesBrutes, h);
        const Etat imageFin = mesurer(g, w, h);
        const bool compte = quantites(m, monde, imageFin).conservees(depart);
        m.detruire(monde);
        const bool lent = ecart > 2 || pas > limite;
        const bool tolere = lent && !std::strcmp(m.id, "lbm");
        echecs += !compte || (lent && !tolere);
        std::printf("%-18s %5d%s %10d %10d %7zu/%d %+9ld %s\n", nom.c_str(), pas, ecart > 2 ? "+" : " ",
                    ecart == grille.hauteur ? -1 : ecart, brut, surfacesBrutes.size(), w, imageFin.eau - imageDepart.eau,
                    !compte ? "ECHEC compte" : tolere ? "lent (non bloquant)" : lent ? "ECHEC eau pas à niveau" : "ok");
    }
    return echecs;
}

} // namespace

int main(int argc, char** argv) {
    int w = 960, h = 540, pas = 750, repos = 500, jetX = 736;
    double vitesse = 1;
    std::string images;  // préfixe des images PPM, vide : aucune
    std::vector<std::string> ids;
    for (int i = 1; i < argc; ++i) {
        const char* a = argv[i];
        const char* v = i + 1 < argc ? argv[i + 1] : nullptr;
        auto entier = [&](int& c) { if (!v) { std::fprintf(stderr, "%s attend une valeur\n", a); std::exit(2); } c = std::atoi(v); ++i; };
        if (!std::strcmp(a, "--largeur")) entier(w);
        else if (!std::strcmp(a, "--hauteur")) entier(h);
        else if (!std::strcmp(a, "--pas")) entier(pas);
        else if (!std::strcmp(a, "--repos")) entier(repos);
        else if (!std::strcmp(a, "--x")) entier(jetX);
        else if (!std::strcmp(a, "--vitesse") && v) { vitesse = std::atof(v); ++i; if (vitesse <= 0) vitesse = 1; }
        else if (!std::strcmp(a, "--fils")) { int n = 0; entier(n); sbx_fixer_fils(n); }
        else if (!std::strcmp(a, "--moteurs") && v) { ids = decouper(v); ++i; }
        else if (!std::strcmp(a, "--images") && v) { images = v; ++i; }
        else { std::fprintf(stderr, "Option inconnue : %s\n", a); return 2; }
    }
    const sbx::Scene scene = sbx::construireScene(*sbx::trouverScene("chute"), w, h, 1);
    const SbxScene contrat = scene.contrat();
    const int px = w * jetX / 960, py = h * 9 / 540, rayon = w / 384 > 1 ? w / 384 : 1;

    std::printf("Scénario eau-sable : chute %dx%d, %d pas à la vitesse x%g (un dépôt de sable par image) en (%d, %d), "
                "rayon %d, puis %d pas de repos\n", w, h, pas, vitesse, px, py, rayon, repos);
    std::printf("%-18s %6s %6s %6s %6s %6s %6s %6s %6s %7s  %-34s %s\n", "moteur", "depart", "sans", "jet", "repos", "haute",
                "relief", "eau", "sable", "ms/pas", "masse (debut -> fin)", "verdict");
    int echecs = 0;
    std::vector<std::uint8_t> g(std::size_t(w) * h);
    std::vector<sbx::Configuration> configs;
    if (ids.empty()) configs = sbx::prereglages();
    for (const auto& id : ids) {
        sbx::Configuration c;
        std::string erreur;
        if (!sbx::lireConfiguration(id, c, &erreur)) { std::fprintf(stderr, "%s\n", erreur.c_str()); return 2; }
        configs.push_back(c);
    }
    for (const auto& config : configs) {
        const SbxMoteur& m = *config.moteur;
        const std::string nom = config.id();
        void* ref = config.creer(contrat);
        if (!ref) { std::printf("%-18s création impossible\n", nom.c_str()); ++echecs; continue; }
        m.avancer(ref, pas);
        m.materiaux(ref, g.data());
        const Etat sans = mesurer(g, w, h);
        m.detruire(ref);

        void* monde = config.creer(contrat);
        m.materiaux(monde, g.data());
        const Etat depart = mesurer(g, w, h);
        const std::vector<int> bassin = surfaces(g, w, h);
        const bool poreux = m.capacites & SBX_MILIEU_POREUX;
        const auto bassinLibre = poreux ? surfacesLibres(g,w,h) : std::vector<int>{};
        const std::string masseDebut = statistique(m, monde);
        // Masse exacte du moteur, s'il en donne une (issue #18).
        const std::int64_t masse0 = m.masse_eau ? m.masse_eau(monde) : 0;
        const auto t0 = std::chrono::steady_clock::now();
        double reste = 0;
        for (int s = 0; s < pas;) {
            m.deposer(monde, px, py, rayon, SBX_SABLE);
            reste += vitesse;
            for (; reste >= 1 && s < pas; reste -= 1, ++s) m.avancer(monde, 1);
        }
        const double msPas = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count() / pas;
        m.materiaux(monde, g.data());
        const Etat jet = mesurer(g, w, h);
        const std::int64_t masse1 = m.masse_eau ? m.masse_eau(monde) : 0;
        const long haute = eauAuDessus(g, w, h / 3);
        int haut = h, bas = -1;
        {
            const std::vector<int> fin = surfaces(g, w, h);
            for (int x = 0; x < w; ++x)
                if (bassin[x] >= 0 && fin[x] >= 0) { haut = std::min(haut, fin[x]); bas = std::max(bas, fin[x]); }
        }
        const int reliefBrut = bas >= haut ? bas - haut : 0;
        int reliefLibre = 0, colonnes = 0;
        if (poreux) {
            const auto libre = surfacesLibres(g,w,h);
            haut=h; bas=-1;
            for(int x=0;x<w;++x) if(bassinLibre[x]>=0 && libre[x]>=0) {
                ++colonnes;
                haut=std::min(haut,libre[x]); bas=std::max(bas,libre[x]);
            }
            reliefLibre=bas>=haut ? bas-haut : -1;
        }
        if (!images.empty()) ecrireImage(images + nom + "-jet.ppm", g, w, h);
        m.avancer(monde, repos);
        m.materiaux(monde, g.data());
        const Etat fin = mesurer(g, w, h);
        if (!images.empty()) ecrireImage(images + nom + "-repos.ppm", g, w, h);
        const std::string masse = masseDebut + " -> " + statistique(m, monde);
        const std::int64_t masse2 = m.masse_eau ? m.masse_eau(monde) : 0;
        m.detruire(monde);

        // Avec une masse exacte, c'est elle qui ne doit pas changer ; sinon le
        // nombre de cellules d'eau visibles.
        const bool masseOk = m.masse_eau ? masse1 == masse0 && masse2 == masse0
                                         : jet.eau == depart.eau && fin.eau == depart.eau;
        // Vue de dessus : l'image est une carte, « haute » et « relief » n'y ont
        // pas de sens ; seule la conservation de l'eau est vérifiée.
        const bool dessus = m.capacites & SBX_VUE_DESSUS;
        const bool plat = dessus || reliefBrut <= h / 12;
        const bool ok = (dessus || haute == 0) && plat && masseOk;
        echecs += !ok;
        std::printf("%-18s %6d %6d %6d %6d %6ld %6d %+6ld %6ld %7.3f  %-34s %s\n", nom.c_str(), depart.surface, sans.surface,
                    jet.surface, fin.surface, haute, reliefBrut, fin.eau - depart.eau, fin.sable - depart.sable, msPas, masse.c_str(),
                    ok ? (dessus ? "ok (vue de dessus : masse seule)" : "ok") : !masseOk ? "ECHEC masse" : haute ? "ECHEC eau dans le jet" : "ECHEC bosse");
        if (poreux) std::printf("    surface libre : %d colonnes en eau, relief %d ; relief avec eau interstitielle : %d\n", colonnes, reliefLibre, reliefBrut);
        if (m.masse_eau && !masseOk)
            std::printf("    masse exacte de %s : %lld au début, %lld à la fin du versement (%+lld), %lld à la fin du repos (%+lld)\n",
                        nom.c_str(), static_cast<long long>(masse0), static_cast<long long>(masse1),
                        static_cast<long long>(masse1 - masse0), static_cast<long long>(masse2),
                        static_cast<long long>(masse2 - masse0));
    }
    echecs += etalement(configs);
    echecs += niveau(configs);
    return echecs ? 1 : 0;
}
