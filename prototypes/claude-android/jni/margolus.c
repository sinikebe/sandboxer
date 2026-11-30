/* Moteur 1 : Margolus pur (prototype ../../claude). */
#include <stdlib.h>
#include "scenes.h"

static grille G;
static uint8_t *memoire;
static uint32_t pas;

int margolus_creer(int w, int h, int scene) {
    margolus_detruire();
    construire_table();
    memoire = (uint8_t *)malloc((size_t)TAILLE_GRILLE(w, h));
    if (!memoire) return 0;
    grille_vide(&G, w, h, memoire);
    scene_remplir(&G, scene);
    pas = 0;
    return 1;
}
void margolus_detruire(void) { free(memoire); memoire = 0; }
void margolus_avancer(int n) {
    for (int i = 0; i < n; i++) pas_margolus(&G, 1, pas++);
}
void margolus_peindre(int x, int y, int r, int m) { grille_peindre(&G, x, y, r, m); }
void margolus_couleurs(uint32_t *px) { grille_couleurs(&G, px); }
uint32_t margolus_empreinte(void) { return empreinte(&G); }
