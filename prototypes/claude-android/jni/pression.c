/* Moteur 2 : Margolus + passe de pression (prototype ../../claude-pression).
 * Une passe tous les PERIODE pas, comme le réglage retenu dans son README. */
#include "../../claude-pression/c/pression.h"
#include "scenes.h"

enum { PERIODE = 4, DEBIT_DIV = 8 };
static grille G;
static uint8_t *memoire;
static pression P;
static int pret;
static uint32_t pas;

int pression_creer(int w, int h, int scene) {
    pression_detruire();
    construire_table();
    memoire = (uint8_t *)malloc((size_t)TAILLE_GRILLE(w, h));
    if (!memoire) return 0;
    grille_vide(&G, w, h, memoire);
    scene_remplir(&G, scene);
    pression_init(&P, &G, PERIODE, DEBIT_DIV, pool_nombre());
    pret = 1; pas = 0;
    return 1;
}
void pression_detruire(void) {
    if (pret) pression_libere(&P);
    pret = 0;
    free(memoire); memoire = 0;
}
void pression_avancer(int n) {
    for (int i = 0; i < n; i++, pas++) {
        pas_margolus(&G, 1, pas);
        if (pas % PERIODE == 0) pas_pression(&P, &G, 1, pas);
    }
}
void pression_peindre(int x, int y, int r, int m) { grille_peindre(&G, x, y, r, m); }
void pression_couleurs(uint32_t *px) { grille_couleurs(&G, px); }
