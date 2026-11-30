#define _POSIX_C_SOURCE 199309L
/* Banc de la passe de pression : coût par passe, sans rendu.
 * Usage : ./banc [pas=2000] [période=1] [fils=1] */
#include <stdio.h>
#include <time.h>
#include "pression.h"

static double maintenant(void) {
    struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t);
    return t.tv_sec + t.tv_nsec * 1e-9;
}

static void barrage(grille *g) {
    for (int y = 0; y < g->h; y++)
        for (int x = 0; x < g->w; x++)
            *cellule(g, x, y) = y >= g->h - 80 ? SABLE : (x < 400 && y >= g->h - 780) ? EAU : AIR;
}

int main(int argc, char **argv) {
    int n = argc > 1 ? atoi(argv[1]) : 2000, k = argc > 2 ? atoi(argv[2]) : 1, fils = argc > 3 ? atoi(argv[3]) : 1;
    enum { W = 1920, H = 1080 };
    construire_table();
    uint8_t *mem = malloc(TAILLE_GRILLE(W, H));
    const char *noms[3] = { "demo", "active", "barrage" };
    printf("monde %dx%d, %d pas, une passe tous les %d pas, %d fils (ms par passe, moyenne)\n", W, H, n, k, fils);
    for (int s = 0; s < 3; s++) {
        grille g; grille_vide(&g, W, H, mem);
        if (s == 0) scene_demo(&g); else if (s == 1) scene_active(&g, 1); else barrage(&g);
        pression p; pression_init(&p, &g, k, 8, fils);
        double tm = 0, tr = 0, tp = 0; long nseg = 0, ncand = 0, dep = 0; int passes = 0;
        for (uint32_t i = 0; i < (uint32_t)n; i++) {
            double a = maintenant();
            pas_table_saut(&g, 1, i);
            double b = maintenant(); tm += b - a;
            if (i % (uint32_t)k) continue;
            pression_releve(&p, &g);        /* chronométrée à part (ne modifie pas la grille) */
            double c = maintenant(); tr += c - b;
            dep += pas_pression(&p, &g, 1, i);
            tp += maintenant() - c;
            nseg += p.nseg; ncand += p.nsrc + p.ndst; passes++;
        }
        printf("%-8s Margolus %.3f ms/pas | passe %.3f ms (dont relevé %.3f) = %.3f ms/pas"
               " | %ld segments, %ld candidats gardés par passe, %ld déplacés\n",
               noms[s], tm * 1e3 / n, tp * 1e3 / passes, tr * 1e3 / passes, tp * 1e3 / n,
               nseg / passes, ncand / passes, dep);
        pression_libere(&p);
    }
    free(mem);
    return 0;
}
