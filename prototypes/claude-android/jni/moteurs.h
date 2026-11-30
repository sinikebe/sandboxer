/* Interface commune aux trois moteurs du prototype Android.
 * Chaque moteur reprend le cœur C de son prototype PC sans le modifier :
 *   margolus.c -> ../../claude/c/sim.h
 *   pression.c -> ../../claude-pression/c/pression.h
 *   lbm.c      -> ../../claude-lbm/lbm.h
 * Matériaux du pinceau : 0 air, 1 eau, 2 sable, 3 roche (ceux de sim.h). */
#ifndef MOTEURS_H
#define MOTEURS_H
#include <stdint.h>

enum { MOTEUR_MARGOLUS = 0, MOTEUR_PRESSION = 1, MOTEUR_LBM = 2, NB_MOTEURS = 3 };
enum { SCENE_BESOIN = 0, SCENE_ACTIVE = 1, SCENE_BARRAGE = 2, NB_SCENES = 3 };

/* Couleurs RGBA en mémoire (ordre attendu par Bitmap.copyPixelsFromBuffer). */
#define RGBA(r, g, b) (0xff000000u | ((uint32_t)(b) << 16) | ((uint32_t)(g) << 8) | (uint32_t)(r))
static const uint32_t COULEURS[4] = {
    RGBA(219, 232, 240), RGBA(41, 107, 184), RGBA(217, 176, 102), RGBA(90, 84, 80)
};

/* Fils de calcul (pool.c) : exécute f(id, n) sur n fils, id = 0..n-1, puis attend. */
void pool_fixer(int n);
int pool_nombre(void);
void pool_executer(void (*f)(int id, int n, void *arg), void *arg);

double horloge(void);

/* Margolus pur */
int margolus_creer(int w, int h, int scene);
void margolus_detruire(void);
void margolus_avancer(int n);
void margolus_peindre(int x, int y, int r, int m);
void margolus_couleurs(uint32_t *px);
uint32_t margolus_empreinte(void);

/* Margolus + passe de pression */
int pression_creer(int w, int h, int scene);
void pression_detruire(void);
void pression_avancer(int n);
void pression_peindre(int x, int y, int r, int m);
void pression_couleurs(uint32_t *px);

/* LBM à surface libre + sable en pixels */
int lbm_creer(int w, int h, int scene);
void lbm_detruire(void);
void lbm_avancer(int n);
void lbm_peindre(int x, int y, int r, int m);   /* sable seulement, dans l'air */
void lbm_couleurs(uint32_t *px);
long long lbm_masse_eau(void);

#endif
