/* Rupture de barrage : écrit des images PPM de l'état visible.
 * Usage : ./barrage largeur hauteur pas g tau [images=5] */
#include <stdio.h>
#include "lbm.h"

static void ppm(const char *f, const uint8_t *c, int w, int h) {
    static const uint8_t k[3][3] = {{219, 232, 240}, {41, 107, 184}, {217, 176, 102}};
    FILE *o = fopen(f, "wb");
    fprintf(o, "P6 %d %d 255\n", w, h);
    for (int i = 0; i < w * h; i++) fwrite(k[c[i]], 1, 3, o);
    fclose(o);
}

int main(int argc, char **argv) {
    int w = argc > 1 ? atoi(argv[1]) : 400, h = argc > 2 ? atoi(argv[2]) : 200, pas = argc > 3 ? atoi(argv[3]) : 20000;
    float g = argc > 4 ? atof(argv[4]) : 1e-4f, tau = argc > 5 ? atof(argv[5]) : 0.6f;
    int ni = argc > 6 ? atoi(argv[6]) : 5;
    uint8_t *c = calloc(w * h, 1);
    for (int y = h / 4; y < h; y++) for (int x = 0; x < w / 4; x++) c[y * w + x] = 1;
    for (int y = h * 7 / 8; y < h; y++) for (int x = w / 2; x < w; x++) c[y * w + x] = 2;   /* marche de sable */
    lbm s; lbm_init(&s, w, h, g, tau);
    lbm_charge(&s, c);
    int64_t m0 = lbm_masse(&s);
    for (int p = 1; p <= pas; p++) {
        lbm_pas(&s);
        if (p % (pas / ni) == 0) {
            lbm_matiere(&s, c);
            long e = 0; for (int i = 0; i < w * h; i++) e += c[i] == 1;
            int hmin = h, hmax = 0;
            for (int x = 0; x < w / 2; x++) {
                int top = h; for (int y = 0; y < h; y++) if (c[y * w + x] == 1) { top = y; break; }
                if (top < hmin) hmin = top;
                if (top > hmax) hmax = top;
            }
            printf("pas %6d : masse %+lld, eau visible %ld, surface (moitié gauche) y %d..%d\n", p,
                   (long long)(lbm_masse(&s) - m0), e, hmin, hmax);
            char f[64]; snprintf(f, sizeof f, "barrage_%d.ppm", p); ppm(f, c, w, h);
        }
    }
    return 0;
}
