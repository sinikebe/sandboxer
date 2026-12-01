/* Tests de validation du prototype. Retourne 0 si tout passe. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "sim.h"

typedef void (*fn_pas)(grille *, uint32_t, uint32_t);
static int echecs = 0;
#define VERIFIE(cond, ...) do { if (!(cond)) { echecs++; printf("  ÉCHEC : " __VA_ARGS__); printf("\n"); } } while (0)

/* Critère du besoin (issue #19) : récipient d'un pixel de large, un grain lâché au-dessus
 * de l'eau atteint le fond et la surface monte d'un pixel. */
static void test_conteneur(const char *nom, fn_pas pas, int colonne) {
    enum { W = 9, H = 20 };
    static uint8_t mem[TAILLE_GRILLE(W, H)];
    grille g; grille_vide(&g, W, H, mem);
    for (int y = 0; y < H; y++)
        for (int x = 0; x < W; x++)
            if (x != colonne || y == H - 1) *cellule(&g, x, y) = ROCHE;
    const int fond = H - 2, eau_haut = 12;          /* eau en y = 12..18 */
    for (int y = eau_haut; y <= fond; y++) *cellule(&g, colonne, y) = EAU;
    *cellule(&g, colonne, 2) = SABLE;               /* grain lâché au-dessus */
    int eau_avant = compter(&g, EAU);

    for (uint32_t p = 0; p < 200; p++) pas(&g, 7u, p);

    int eau_apres = compter(&g, EAU), surface = -1;
    for (int y = 0; y < H; y++) if (*cellule(&g, colonne, y) == EAU) { surface = y; break; }
    printf("conteneur 1 px (%s, colonne %d) : eau %d -> %d, surface y=%d -> %d, fond=%s\n",
           nom, colonne, eau_avant, eau_apres, eau_haut, surface,
           *cellule(&g, colonne, fond) == SABLE ? "sable" : "autre");
    VERIFIE(eau_avant == eau_apres, "nombre de pixels d'eau changé");
    VERIFIE(*cellule(&g, colonne, fond) == SABLE, "le grain n'est pas au fond");
    VERIFIE(surface == eau_haut - 1, "la surface n'est pas montée d'un pixel");
    for (int y = surface; y < fond; y++) VERIFIE(*cellule(&g, colonne, y) == EAU, "trou dans l'eau en y=%d", y);
    for (int y = 0; y < surface; y++) VERIFIE(*cellule(&g, colonne, y) == AIR, "pas d'air en y=%d", y);
}

/* Conservation et égalité pixel à pixel des variantes sur la scène active. */
static void test_variantes(int w, int h, int n) {
    size_t t = TAILLE_GRILLE(w, h);
    uint8_t *m0 = malloc(t), *m1 = malloc(t);
    grille ref, var;
    grille_vide(&ref, w, h, m0); scene_active(&ref, 1);
    int avant[4]; for (int m = 0; m < 4; m++) avant[m] = compter(&ref, (uint8_t)m);

    struct { const char *nom; fn_pas f; } v[] = {
        { "table", pas_table }, { "table+saut", pas_table_saut },
#ifdef _OPENMP
        { "table+saut+fils", pas_table_saut_mt },
#endif
    };
    for (uint32_t p = 0; p < (uint32_t)n; p++) pas_reference(&ref, 1, p);
    uint32_t e_ref = empreinte(&ref);
    for (int m = 0; m < 4; m++) VERIFIE(compter(&ref, (uint8_t)m) == avant[m], "matériau %d non conservé", m);
    printf("scène active %dx%d, %d pas : empreinte référence %08x, eau %d, sable %d (conservés)\n",
           w, h, n, e_ref, avant[EAU], avant[SABLE]);

    for (size_t i = 0; i < sizeof v / sizeof v[0]; i++) {
        grille_vide(&var, w, h, m1); scene_active(&var, 1);
        for (uint32_t p = 0; p < (uint32_t)n; p++) v[i].f(&var, 1, p);
        int identique = memcmp(m0, m1, t) == 0;
        printf("  %-16s identique à la référence : %s\n", v[i].nom, identique ? "oui" : "NON");
        VERIFIE(identique, "%s diffère de la référence", v[i].nom);
    }
    free(m0); free(m1);
}

int main(void) {
    construire_table();
    for (int col = 3; col <= 4; col++) {           /* colonne paire et impaire */
        test_conteneur("référence", pas_reference, col);
        test_conteneur("table", pas_table, col);
        test_conteneur("table+saut", pas_table_saut, col);
    }
    test_variantes(320, 180, 600);
    test_variantes(1920, 1080, 300);
    printf(echecs ? "%d échec(s)\n" : "tous les tests passent\n", echecs);
    return echecs != 0;
}
