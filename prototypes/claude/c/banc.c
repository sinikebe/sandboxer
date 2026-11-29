#define _POSIX_C_SOURCE 199309L
/* Banc de mesure sans rendu : temps par pas de chaque variante CPU.
 * Usage : ./banc [pas=500] [répétitions=5] [largeur=1920] [hauteur=1080] */
#include <stdio.h>
#include <stdlib.h>
#include <time.h>
#include "sim.h"
#ifdef _OPENMP
#include <omp.h>
#endif

typedef void (*fn_pas)(grille *, uint32_t, uint32_t);

static double maintenant(void) {
    struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t);
    return t.tv_sec + t.tv_nsec * 1e-9;
}
static int cmp(const void *a, const void *b) {
    double x = *(const double *)a, y = *(const double *)b; return (x > y) - (x < y);
}

int main(int argc, char **argv) {
    int n = argc > 1 ? atoi(argv[1]) : 500, rep = argc > 2 ? atoi(argv[2]) : 5;
    int w = argc > 3 ? atoi(argv[3]) : 1920, h = argc > 4 ? atoi(argv[4]) : 1080;
    construire_table();
    uint8_t *mem = malloc(TAILLE_GRILLE(w, h));
    struct { const char *nom; fn_pas f; } v[] = {
        { "référence", pas_reference }, { "table", pas_table }, { "table+saut", pas_table_saut },
#ifdef _OPENMP
        { "table+saut+fils", pas_table_saut_mt },
#endif
    };
    const char *scenes[] = { "demo", "active" };
#ifdef _OPENMP
    printf("fils OpenMP : %d\n", omp_get_max_threads());
#endif
    printf("monde %dx%d, %d pas par mesure, %d mesures (médiane, min-max en ms/pas)\n", w, h, n, rep);
    for (int s = 0; s < 2; s++)
        for (size_t i = 0; i < sizeof v / sizeof v[0]; i++) {
            double t[64];
            for (int r = 0; r < rep && r < 64; r++) {
                grille g; grille_vide(&g, w, h, mem);
                if (s) scene_active(&g, 1); else scene_demo(&g);
                double t0 = maintenant();
                for (uint32_t p = 0; p < (uint32_t)n; p++) v[i].f(&g, 1, p);
                t[r] = (maintenant() - t0) * 1e3 / n;
            }
            qsort(t, rep, sizeof t[0], cmp);
            printf("%-7s %-16s %7.3f ms/pas  (%.3f-%.3f)  %6.0f pas/s\n", scenes[s], v[i].nom,
                   t[rep / 2], t[0], t[rep - 1], 1e3 / t[rep / 2]);
        }
    free(mem);
    return 0;
}
