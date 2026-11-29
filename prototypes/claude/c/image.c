/* Écrit l'état de la scène après N pas en image PPM, pour regarder le résultat.
 * Usage : ./image scène(0 besoin, 1 active) pas sortie.ppm */
#include <stdio.h>
#include <stdlib.h>
#include "sim.h"
int main(int argc, char **argv) {
    if (argc < 4) { fprintf(stderr, "usage : %s scène pas sortie.ppm\n", argv[0]); return 1; }
    enum { W = 1920, H = 1080 };
    static uint8_t mem[TAILLE_GRILLE(W, H)];
    static const uint8_t couleur[4][3] = { {219,232,240}, {41,107,184}, {217,176,102}, {59,54,48} };
    construire_table();
    grille g; grille_vide(&g, W, H, mem);
    if (atoi(argv[1])) scene_active(&g, 1); else scene_demo(&g);
    int n = atoi(argv[2]);
    for (uint32_t p = 0; p < (uint32_t)n; p++) pas_table_saut(&g, 1, p);
    FILE *f = fopen(argv[3], "wb"); if (!f) return 1;
    fprintf(f, "P6 %d %d 255\n", W, H);
    for (int y = 0; y < H; y++) for (int x = 0; x < W; x++) fwrite(couleur[*cellule(&g, x, y)], 1, 3, f);
    fclose(f);
    printf("eau %d, sable %d\n", compter(&g, EAU), compter(&g, SABLE));
    return 0;
}
