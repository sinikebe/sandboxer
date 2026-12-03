/* Tests du prototype LBM. Retourne 0 si tout passe. */
#include <stdio.h>
#include <string.h>
#include "lbm.h"

static int echecs = 0;
#define VERIFIE(cond, ...) do { if (!(cond)) { echecs++; printf("  ÉCHEC : " __VA_ARGS__); printf("\n"); } } while (0)

static long compte_eau(const uint8_t *c, int n) { long k = 0; for (int i = 0; i < n; i++) k += c[i] == 1; return k; }

/* Critère du besoin (issue #19) : récipient d'un pixel de large. */
static void test_conteneur(void) {
    enum { W = 9, H = 20, X = 4 };
    static uint8_t c[W * H];
    lbm s; lbm_init(&s, W, H, 5e-5f, 0.6f);
    const int fond = H - 1, eau_haut = 12;
    for (int y = eau_haut; y <= fond; y++) c[y * W + X] = 1;
    c[2 * W + X] = 2;
    lbm_charge(&s, c);
    for (int y = 0; y < H; y++) for (int x = 0; x < W; x++) if (x != X) s.t[idx(&s, x, y)] = ROCHE_L;
    int64_t m0 = lbm_masse(&s);
    lbm_matiere(&s, c); long e0 = compte_eau(c, W * H);
    for (int p = 0; p < 400; p++) lbm_pas(&s);
    lbm_matiere(&s, c);
    long e1 = compte_eau(c, W * H);
    int surface = -1; for (int y = 0; y < H; y++) if (c[y * W + X] == 1) { surface = y; break; }
    printf("conteneur 1 px : eau visible %ld -> %ld, masse %s, surface y=%d -> %d, fond=%s\n", e0, e1,
           lbm_masse(&s) == m0 ? "identique" : "CHANGÉE", eau_haut, surface, c[fond * W + X] == 2 ? "sable" : "autre");
    VERIFIE(e0 == e1, "nombre de pixels d'eau changé");
    VERIFIE(lbm_masse(&s) == m0, "masse changée");
    VERIFIE(c[fond * W + X] == 2, "le grain n'est pas au fond");
    VERIFIE(surface == eau_haut - 1, "la surface n'est pas montée d'un pixel");
    lbm_libere(&s);
}

/* Rupture de barrage : la masse reste exacte et l'eau se met à niveau. */
static void test_barrage(int w, int h, int pas) {
    uint8_t *c = calloc(w * h, 1);
    for (int y = h / 4; y < h; y++) for (int x = 0; x < w / 4; x++) c[y * w + x] = 1;
    lbm s; lbm_init(&s, w, h, 2e-4f, 0.6f);
    lbm_charge(&s, c);
    int64_t m0 = lbm_masse(&s);
    for (int p = 1; p <= pas; p++) {
        lbm_pas(&s);
        if (p % (pas / 5) == 0) {
            lbm_matiere(&s, c);
            int hmin = h, hmax = 0;
            for (int x = 0; x < w; x++) {
                int top = h;
                for (int y = 0; y < h; y++) if (c[y * w + x] == 1) { top = y; break; }
                if (top < hmin) hmin = top;
                if (top > hmax) hmax = top;
            }
            printf("barrage %dx%d pas %5d : masse %+lld, gaz sans masse %d, eau visible %ld, surface y %d..%d, interface %ld, conversions %ld\n",
                   w, h, p, (long long)(lbm_masse(&s) - m0), lbm_gaz_sans_masse(&s), compte_eau(c, w * h), hmin, hmax,
                   lbm_compte(&s, INTERF), s.conv_pas);
        }
    }
    VERIFIE(lbm_masse(&s) == m0, "masse changée");
    VERIFIE(lbm_gaz_sans_masse(&s), "du gaz porte de la masse");
    lbm_libere(&s); free(c);
}

/* Deux bassins séparés par un mur de roche sur toute la hauteur, un jet de
 * sable dans chacun : l'eau soulevée par un jet ne doit pas passer dans
 * l'autre bassin (revue de la pull request 54). */
static void test_deux_bassins(void) {
    enum { W = 80, H = 88, MUR = 39 };
    static uint8_t c[W * H];
    memset(c, 0, sizeof c);
    for (int y = H / 2; y < H; y++) for (int x = 0; x < W; x++) if (x != MUR && x != MUR + 1) c[y * W + x] = 1;
    lbm s; lbm_init(&s, W, H, 0.054f / H, 2.0f);
    lbm_charge(&s, c);
    for (int y = 0; y < H; y++) for (int x = MUR; x <= MUR + 1; x++) s.t[idx(&s, x, y)] = ROCHE_L;
    int64_t g0 = 0, d0 = 0, ecart = 0; int pas_ecart = -1;
    for (int p = 0; p <= 400; p++) {
        int64_t g = 0, d = 0;
        for (int y = 0; y < H; y++) for (int x = 0; x < W; x++) *(x < MUR ? &g : &d) += s.m[idx(&s, x, y)];
        if (!p) { g0 = g; d0 = d; }
        if (d != d0 && pas_ecart < 0) { pas_ecart = p; ecart = d - d0; }
        if (p == 400) break;
        lbm_depose_sable(&s, 20, 2); lbm_depose_sable(&s, 60, 2);
        for (int k = 0; k < 4; k++) lbm_pas_eau(&s);
        lbm_pas_sable(&s);
        (void)g0;
    }
    printf("deux bassins : masse du bassin droit %s", pas_ecart < 0 ? "identique\n" : "CHANGÉE");
    if (pas_ecart >= 0) printf(" de %+lld au pas %d\n", (long long)ecart, pas_ecart);
    VERIFIE(pas_ecart < 0, "de l'eau a changé de bassin à travers le mur");
    lbm_libere(&s);
}

/* Deux bassins étanches superposés : une cloison en escalier fait qu'ils
 * occupent en partie les mêmes colonnes. Un pinceau de sable dans chacun ;
 * la masse de chaque bassin est vérifiée à chaque pas (seconde relecture de
 * la pull request 54). */
static void test_bassins_superposes(void) {
    enum { W = 80, H = 88, PAS = 400 };
    static uint8_t c[W * H];
    #define SOL(x) ((x) < 40 ? 24 : 76)
    for (int y = 0; y < H; y++)
        for (int x = 0; x < W; x++) {
            int roche = y == SOL(x) || (39 <= x && x <= 40 && 24 <= y && y <= 76);
            int eau = y < SOL(x) ? y >= (x <= 40 ? 12 : 54) : y >= 33;
            c[y * W + x] = roche ? 3 : eau ? 1 : 0;
        }
    lbm s; lbm_init(&s, W, H, 0.054f / H, 2.0f);
    lbm_charge(&s, c);
    s.sel_graine = hash_ca(1u);
    int64_t h0 = 0, ecart = 0; int pas_ecart = -1;
    for (int p = 0; p <= PAS; p++) {
        int64_t haut = 0;
        for (int y = 0; y < H; y++) for (int x = 0; x < W; x++) if (y < SOL(x)) haut += s.m[idx(&s, x, y)];
        if (!p) h0 = haut;
        if (haut != h0 && pas_ecart < 0) { pas_ecart = p; ecart = haut - h0; }
        if (p == PAS) break;
        for (int k = 0; k < 2; k++)
            for (int dy = -2; dy <= 2; dy++) for (int dx = -2; dx <= 2; dx++)
                if (dx * dx + dy * dy <= 4) lbm_depose_sable(&s, 8 + dx, (k ? 28 : 5) + dy);
        for (int k = 0; k < 4; k++) lbm_pas_eau(&s);
        lbm_pas_sable(&s);
    }
    #undef SOL
    printf("bassins superposés : masse du bassin du haut %s", pas_ecart < 0 ? "identique\n" : "CHANGÉE");
    if (pas_ecart >= 0) printf(" de %+lld au pas %d\n", (long long)ecart, pas_ecart);
    VERIFIE(pas_ecart < 0, "de l'eau a changé de bassin à travers la cloison");
    lbm_libere(&s);
}

/* Deux bassins à ciel ouvert séparés par un relief de roche sec, et un bloc
 * d'eau qui tombe dans chacun avec un grain de sable dedans : la masse de
 * chaque moitié est vérifiée à chaque pas (troisième relecture de la pull
 * request 54). */
static void test_bassins_ouverts(void) {
    enum { W = 100, H = 64, PAS = 200 };
    static uint8_t c[W * H];
    for (int y = 0; y < H; y++)
        for (int x = 0; x < W; x++) {
            int roche = 32 <= x && x <= 67 && y >= 27;
            int eau = y >= 38 || (6 <= y && y <= 17 && ((20 <= x && x <= 35) || (74 <= x && x <= 89)));
            c[y * W + x] = roche ? 3 : eau ? 1 : 0;
        }
    c[10 * W + 22] = 2; c[10 * W + 76] = 2;
    lbm s; lbm_init(&s, W, H, 0.054f / H, 2.0f);
    lbm_charge(&s, c);
    s.sel_graine = hash_ca(1u);
    int64_t g0 = 0, ecart = 0; int pas_ecart = -1, sec = 1;
    for (int p = 0; p <= PAS; p++) {
        int64_t g = 0;
        for (int y = 0; y < H; y++) for (int x = 0; x < W / 2; x++) g += s.m[idx(&s, x, y)];
        for (int y = 0; y < H; y++) for (int x = 42; x <= 57; x++) sec &= s.m[idx(&s, x, y)] == 0;
        if (!p) g0 = g;
        if (g != g0 && pas_ecart < 0) { pas_ecart = p; ecart = g - g0; }
        if (p == PAS || !sec) break;
        for (int k = 0; k < 4; k++) lbm_pas_eau(&s);
        lbm_pas_sable(&s);
    }
    printf("bassins ouverts : masse de la moitié gauche %s", pas_ecart < 0 ? "identique" : "CHANGÉE");
    if (pas_ecart >= 0) printf(" de %+lld au pas %d", (long long)ecart, pas_ecart);
    printf(", relief %s\n", sec ? "sec" : "mouillé");
    VERIFIE(pas_ecart < 0 || !sec, "de l'eau a changé de bassin par-dessus un relief sec");
    lbm_libere(&s);
}

/* Un grain déposé au-dessus d'une eau qui dort doit tomber, quelle que soit
 * la phase des blocs au moment du dépôt (revue de la pull request 54). */
static void test_grain_eau_dormante(void) {
    enum { W = 40, H = 180 };
    static uint8_t c[W * H];
    for (int decalage = 0; decalage < 2; decalage++) {
        memset(c, 0, sizeof c);
        for (int y = 130; y < H; y++) for (int x = 0; x < W; x++) c[y * W + x] = 1;
        lbm s; lbm_init(&s, W, H, 0.054f / H, 2.0f);
        lbm_charge(&s, c);
        int p = 0;
        for (; p < 5000 + decalage || !s.dort; p++) {
            if (p > 20000) break;
            for (int k = 0; k < 4; k++) lbm_pas_eau(&s);
            lbm_pas_sable(&s);
        }
        VERIFIE(s.dort, "l'eau ne s'est pas endormie");
        VERIFIE(lbm_depose_sable(&s, 20, 127), "dépôt refusé");
        for (int q = 0; q < 10; q++) {
            for (int k = 0; k < 4; k++) lbm_pas_eau(&s);
            lbm_pas_sable(&s);
        }
        int reste = s.t[idx(&s, 20, 127)] == SABLE_L;
        printf("grain sur eau dormante (dépôt au pas %d) : %s\n", p, reste ? "RESTÉ EN L'AIR" : "tombé");
        VERIFIE(!reste, "le grain est resté en l'air");
        lbm_libere(&s);
    }
}

int main(void) {
    test_conteneur();
    test_deux_bassins();
    test_bassins_superposes();
    test_bassins_ouverts();
    test_grain_eau_dormante();
    test_barrage(200, 100, 5000);
    printf(echecs ? "%d échec(s)\n" : "tous les tests passent\n", echecs);
    return echecs != 0;
}
