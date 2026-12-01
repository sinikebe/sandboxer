/* Tests du prototype LBM. Retourne 0 si tout passe. */
#include <stdio.h>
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

int main(void) {
    test_conteneur();
    test_barrage(200, 100, 5000);
    printf(echecs ? "%d échec(s)\n" : "tous les tests passent\n", echecs);
    return echecs != 0;
}
