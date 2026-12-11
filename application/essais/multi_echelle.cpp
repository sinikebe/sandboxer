// Essais du moteur multi-échelle (issue #79), par son contrat public et ses
// fonctions propres (sandboxer/multiscale.h).
//
//   essai-multi-echelle           tous les essais
//   essai-multi-echelle --banc    mesures sur de grandes cartes (rapport pour #42)
#include <sandboxer/multiscale.h>

#include "../../engines/multiscale/rule.hpp"

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <vector>

namespace {

using sbx::multiscale::AIR;
using sbx::multiscale::ROCK;
using sbx::multiscale::SAND;
using sbx::multiscale::WATER;

const sbx_engine* E = nullptr;
int echecs = 0;

#define VERIFIER(condition, ...)                                   \
    do {                                                           \
        if (!(condition)) {                                        \
            ++echecs;                                              \
            std::printf("  ECHEC ligne %d : ", __LINE__);          \
            std::printf(__VA_ARGS__);                              \
            std::printf("\n");                                     \
        }                                                          \
    } while (0)

std::uint32_t hacher(std::uint32_t x) { return sbx::multiscale::hash32(x); }

// ---- scène ordinaire : cuvette de roche, sable, eau, nuage qui tombe ----
std::vector<std::uint8_t> sceneNuage(int w, int h, std::uint32_t graine) {
    std::vector<std::uint8_t> m(std::size_t(w) * h, AIR);
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x) {
            std::uint8_t& p = m[std::size_t(y) * w + x];
            if (y >= h - 3 || x < 2 || x >= w - 2) p = ROCK;
            else if (y >= h - 25 - (x * 20) / w) p = SAND;
            else if (y >= h - 45 && x < w / 3) p = WATER;
            else if (y > h / 8 && y < h / 2 && x > w / 6 && x < w * 5 / 6) {
                const std::uint32_t r = hacher(std::uint32_t(y * w + x) ^ graine) % 10u;
                p = r < 3 ? SAND : r < 5 ? WATER : AIR;
            } else if (y > h / 2 && y < h / 2 + 6 && x > w / 2 && x < w / 2 + 40) p = ROCK; // corniche
        }
    return m;
}

sbx_world* creer(const std::vector<std::uint8_t>& m, int w, int h, const int* valeurs) {
    sbx_scene s{};
    s.width = w;
    s.height = h;
    s.materials = m.data();
    s.seed = 7;
    return E->world_create(&s, valeurs);
}

std::int64_t compter(const std::vector<std::uint8_t>& m, int materiau) {
    return std::count(m.begin(), m.end(), std::uint8_t(materiau));
}

// Référence dense de la même règle : une grille, pas de régions, pas de sommeil.
struct Reference {
    int w, h, L, H;
    std::vector<std::uint8_t> c;
    Reference(const std::vector<std::uint8_t>& m, int w_, int h_) : w(w_), h(h_), L((w_ + 3) & ~1), H((h_ + 3) & ~1), c(std::size_t(L) * H, ROCK) {
        for (int y = 0; y < h; ++y) std::memcpy(&c[std::size_t(y + 1) * L + 1], &m[std::size_t(y) * w], std::size_t(w));
    }
    void pas(std::uint32_t graine, std::uint32_t numero) {
        const int phase = int(numero & 1u);
        const std::uint32_t sel = sbx::multiscale::hash32(graine ^ sbx::multiscale::hash32(numero));
        for (int y = phase; y + 1 < H; y += 2) {
            const std::uint32_t ligne = sbx::multiscale::rowSalt(sel, std::uint32_t(y));
            for (int x = phase; x + 1 < L; x += 2) {
                std::uint8_t* q = &c[std::size_t(y) * L + x];
                const unsigned s = q[0] | q[1] << 2 | q[L] << 4 | q[L + 1] << 6;
                const unsigned r = sbx::multiscale::TABLE[s << 4 | sbx::multiscale::blockDraw(ligne, std::uint32_t(x))];
                q[0] = r & 3; q[1] = (r >> 2) & 3; q[L] = (r >> 4) & 3; q[L + 1] = std::uint8_t(r >> 6);
            }
        }
    }
    bool egale(const std::vector<std::uint8_t>& m) const {
        for (int y = 0; y < h; ++y)
            if (std::memcmp(&c[std::size_t(y + 1) * L + 1], &m[std::size_t(y) * w], std::size_t(w))) return false;
        return true;
    }
};

// 1. Zone fine sur tout le monde, sommeil coupé : la grille découpée en
//    régions donne la même chose qu'une grille dense.
void essaiReference() {
    std::printf("reference dense\n");
    sbx::multiscale::buildTables();
    for (const auto& taille : {std::pair<int, int>{300, 170}, {126, 62}, {64, 64}, {191, 130}}) {
        const int w = taille.first, h = taille.second;
        const auto m = sceneNuage(w, h, 11);
        const int sansSommeil[] = {0, 1, 1}; // ni sommeil ni mise à niveau : la règle des blocs seule
        sbx_world* monde = creer(m, w, h, sansSommeil);
        VERIFIER(monde, "creation %dx%d", w, h);
        if (!monde) continue;
        Reference ref(m, w, h);
        std::vector<std::uint8_t> g(m.size());
        bool egal = true;
        int pas = 0;
        for (; pas < 900 && egal; pas += 37) {
            E->step(monde, 37);
            for (int k = 0; k < 37; ++k) ref.pas(7, std::uint32_t(pas + k));
            E->read_materials(monde, g.data());
            egal = ref.egale(g);
        }
        VERIFIER(egal, "%dx%d : grille differente de la reference avant le pas %d", w, h, pas);
        E->world_destroy(monde);
    }
}

// 2. Sommeil : même grille pour 1 et 4 fils, matière conservée, tout finit
//    par dormir. 3. Aller-retour hors de la zone fine au repos : pixels exacts.
void essaiSommeilEtGel() {
    std::printf("sommeil, fils, gel exact\n");
    const int w = 400, h = 220;
    const auto m = sceneNuage(w, h, 5);
    std::vector<std::uint8_t> finales[2];
    const int fils = sbx_thread_count();
    for (int tour = 0; tour < 2; ++tour) {
        sbx_set_thread_count(tour ? 4 : 1);
        sbx_world* monde = creer(m, w, h, nullptr);
        E->step(monde, 2500);
        finales[tour].resize(m.size());
        E->read_materials(monde, finales[tour].data());
        VERIFIER(E->water_mass(monde) == compter(m, WATER), "eau %lld au lieu de %lld", (long long)E->water_mass(monde), (long long)compter(m, WATER));
        VERIFIER(E->sand_mass(monde) == compter(m, SAND), "sable");
        VERIFIER(compter(finales[tour], ROCK) == compter(m, ROCK), "roche");
        if (tour == 1) {
            sbx_multiscale_stats s{};
            int pas = 2500;
            for (; pas < 30000; pas += 100) {
                E->step(monde, 100);
                sbx_multiscale_statistics(monde, &s);
                if (s.fine_awake == 0) break;
            }
            VERIFIER(s.fine_awake == 0, "encore %lld regions eveillees au pas %d", (long long)s.fine_awake, pas);
            std::printf("  repos au pas %d\n", pas);
            std::vector<std::uint8_t> repos(m.size()), apres(m.size());
            E->read_materials(monde, repos.data());
            // La zone fine s'en va : tout est gelé ou uniforme, rien ne change.
            sbx_multiscale_set_focus(monde, nullptr, 0);
            E->step(monde, 200);
            sbx_multiscale_statistics(monde, &s);
            VERIFIER(s.fine == 0 && s.coarse == 0, "hors zone au repos : %lld fines, %lld grossieres", (long long)s.fine, (long long)s.coarse);
            E->read_materials(monde, apres.data());
            VERIFIER(apres == repos, "pixels modifies par le gel");
            // Elle revient : mêmes pixels, et tout se rendort.
            const sbx_focus tout{0, 0, w, h};
            sbx_multiscale_set_focus(monde, &tout, 1);
            E->step(monde, 200);
            sbx_multiscale_statistics(monde, &s);
            E->read_materials(monde, apres.data());
            VERIFIER(apres == repos, "pixels modifies par le retour de la zone fine");
            VERIFIER(s.fine > 0 && s.fine_awake == 0, "retour : %lld fines, %lld eveillees", (long long)s.fine, (long long)s.fine_awake);
        }
        E->world_destroy(monde);
    }
    sbx_set_thread_count(fils);
    VERIFIER(finales[0] == finales[1], "grilles differentes pour 1 et 4 fils");
}

// ---- grande carte procédurale ----
struct Carte {
    int w, h;
    std::uint32_t graine;
    bool calme = false; // sans lacs ni blocs suspendus : rien ne bouge hors de la zone fine
    int sol(int x) const { // hauteur du sol rocheux, collines lentes
        const int a = int(hacher(std::uint32_t(x / 512) ^ graine) % 200u), b = int(hacher(std::uint32_t(x / 512 + 1) ^ graine) % 200u);
        const int t = x % 512;
        return h - 60 - (a * (512 - t) + b * t) / 512;
    }
    std::uint8_t pixel(int x, int y) const {
        if (y >= h - 4 || x < 3 || x >= w - 3) return ROCK;
        const int s = sol(x);
        if (y >= s) return ROCK;
        if (y >= s - 24) return SAND;
        if (calme) return AIR;
        // Lacs dans les creux, sous une ligne d'eau par tranche de carte.
        const int niveau = h - 140 - int(hacher(std::uint32_t(x / 2048) + 99u + graine) % 60u);
        if (y >= niveau) return WATER;
        // Blocs de sable et d'eau suspendus, loin les uns des autres.
        const int bx = x / 700, dx = x % 700, dy = y - 60;
        if (dy >= 0 && dy < 80 && dx >= 300 && dx < 380) return hacher(std::uint32_t(bx) + graine) % 3u == 0 ? SAND : hacher(std::uint32_t(bx) + graine) % 3u == 1 ? WATER : AIR;
        return AIR;
    }
    static void source(void* user, int x, int y, int width, int height, std::uint8_t* out) {
        const Carte* c = static_cast<const Carte*>(user);
        for (int j = 0; j < height; ++j)
            for (int i = 0; i < width; ++i) out[std::size_t(j) * width + i] = c->pixel(x + i, y + j);
    }
};

std::int64_t compterRegion(sbx_world* monde, int w, int h, int materiau) {
    std::vector<std::uint8_t> g(std::size_t(w) * h);
    sbx_multiscale_read_region(monde, 0, 0, w, h, g.data());
    return compter(g, materiau);
}

// 4. La zone fine traverse une grande carte pendant que de la matière tombe
//    près et loin : conservation exacte, même résultat pour 1 et 4 fils.
void essaiZoneMobile() {
    std::printf("zone fine mobile sur 4096x1024\n");
    Carte carte{4096, 1024, 3};
    std::vector<std::uint8_t> finales[2];
    const int fils = sbx_thread_count();
    for (int tour = 0; tour < 2; ++tour) {
        sbx_set_thread_count(tour ? 4 : 1);
        sbx_focus zone{100, 300, 640, 360};
        sbx_world* monde = sbx_multiscale_world_create(carte.w, carte.h, 9, Carte::source, &carte, &zone, 1, nullptr);
        VERIFIER(monde, "creation");
        if (!monde) return;
        std::int64_t eau = E->water_mass(monde), sable = E->sand_mass(monde);
        const std::int64_t roche = compterRegion(monde, carte.w, carte.h, ROCK);
        VERIFIER(eau == compterRegion(monde, carte.w, carte.h, WATER) && sable == compterRegion(monde, carte.w, carte.h, SAND), "masses initiales");
        VERIFIER(eau > 0 && sable > 0, "carte vide");
        int direction = 5;
        for (int pas = 0; pas < 4000; pas += 20) {
            zone.x += direction * 20;
            if (zone.x + zone.width > carte.w - 50 || zone.x < 50) direction = -direction;
            sbx_multiscale_set_focus(monde, &zone, 1);
            if (pas % 200 == 0) { // pinceau dans la zone fine et très loin d'elle
                E->deposit(monde, zone.x + 300, zone.y + 40, 12, SBX_SAND);
                E->deposit(monde, (zone.x + 2000) % carte.w, 200, 15, SBX_WATER);
                E->deposit(monde, (zone.x + 2500) % carte.w, 150, 10, SBX_SAND);
                VERIFIER(E->water_mass(monde) >= eau && E->sand_mass(monde) >= sable, "le pinceau retire de la matiere");
                eau = E->water_mass(monde);
                sable = E->sand_mass(monde);
            }
            E->step(monde, 20);
            if (E->water_mass(monde) != eau || E->sand_mass(monde) != sable) {
                VERIFIER(false, "pas %d : eau %lld (attendu %lld), sable %lld (attendu %lld)", pas + 20, (long long)E->water_mass(monde),
                         (long long)eau, (long long)E->sand_mass(monde), (long long)sable);
                break;
            }
        }
        finales[tour].resize(std::size_t(carte.w) * carte.h);
        sbx_multiscale_read_region(monde, 0, 0, carte.w, carte.h, finales[tour].data());
        VERIFIER(compter(finales[tour], WATER) == eau && compter(finales[tour], SAND) == sable, "lecture et masses en desaccord");
        VERIFIER(compter(finales[tour], ROCK) == roche, "la roche a change");
        sbx_multiscale_stats s{};
        sbx_multiscale_statistics(monde, &s);
        std::printf("  %d fil(s) : %lld regions, %lld fines (%lld eveillees), %lld grossieres, %lld gelees, %lld uniformes, %lld Ko\n", tour ? 4 : 1,
                    (long long)s.regions, (long long)s.fine, (long long)s.fine_awake, (long long)s.coarse, (long long)s.frozen, (long long)s.uniform, (long long)(s.bytes / 1024));
        VERIFIER(s.fine <= 16 * 12, "trop de regions fines : %lld", (long long)s.fine);
        E->world_destroy(monde);
    }
    sbx_set_thread_count(fils);
    VERIFIER(finales[0] == finales[1], "grilles differentes pour 1 et 4 fils");
}

// 5. Sans zone fine : la couche grossière fait tomber le sable, l'empile et
//    met l'eau à niveau, puis s'arrête.
void essaiLointain() {
    std::printf("couche grossiere seule\n");
    const int w = 1024, h = 512;
    std::vector<std::uint8_t> m(std::size_t(w) * h, AIR);
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x) {
            std::uint8_t& p = m[std::size_t(y) * w + x];
            if (y >= h - 8 || x < 8 || x >= w - 8) p = ROCK;
            else if (x >= 500 && x < 508 && y >= h - 200) p = ROCK;            // mur entre deux bassins
            else if (x >= 100 && x < 260 && y >= 40 && y < 200) p = SAND;       // bloc de sable en l'air
            else if (x >= 600 && x < 700 && y >= 100 && y < 400) p = WATER;     // colonne d'eau à droite
        }
    const int lointain[] = {2, 0, 0};
    sbx_world* monde = creer(m, w, h, lointain);
    sbx_multiscale_stats s{};
    int pas = 0;
    for (; pas < 40000; pas += 200) {
        E->step(monde, 200);
        sbx_multiscale_statistics(monde, &s);
        if (s.coarse_awake == 0) break;
    }
    VERIFIER(s.coarse_awake == 0 && s.fine == 0, "encore %lld regions examinees au pas %d", (long long)s.coarse_awake, pas);
    std::printf("  repos au pas %d\n", pas);
    std::vector<std::uint8_t> g(m.size());
    E->read_materials(monde, g.data());
    VERIFIER(compter(g, SAND) == compter(m, SAND) && compter(g, WATER) == compter(m, WATER) && compter(g, ROCK) == compter(m, ROCK), "conservation");
    // Sable : tombé au sol, en tas dont la pente ne dépasse pas 45° à
    // l'échelle des mailles (une maille de 8 d'écart par colonne de mailles).
    int haut = h, hauteurPrecedente = -1, penteMax = 0;
    for (int cx = 1; cx < 62; ++cx) {
        int hauteur = 0;
        for (int x = cx * 8; x < cx * 8 + 8; ++x)
            for (int y = 0; y < h; ++y)
                if (g[std::size_t(y) * w + x] == SAND) { ++hauteur; haut = std::min(haut, y); }
        if (hauteurPrecedente >= 0) penteMax = std::max(penteMax, std::abs(hauteur - hauteurPrecedente));
        hauteurPrecedente = hauteur;
    }
    VERIFIER(haut > 300, "du sable est reste en l'air (ligne %d)", haut);
    VERIFIER(penteMax <= 64 + 8, "talus trop raide : %d pixels d'ecart entre deux colonnes de mailles", penteMax);
    // Eau : étalée dans le bassin de droite, surface plane à une maille près, rien à gauche du mur.
    int surfaceMin = h, surfaceMax = 0, eauAGauche = 0;
    for (int x = 508; x < w - 8; ++x) {
        int surface = h;
        for (int y = 0; y < h; ++y)
            if (g[std::size_t(y) * w + x] == WATER) { surface = y; break; }
        surfaceMin = std::min(surfaceMin, surface);
        surfaceMax = std::max(surfaceMax, surface);
    }
    for (int x = 8; x < 500; ++x)
        for (int y = 0; y < h; ++y) eauAGauche += g[std::size_t(y) * w + x] == WATER;
    VERIFIER(surfaceMax - surfaceMin <= 16, "surface de l'eau entre les lignes %d et %d", surfaceMin, surfaceMax);
    VERIFIER(eauAGauche == 0, "%d pixels d'eau ont traverse le mur", eauAGauche);
    std::printf("  sable : sommet ligne %d, ecart max %d ; eau : surface entre %d et %d\n", haut, penteMax, surfaceMin, surfaceMax);
    E->world_destroy(monde);
}

// Rien ne doit rester en l'air quand tout dort : aucun pixel de sable ou
// d'eau juste au-dessus d'un pixel d'air.
int suspendus(const std::vector<std::uint8_t>& g, int w, int h) {
    int n = 0;
    for (int y = 0; y + 1 < h; ++y)
        for (int x = 0; x < w; ++x) n += (g[std::size_t(y) * w + x] == SAND || g[std::size_t(y) * w + x] == WATER) && g[std::size_t(y + 1) * w + x] == AIR;
    return n;
}

struct Tableau {
    int w;
    std::vector<std::uint8_t> m;
    static void source(void* user, int x, int y, int width, int height, std::uint8_t* out) {
        const Tableau* t = static_cast<const Tableau*>(user);
        for (int j = 0; j < height; ++j) std::memcpy(out + std::size_t(j) * width, &t->m[std::size_t(y + j) * t->w + x], std::size_t(width));
    }
};

// 6. Bords de la zone fine (revue du commit a92df04). La colonne et la ligne
//    d'une région fine qui touchent une région qui ne l'est pas suivent la
//    règle comme les autres, et une région hors zone se vide dans la zone
//    fine quand celle-ci lui fait de la place.
void essaiBords() {
    std::printf("bords de la zone fine\n");
    const auto repos = [](sbx_world* monde, int limite) {
        sbx_multiscale_stats s{};
        int pas = 0;
        for (; pas < limite; pas += 200) {
            E->step(monde, 200);
            sbx_multiscale_statistics(monde, &s);
            if (s.fine_awake == 0 && s.coarse_awake == 0) break;
        }
        VERIFIER(s.fine_awake == 0 && s.coarse_awake == 0, "pas de repos apres %d pas", pas);
    };
    { // colonnes de sable sur les quatre bords d'une région fine isolée
        const int w = 320, h = 320;
        Tableau t{w, std::vector<std::uint8_t>(std::size_t(w) * h, AIR)};
        for (int x = 0; x < w; ++x) t.m[std::size_t(h - 1) * w + x] = ROCK;
        // Régions de stockage : colonnes du monde 63, 127, 191... et lignes de même.
        for (int y = 20; y < 110; ++y)
            for (int x : {126, 127, 128, 190, 191}) t.m[std::size_t(y) * w + x] = SAND;
        for (int x = 100; x < 220; ++x)
            for (int y : {126, 127, 128, 190, 191}) t.m[std::size_t(y) * w + x] = x % 3 ? WATER : SAND;
        for (int zone = 0; zone < 3; ++zone) {
            const sbx_focus f[] = {{130, 130, 60, 60}, {0, 0, 120, 120}, {200, 60, 100, 200}};
            sbx_world* monde = sbx_multiscale_world_create(w, h, 1, Tableau::source, &t, &f[zone], 1, nullptr);
            repos(monde, 20000);
            std::vector<std::uint8_t> g(t.m.size());
            E->read_materials(monde, g.data());
            VERIFIER(suspendus(g, w, h) == 0, "zone %d : %d pixels suspendus", zone, suspendus(g, w, h));
            VERIFIER(compter(g, SAND) == compter(t.m, SAND) && compter(g, WATER) == compter(t.m, WATER), "zone %d : conservation", zone);
            E->world_destroy(monde);
        }
    }
    { // lac hors zone au-dessus d'un plancher percé dont le dessous est fin
        const int w = 256, h = 448;
        Tableau t{w, std::vector<std::uint8_t>(std::size_t(w) * h, AIR)};
        for (int y = 0; y < h; ++y)
            for (int x = 0; x < w; ++x) {
                std::uint8_t& p = t.m[std::size_t(y) * w + x];
                if (x < 2 || x >= w - 2 || y >= h - 2) p = ROCK;
                else if (y == 260 && !(x >= 120 && x < 136)) p = ROCK;
                else if (y < 260) p = WATER;
            }
        const sbx_focus f{0, 300, w, 148};
        sbx_world* monde = sbx_multiscale_world_create(w, h, 1, Tableau::source, &t, &f, 1, nullptr);
        repos(monde, 200000);
        std::vector<std::uint8_t> g(t.m.size());
        E->read_materials(monde, g.data());
        std::int64_t dessous = 0;
        for (int y = 261; y < h; ++y)
            for (int x = 0; x < w; ++x) dessous += g[std::size_t(y) * w + x] == WATER;
        // Le dessous (185 lignes de 252) se remplit entièrement ; le reste demeure sur le plancher.
        VERIFIER(dessous == std::int64_t(252) * 185, "%lld pixels d'eau sous le plancher au lieu de %lld", (long long)dessous, (long long)252 * 185);
        VERIFIER(suspendus(g, w, h) == 0, "%d pixels suspendus", suspendus(g, w, h));
        VERIFIER(compter(g, WATER) == compter(t.m, WATER), "conservation");
        E->world_destroy(monde);
    }
    { // sable au repos sur une corniche gelée, au-dessus d'une zone fine active (revue du commit ce201a2)
        const int w = 190, h = 318;
        Tableau t{w, std::vector<std::uint8_t>(std::size_t(w) * h, AIR)};
        for (int x = 0; x < w; ++x) {
            t.m[std::size_t(h - 1) * w + x] = ROCK;
            if (x < 19 || x > 22) t.m[std::size_t(190) * w + x] = ROCK; // plancher percé
        }
        for (int x = 15; x < 18; ++x) t.m[std::size_t(189) * w + x] = SAND; // trois grains posés près du trou
        for (int y = 200; y < 210; ++y)
            for (int x = 60; x < 70; ++x) t.m[std::size_t(y) * w + x] = SAND; // bloc qui tombe dans la zone fine
        const sbx_focus f{0, 255, w, h - 255};
        sbx_world* monde = sbx_multiscale_world_create(w, h, 1, Tableau::source, &t, &f, 1, nullptr);
        repos(monde, 20000);
        std::vector<std::uint8_t> g(t.m.size());
        E->read_materials(monde, g.data());
        int poses = 0;
        for (int x = 15; x < 18; ++x) poses += g[std::size_t(189) * w + x] == SAND;
        sbx_multiscale_stats s{};
        sbx_multiscale_statistics(monde, &s);
        VERIFIER(poses == 3, "%d grains sur 3 sont restes sur la corniche", poses);
        VERIFIER(s.coarse == 0, "%lld regions passees en mailles", (long long)s.coarse);
        VERIFIER(suspendus(g, w, h) == 0, "%d pixels suspendus", suspendus(g, w, h));
        E->world_destroy(monde);
    }
    // Arguments hors limites : un refus, pas un arrêt du programme.
    Tableau vide{1, {AIR}};
    VERIFIER(!sbx_multiscale_world_create(2147483647, 1, 1, Tableau::source, &vide, nullptr, 0, nullptr), "largeur hors limite acceptee");
    VERIFIER(!sbx_multiscale_world_create(1, -5, 1, Tableau::source, &vide, nullptr, 0, nullptr), "hauteur negative acceptee");
    sbx_world* petit = sbx_multiscale_world_create(1, 1, 1, Tableau::source, &vide, nullptr, 0, nullptr);
    VERIFIER(petit, "monde 1x1");
    if (petit) {
        E->deposit(petit, 10, 10, 2147483647, SBX_SAND);
        E->step(petit, 20);
        VERIFIER(E->sand_mass(petit) == 1, "pinceau de rayon maximal");
        E->world_destroy(petit);
    }
}

// ---- banc ----
double millisecondes() {
    using namespace std::chrono;
    return duration<double, std::milli>(steady_clock::now().time_since_epoch()).count();
}

void banc() {
    std::printf("moteur %s, regles %u, %d fil(s)\n", E->id, E->rules_version, sbx_thread_count());
    std::printf("Zone fine de 1920x1080 au centre, pinceau de sable et d'eau dans la zone tous les 16 pas, 2000 pas mesures apres 500 pas.\n");
    for (int partout = 0; partout < 2; ++partout) {
        std::printf(partout ? "\nActivite partout : lacs a niveler et un bloc de sable ou d'eau suspendu tous les 700 pixels sur toute la carte.\n"
                            : "\nActivite locale : hors de la zone fine, la carte est au repos.\n");
        std::printf("%-14s %10s %10s %10s %9s %8s %8s %8s %8s %10s\n", "carte", "creation s", "median ms", "p95 ms", "regions", "fines", "eveil.", "gross.", "gelees", "memoire Mo");
        for (const auto& taille : {std::pair<int, int>{2048, 1152}, {8192, 2048}, {32768, 4096}, {131072, 8192}}) {
            Carte carte{taille.first, taille.second, 3, !partout};
            sbx_focus zone{carte.w / 2 - 960, carte.h - 1080 - 100, 1920, 1080};
            const double t0 = millisecondes();
            sbx_world* monde = sbx_multiscale_world_create(carte.w, carte.h, 9, Carte::source, &carte, &zone, 1, nullptr);
            if (!monde) { std::printf("%dx%d : creation impossible\n", carte.w, carte.h); continue; }
            const double creation = (millisecondes() - t0) / 1000.0;
            std::vector<double> temps;
            for (int pas = 0; pas < 2500; ++pas) {
                if (pas % 16 == 0) {
                    E->deposit(monde, zone.x + 400 + (pas * 7) % 1100, zone.y + 60, 10, SBX_SAND);
                    E->deposit(monde, zone.x + 300 + (pas * 13) % 1300, zone.y + 30, 10, SBX_WATER);
                }
                const double a = millisecondes();
                E->step(monde, 1);
                if (pas >= 500) temps.push_back(millisecondes() - a);
            }
            std::sort(temps.begin(), temps.end());
            sbx_multiscale_stats s{};
            sbx_multiscale_statistics(monde, &s);
            char nom[32];
            std::snprintf(nom, sizeof nom, "%dx%d", carte.w, carte.h);
            std::printf("%-14s %10.2f %10.3f %10.3f %9lld %8lld %8lld %8lld %8lld %10.1f\n", nom, creation, temps[temps.size() / 2], temps[temps.size() * 95 / 100],
                        (long long)s.regions, (long long)s.fine, (long long)s.fine_awake, (long long)s.coarse, (long long)s.frozen, s.bytes / 1048576.0);
            E->world_destroy(monde);
        }
    }
}

// 7. Mise à niveau par bassin : l'eau remonte dans la branche basse d'un
//    siphon, dans la zone fine comme au loin, et une poche d'air fermée reste.
void essaiNiveau() {
    std::printf("mise a niveau par bassin\n");
    // Stockage = monde + 1 : les parois tombent sur des bords de mailles de 8.
    const int w = 254, h = 190;
    std::vector<std::uint8_t> m(std::size_t(w) * h, ROCK);
    const auto remplir = [&](int x0, int y0, int x1, int y1, std::uint8_t materiau) {
        for (int y = y0; y < y1; ++y)
            for (int x = x0; x < x1; ++x) m[std::size_t(y) * w + x] = materiau;
    };
    remplir(31, 15, 47, 167, AIR);    // branche gauche
    remplir(191, 15, 207, 167, AIR);  // branche droite
    remplir(31, 151, 207, 167, AIR);  // conduit du bas
    remplir(111, 135, 127, 151, AIR); // poche fermée au-dessus du conduit
    remplir(31, 39, 47, 167, WATER);
    remplir(191, 135, 207, 167, WATER);
    remplir(47, 151, 191, 167, WATER);
    const auto surface = [&](const std::vector<std::uint8_t>& g, int x0) {
        std::int64_t eau = 0;
        for (int y = 15; y < 151; ++y)
            for (int x = x0; x < x0 + 16; ++x) eau += g[std::size_t(y) * w + x] == WATER;
        return int(eau / 16); // hauteur d'eau moyenne au-dessus du conduit
    };
    const auto poche = [&](const std::vector<std::uint8_t>& g) {
        int air = 0;
        for (int y = 135; y < 151; ++y)
            for (int x = 111; x < 127; ++x) air += g[std::size_t(y) * w + x] == AIR;
        return air;
    };
    std::vector<std::uint8_t> g(m.size());
    for (int cas = 0; cas < 3; ++cas) {
        // 0 : zone fine partout ; 1 : sans mise à niveau ; 2 : tout au loin.
        const int valeurs[3][3] = {{0, 0, 0}, {0, 0, 1}, {2, 0, 0}};
        const char* const noms[3] = {"zone fine", "sans mise a niveau", "au loin"};
        sbx_world* monde = creer(m, w, h, valeurs[cas]);
        VERIFIER(monde, "creation");
        if (!monde) continue;
        E->step(monde, 6000);
        E->read_materials(monde, g.data());
        const int gauche = surface(g, 31), droite = surface(g, 191);
        std::printf("  %s : %d px d'eau a gauche, %d a droite, poche %d px d'air\n", noms[cas], gauche, droite, poche(g));
        VERIFIER(compter(g, WATER) == compter(m, WATER) && E->water_mass(monde) == compter(m, WATER), "%s : eau non conservee", noms[cas]);
        if (cas == 1) VERIFIER(gauche == 112 && droite == 16, "%s : l'eau a bouge", noms[cas]);
        else VERIFIER(std::abs(gauche - droite) <= 4, "%s : ecart de %d px entre les branches", noms[cas], std::abs(gauche - droite));
        if (cas != 2) VERIFIER(poche(g) == 256, "%s : poche d'air a %d px", noms[cas], poche(g));
        if (cas == 0) {
            sbx_multiscale_stats s{};
            E->step(monde, 2000);
            sbx_multiscale_statistics(monde, &s);
            VERIFIER(s.fine_awake == 0, "%s : %lld regions encore eveillees", noms[cas], (long long)s.fine_awake);
        }
        E->world_destroy(monde);
    }
}

// 8. Corps de l'hôte : ils déplacent la matière sans en perdre, se lisent
//    SBX_BODY, gardent leur région fine, et un refus ne change rien.
void essaiPersonnages() {
    std::printf("corps de l'hote\n");
    const int w = 400, h = 220;
    const auto m = sceneNuage(w, h, 5);
    const std::int64_t eau = compter(m, WATER), sable = compter(m, SAND), roche = compter(m, ROCK);
    std::vector<std::uint8_t> finales[2];
    const int fils = sbx_thread_count();
    for (int tour = 0; tour < 2; ++tour) {
        sbx_set_thread_count(tour ? 4 : 1);
        sbx_world* monde = creer(m, w, h, nullptr);
        std::vector<std::uint8_t> g(m.size());
        int refus = 0, corps = 0;
        // Un corps de 12 x 20 traverse le bassin et le tas, un autre reste posé.
        for (int pas = 0; pas < 700; ++pas) {
            std::vector<sbx_span> spans;
            const int x = 20 + pas / 2, y = 150 + int(hacher(std::uint32_t(pas / 40)) % 30u);
            for (int k = 0; k < 20; ++k) spans.push_back(sbx_span{y + k, x, x + 12, SBX_SPAN_MOVING});
            for (int k = 0; k < 6; ++k) spans.push_back(sbx_span{100 + k, 300, 330, SBX_SPAN_FIXED});
            if (!E->occupy(monde, spans.data(), int(spans.size()))) ++refus;
            const sbx_water_contact contact{x + 6, y + 10, 8, 1};
            E->stir_water(monde, &contact, 1);
            E->step(monde, 1);
            if (pas % 50 == 49) {
                E->read_materials(monde, g.data());
                corps = int(compter(g, SBX_BODY));
                VERIFIER(compter(g, WATER) == eau && compter(g, SAND) == sable && E->water_mass(monde) == eau && E->sand_mass(monde) == sable,
                         "pas %d : matiere non conservee (eau %lld/%lld, sable %lld/%lld)", pas, (long long)compter(g, WATER), (long long)eau,
                         (long long)compter(g, SAND), (long long)sable);
                VERIFIER(compter(g, ROCK) + corps + compter(g, AIR) + eau + sable == std::int64_t(m.size()) && corps >= 180, "pas %d : %d px de corps", pas, corps);
            }
        }
        std::printf("  %d fil(s) : %d refus sur 700 poses, %d px de corps\n", tour ? 4 : 1, refus, corps);
        // La zone fine s'en va : les régions des corps restent fines.
        sbx_multiscale_set_focus(monde, nullptr, 0);
        E->step(monde, 64);
        std::vector<std::uint8_t> nuances(m.size());
        E->read_shades(monde, nuances.data());
        E->read_materials(monde, g.data());
        const int nuance = nuances[std::size_t(102) * w + 310]; // 255 : région fine
        VERIFIER(nuance == 255 && g[std::size_t(102) * w + 310] == SBX_BODY, "corps hors zone : nuance %d", nuance);
        // Sans corps : la roche d'origine, toute la matière, et plus de région fine.
        VERIFIER(E->occupy(monde, nullptr, 0) == 1, "liberation refusee");
        E->step(monde, 600);
        E->read_materials(monde, g.data());
        VERIFIER(compter(g, SBX_BODY) == 0 && compter(g, ROCK) == roche && compter(g, WATER) == eau && compter(g, SAND) == sable, "apres liberation");
        sbx_multiscale_stats s{};
        sbx_multiscale_statistics(monde, &s);
        VERIFIER(s.fine == 0, "apres liberation : %lld regions fines", (long long)s.fine);
        finales[tour] = g;
        E->world_destroy(monde);
    }
    sbx_set_thread_count(fils);
    VERIFIER(finales[0] == finales[1], "grilles differentes entre 1 et 4 fils");

    // Refus : une cuve pleine et fermée n'a pas de place pour l'eau chassée.
    const int c = 96;
    std::vector<std::uint8_t> cuve(std::size_t(c) * c, ROCK);
    for (int y = 20; y < 60; ++y)
        for (int x = 20; x < 60; ++x) cuve[std::size_t(y) * c + x] = WATER;
    sbx_world* monde = creer(cuve, c, c, nullptr);
    std::vector<sbx_span> spans;
    for (int k = 0; k < 8; ++k) spans.push_back(sbx_span{30 + k, 30, 40, SBX_SPAN_MOVING});
    std::vector<std::uint8_t> g(cuve.size());
    VERIFIER(E->occupy(monde, spans.data(), int(spans.size())) == 0, "pose acceptee dans une cuve pleine");
    E->read_materials(monde, g.data());
    VERIFIER(g == cuve, "un refus a change la grille");
    // Dans la roche d'origine : accepté, rien ne bouge, la roche reste de la roche.
    for (auto& span : spans) span.x0 = 2, span.x1 = 10;
    VERIFIER(E->occupy(monde, spans.data(), int(spans.size())) == 1, "pose refusee dans la roche");
    E->read_materials(monde, g.data());
    VERIFIER(g == cuve, "un corps dans la roche a change la grille");
    E->world_destroy(monde);
}

// 9. Chaleur : le total ne change jamais, la matière emporte sa température,
//    la conduction égalise, et le résultat ne dépend pas des fils.
void essaiChaleur() {
    std::printf("chaleur\n");
    const int w = 400, h = 220;
    const auto m = sceneNuage(w, h, 5);
    std::vector<std::int16_t> t(m.size(), 200);
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x) {
            if (m[std::size_t(y) * w + x] == WATER && y < h / 2) t[std::size_t(y) * w + x] = 800; // pluie chaude
            if (y >= h - 25 && x > 300) t[std::size_t(y) * w + x] = -100;                          // sol gelé à droite
        }
    const auto chaleur = [](sbx_world* monde) {
        sbx_multiscale_stats s{};
        sbx_multiscale_statistics(monde, &s);
        return s.heat;
    };
    std::vector<std::int16_t> champs[2];
    std::vector<std::uint8_t> grilles[2];
    const int fils = sbx_thread_count();
    for (int tour = 0; tour < 2; ++tour) {
        sbx_set_thread_count(tour ? 4 : 1);
        sbx_scene scene{};
        scene.width = w; scene.height = h; scene.materials = m.data(); scene.temperature = t.data(); scene.seed = 7;
        sbx_world* monde = E->world_create(&scene, nullptr);
        const std::int64_t depart = chaleur(monde);
        bool constant = true;
        // L'eau chaude tombe : après 8 pas, les pixels les plus chauds sont encore de l'eau
        // (une goutte isolée cède vite sa chaleur à l'air qui l'entoure).
        E->step(monde, 8);
        std::vector<std::int16_t> champ(m.size());
        std::vector<std::uint8_t> g(m.size());
        sbx_multiscale_read_temperature(monde, 0, 0, w, h, champ.data());
        E->read_materials(monde, g.data());
        std::int64_t chauds = 0, chaudsEau = 0;
        for (std::size_t i = 0; i < g.size(); ++i)
            if (champ[i] > 600) { ++chauds; chaudsEau += g[i] == WATER; }
        VERIFIER(chauds > 1000 && chaudsEau * 10 >= chauds * 9, "pixels chauds : %lld, dont %lld d'eau", (long long)chauds, (long long)chaudsEau);
        for (int k = 0; k < 6; ++k) {
            E->step(monde, 500);
            constant &= chaleur(monde) == depart;
            if (k == 2) sbx_multiscale_set_focus(monde, nullptr, 0); // la zone fine s'en va...
            if (k == 3) { const sbx_focus tout{0, 0, w, h}; sbx_multiscale_set_focus(monde, &tout, 1); } // ... et revient
        }
        VERIFIER(constant, "la chaleur totale a change");
        // Un apport : exactement ce qui est demandé, dans la zone fine comme au loin.
        sbx_pixel pixel{};
        VERIFIER(sbx_multiscale_add_heat(monde, 50, 30, 5000) == 1 && chaleur(monde) == depart + 5000 * 256, "apport en zone fine");
        VERIFIER(E->inspect(monde, 50, 30, &pixel) == 1 && pixel.has_state == 1 && pixel.temperature > 5000, "inspection : %d", int(pixel.temperature));
        VERIFIER(sbx_multiscale_add_heat(monde, -1, 30, 10) == 0 && sbx_multiscale_add_heat(monde, 50, 30, 40000) == 0 && chaleur(monde) == depart + 5000 * 256, "apports refuses");
        sbx_multiscale_set_focus(monde, nullptr, 0);
        E->step(monde, 16);
        VERIFIER(sbx_multiscale_add_heat(monde, 200, 100, -700) == 1 && chaleur(monde) == depart + 4300 * 256, "apport au loin");
        const sbx_focus tout{0, 0, w, h};
        sbx_multiscale_set_focus(monde, &tout, 1);
        E->step(monde, 400);
        VERIFIER(chaleur(monde) == depart + 4300 * 256, "chaleur apres retour de la zone fine");
        champs[tour].resize(m.size());
        grilles[tour].resize(m.size());
        sbx_multiscale_read_temperature(monde, 0, 0, w, h, champs[tour].data());
        E->read_materials(monde, grilles[tour].data());
        E->world_destroy(monde);
    }
    sbx_set_thread_count(fils);
    VERIFIER(champs[0] == champs[1] && grilles[0] == grilles[1], "resultat different entre 1 et 4 fils");
    // La chaleur ne change pas le chemin de la matière : même grille sans champ de température.
    {
        sbx_world* monde = creer(m, w, h, nullptr);
        const sbx_focus tout{0, 0, w, h};
        E->step(monde, 8);
        for (int k = 0; k < 6; ++k) { // les mêmes allers et retours de la zone fine que ci-dessus
            E->step(monde, 500);
            if (k == 2) sbx_multiscale_set_focus(monde, nullptr, 0);
            if (k == 3) sbx_multiscale_set_focus(monde, &tout, 1);
        }
        sbx_multiscale_set_focus(monde, nullptr, 0);
        E->step(monde, 16);
        sbx_multiscale_set_focus(monde, &tout, 1);
        E->step(monde, 400);
        std::vector<std::uint8_t> g(m.size());
        E->read_materials(monde, g.data());
        E->world_destroy(monde);
        VERIFIER(g == grilles[0], "la chaleur a change la grille");
    }

    // Deux régions voisines, chacune à une seule température : la chaleur passe la limite.
    {
        const int lw = 126, lh = 62; // la limite des régions tombe entre x = 62 et x = 63
        const std::vector<std::uint8_t> bloc(std::size_t(lw) * lh, ROCK);
        std::vector<std::int16_t> cote(bloc.size());
        for (int i = 0; i < lw * lh; ++i) cote[std::size_t(i)] = i % lw < 63 ? 1000 : 0;
        sbx_scene deux{};
        deux.width = lw; deux.height = lh; deux.materials = bloc.data(); deux.temperature = cote.data(); deux.seed = 3;
        sbx_world* monde = E->world_create(&deux, nullptr);
        const std::int64_t depart = chaleur(monde);
        E->step(monde, 2000);
        std::int16_t bord[2] = {};
        sbx_multiscale_read_temperature(monde, 62, 30, 2, 1, bord);
        VERIFIER(bord[0] < 700 && bord[1] > 300 && chaleur(monde) == depart, "limite de regions : %d et %d dixiemes", int(bord[0]), int(bord[1]));
        E->world_destroy(monde);
    }
    // Conduction seule dans un bloc de roche : la moitié chaude et la moitié
    // froide se rapprochent, puis un petit apport s'étale et tout se rendort.
    const int c = 30;
    const std::vector<std::uint8_t> roche(std::size_t(c) * c, ROCK);
    std::vector<std::int16_t> moitie(roche.size());
    for (int i = 0; i < c * c; ++i) moitie[std::size_t(i)] = i % c < c / 2 ? 1000 : 0;
    sbx_scene scene{};
    scene.width = c; scene.height = c; scene.materials = roche.data(); scene.temperature = moitie.data(); scene.seed = 3;
    sbx_world* monde = E->world_create(&scene, nullptr);
    std::int64_t depart = chaleur(monde);
    std::vector<std::int16_t> champ(roche.size());
    E->step(monde, 4000);
    sbx_multiscale_read_temperature(monde, 0, 0, c, c, champ.data());
    const int gauche = champ[std::size_t(15) * c + 2], droite = champ[std::size_t(15) * c + 27];
    std::printf("  bloc de roche apres 4000 pas : %.1f degres a gauche, %.1f a droite\n", gauche / 10.0, droite / 10.0);
    VERIFIER(gauche < 900 && droite > 100 && gauche > droite, "conduction : %d et %d dixiemes", gauche, droite);
    VERIFIER(chaleur(monde) == depart, "conduction : chaleur totale");
    E->world_destroy(monde);
    scene.temperature = nullptr;
    monde = E->world_create(&scene, nullptr);
    depart = chaleur(monde);
    sbx_multiscale_add_heat(monde, 15, 15, 100);
    sbx_multiscale_stats s{};
    E->step(monde, 8);
    sbx_multiscale_statistics(monde, &s);
    VERIFIER(s.heat_awake == 1, "apport : %lld regions en conduction", (long long)s.heat_awake);
    E->step(monde, 4000);
    sbx_multiscale_statistics(monde, &s);
    sbx_multiscale_read_temperature(monde, 0, 0, c, c, champ.data());
    VERIFIER(s.heat_awake == 0 && s.heat == depart + 100 * 256, "repos thermique : %lld regions, chaleur %lld", (long long)s.heat_awake, (long long)(s.heat - depart));
    VERIFIER(*std::max_element(champ.begin(), champ.end()) <= 201, "apport etale : maximum %d dixiemes", int(*std::max_element(champ.begin(), champ.end())));
    E->world_destroy(monde);
}

} // namespace

int main(int argc, char** argv) {
    E = sbx_multiscale_engine();
    if (!E || E->abi_version != SBX_ABI_VERSION) return 2;
    if (argc > 1 && !std::strcmp(argv[1], "--banc")) {
        banc();
        return 0;
    }
    essaiReference();
    essaiSommeilEtGel();
    essaiLointain();
    essaiZoneMobile();
    essaiBords();
    essaiNiveau();
    essaiPersonnages();
    essaiChaleur();
    std::printf(echecs ? "%d ECHEC(S)\n" : "tout passe\n", echecs);
    return echecs ? 1 : 0;
}
