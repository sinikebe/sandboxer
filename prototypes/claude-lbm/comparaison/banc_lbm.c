#define _POSIX_C_SOURCE 199309L
/* Banc LBM sur les scènes communes (fichiers .raw écrits par scenes.cpp).
 * Mêmes indicateurs que prototypes/claude/comparaison/croise.cpp.
 * Usage : ./banc_lbm scene.raw g tau jalon1 jalon2 ...  (OMP_NUM_THREADS pour les fils) */
#include <stdio.h>
#include <time.h>
#include "../lbm.h"
#ifdef _OPENMP
#include <omp.h>
#endif
enum { W = 1920, H = 1080 };

static double maintenant(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec * 1e3 + t.tv_nsec * 1e-6; }
static double hauteur_eau(const uint8_t *c) { double s = 0; long n = 0; for (int y = 0; y < H; y++) for (int x = 0; x < W; x++) if (c[y * W + x] == 1) { s += H - 1 - y; n++; } return n ? s / n : 0; }
static double rugosite(const uint8_t *c) {
    static int top[W];
    for (int x = 0; x < W; x++) { top[x] = -1; for (int y = 1; y < H; y++) if (c[y * W + x] == 1 && c[(y - 1) * W + x] == 0) { top[x] = y; break; } }
    long n = 0; double s = 0; for (int x = 1; x < W; x++) if (top[x] >= 0 && top[x - 1] >= 0) { s += abs(top[x] - top[x - 1]); n++; }
    return n ? s / n : 0;
}
static void ppm(const char *f, const uint8_t *c) {
    static const uint8_t k[3][3] = {{219, 232, 240}, {41, 107, 184}, {217, 176, 102}};
    FILE *o = fopen(f, "wb"); fprintf(o, "P6 %d %d 255\n", W, H);
    for (int i = 0; i < W * H; i++) fwrite(k[c[i]], 1, 3, o);
    fclose(o);
}
static long compte(const uint8_t *c, uint8_t v) { long k = 0; for (int i = 0; i < W * H; i++) k += c[i] == v; return k; }

int main(int argc, char **argv) {
    if (argc < 5) { fprintf(stderr, "usage : %s scene.raw g tau jalons...\n", argv[0]); return 1; }
    static uint8_t c[W * H];
    FILE *in = fopen(argv[1], "rb"); if (!in || fread(c, 1, W * H, in) != W * H) { perror(argv[1]); return 1; } fclose(in);
    float g = atof(argv[2]), tau = atof(argv[3]);
    long eau0 = compte(c, 1), sable0 = compte(c, 2);
    double h0 = hauteur_eau(c);
    lbm s; lbm_init(&s, W, H, g, tau); lbm_charge(&s, c);
    int64_t m0 = lbm_masse(&s);
    int fils = 1;
#ifdef _OPENMP
    fils = omp_get_max_threads();
#endif
    printf("%s : g=%g tau=%g fils=%d, eau %ld px (h=%.1f), sable %ld px, masse %lld\n", argv[1], g, tau, fils, eau0, h0, sable0, (long long)m0);
    double t = 0; int fait = 0;
    for (int a = 4; a < argc; a++) {
        int j = atoi(argv[a]);
        double t0 = maintenant();
        for (int p = fait; p < j; p++) lbm_pas(&s);
        t += maintenant() - t0; fait = j;
        lbm_matiere(&s, c);
        printf("  après %6d pas : %.3f ms/pas cumulé | eau h=%.1f rug=%.2f | eau visible %ld (%+ld) | sable %+ld | masse %+lld | interface %ld\n",
               j, t / j, hauteur_eau(c), rugosite(c), compte(c, 1), compte(c, 1) - eau0, compte(c, 2) - sable0,
               (long long)(lbm_masse(&s) - m0), lbm_compte(&s, INTERF));
        fflush(stdout);
    }
    char f[256]; const char *b = strrchr(argv[1], '/'); b = b ? b + 1 : argv[1];
    snprintf(f, sizeof f, "%.*s_lbm_%d.ppm", (int)(strcspn(b, ".")), b, fait); ppm(f, c);
    return 0;
}
