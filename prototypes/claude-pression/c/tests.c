/* Tests du prototype Margolus + pression. Retourne 0 si tout passe. */
#include <stdio.h>
#include "pression.h"

static int echecs = 0;
#define VERIFIE(cond, ...) do { if (!(cond)) { echecs++; printf("  ÉCHEC : " __VA_ARGS__); printf("\n"); } } while (0)

/* Margolus + une passe de pression tous les k pas. */
static void avance(grille *g, pression *p, int k, uint32_t debut, uint32_t n) {
    for (uint32_t s = debut; s < debut + n; s++) {
        pas_table_saut(g, 1, s);
        if (k && s % (uint32_t)k == 0) pas_pression(p, g, 1, s);
    }
}

static int surface(grille *g, int x) {
    for (int y = 0; y < g->h; y++) if (*cellule(g, x, y) == EAU) return y;
    return -1;
}

/* Critère du besoin (issue #19) (récipient d'un pixel de large), avec la passe à chaque pas. */
static void test_conteneur(int colonne) {
    enum { W = 9, H = 20 };
    static uint8_t mem[TAILLE_GRILLE(W, H)];
    grille g; grille_vide(&g, W, H, mem);
    for (int y = 0; y < H; y++)
        for (int x = 0; x < W; x++)
            if (x != colonne || y == H - 1) *cellule(&g, x, y) = ROCHE;
    for (int y = 12; y <= H - 2; y++) *cellule(&g, colonne, y) = EAU;
    *cellule(&g, colonne, 2) = SABLE;
    pression p; pression_init(&p, &g, 1, 8, 1);
    int avant = compter(&g, EAU);
    avance(&g, &p, 1, 0, 200);
    int s = surface(&g, colonne);
    printf("conteneur 1 px colonne %d : eau %d -> %d, surface 12 -> %d, fond %s\n", colonne, avant,
           compter(&g, EAU), s, *cellule(&g, colonne, H - 2) == SABLE ? "sable" : "autre");
    VERIFIE(avant == compter(&g, EAU), "eau non conservée");
    VERIFIE(s == 11, "la surface n'est pas montée d'un pixel");
    VERIFIE(*cellule(&g, colonne, H - 2) == SABLE, "le grain n'est pas au fond");
    pression_libere(&p);
}

/* Vases communicants : tube en U de roche, une branche pleine, l'autre vide.
 * Sans pression l'eau ne remonte jamais dans la branche vide. */
static void test_tube_en_u(int k) {
    enum { W = 40, H = 60 };
    static uint8_t mem[TAILLE_GRILLE(W, H)];
    grille g; grille_vide(&g, W, H, mem);
    for (int y = 0; y < H; y++)
        for (int x = 0; x < W; x++) {
            int branche_g = x >= 5 && x < 12, branche_d = x >= 28 && x < 35, fond = y >= 48 && y < 55 && x >= 5 && x < 35;
            if (!(branche_g || branche_d || fond) || y >= 55 || y < 2) *cellule(&g, x, y) = ROCHE;
        }
    for (int y = 2; y < 55; y++) for (int x = 5; x < 12; x++) *cellule(&g, x, y) = EAU;
    for (int y = 48; y < 55; y++) for (int x = 5; x < 35; x++) *cellule(&g, x, y) = EAU;
    for (int x = 5; x < 12; x++) *cellule(&g, x, 2) = AIR;   /* un peu d'air en haut à gauche */
    pression p; pression_init(&p, &g, k, 8, 1);
    int avant = compter(&g, EAU);
    avance(&g, &p, k, 0, 4000);
    int sg = surface(&g, 8), sd = surface(&g, 31);
    printf("tube en U (pression tous les %d pas) : surfaces gauche y=%d, droite y=%d, eau %d -> %d\n",
           k, sg, sd, avant, compter(&g, EAU));
    VERIFIE(avant == compter(&g, EAU), "eau non conservée");
    VERIFIE(sg >= 0 && sd >= 0 && abs(sg - sd) <= 1, "les deux branches ne sont pas au même niveau");
    pression_libere(&p);
}

/* Conservation, déterminisme et indépendance au nombre de fils, scène active. */
static void test_active(int w, int h, int n, int k, int fils) {
    size_t t = TAILLE_GRILLE(w, h);
    uint8_t *m0 = malloc(t), *m1 = malloc(t);
    grille a, b; pression p1, pn;
    grille_vide(&a, w, h, m0); scene_active(&a, 1);
    grille_vide(&b, w, h, m1); scene_active(&b, 1);
    pression_init(&p1, &a, k, 8, 1);
    pression_init(&pn, &b, k, 8, fils);
    int av[4]; for (int m = 0; m < 4; m++) av[m] = compter(&a, (uint8_t)m);
    avance(&a, &p1, k, 0, (uint32_t)n);
    avance(&b, &pn, k, 0, (uint32_t)n);
    int ok = 1; for (int m = 0; m < 4; m++) ok &= compter(&a, (uint8_t)m) == av[m];
    printf("scène active %dx%d, %d pas, pression tous les %d pas : empreinte %08x, matériaux %s, %d bandes %s\n",
           w, h, n, k, empreinte(&a), ok ? "conservés" : "NON CONSERVÉS", fils,
           memcmp(m0, m1, t) == 0 ? "identique à 1 bande" : "DIFFÉRENT de 1 bande");
    VERIFIE(ok, "matériaux non conservés");
    VERIFIE(memcmp(m0, m1, t) == 0, "le résultat dépend du nombre de bandes");
    pression_libere(&p1); pression_libere(&pn); free(m0); free(m1);
}

int main(void) {
    construire_table();
    test_conteneur(3); test_conteneur(4);
    test_tube_en_u(1); test_tube_en_u(4);
    test_active(320, 180, 2000, 1, 1);
    test_active(320, 180, 2000, 1, 7);
    test_active(1920, 1080, 1000, 1, 4);
    test_active(1920, 1080, 1000, 4, 16);
    printf(echecs ? "%d échec(s)\n" : "tous les tests passent\n", echecs);
    return echecs != 0;
}
