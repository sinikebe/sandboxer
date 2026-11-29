/* Exportations WebAssembly du même cœur que la version native (sim.h). */
#include "sim.h"
#define EXPORTE __attribute__((visibility("default")))

enum { WMAX = 1920, HMAX = 1080 };
static uint8_t memoire[TAILLE_GRILLE(WMAX, HMAX)];
static grille g;
static uint32_t graine, pas_courant;

EXPORTE int initialiser(int w, int h, int scene, uint32_t gr) {
    if (w > WMAX || h > HMAX || w < 2 || h < 2) return 0;
    construire_table();
    grille_vide(&g, w, h, memoire);
    if (scene == 1) scene_active(&g, gr); else scene_demo(&g);
    graine = gr; pas_courant = 0;
    return 1;
}
/* variante : 0 référence, 1 table, 2 table + saut */
EXPORTE void avancer(int n, int variante) {
    for (int i = 0; i < n; i++, pas_courant++) {
        if (variante == 0) pas_reference(&g, graine, pas_courant);
        else if (variante == 1) pas_table(&g, graine, pas_courant);
        else pas_table_saut(&g, graine, pas_courant);
    }
}
EXPORTE uint8_t *adresse_grille(void) { return g.c; }
EXPORTE int largeur_ligne(void) { return g.ligne; }
EXPORTE int lignes(void) { return g.hp; }
EXPORTE uint8_t *adresse_table(void) { return TABLE; }
EXPORTE uint32_t empreinte_grille(void) { return empreinte(&g); }
EXPORTE int compter_materiau(int m) { return compter(&g, (uint8_t)m); }
