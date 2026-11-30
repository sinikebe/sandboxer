/* Mesure au lancement (bouton « Mesurer ») : mêmes conditions que la version
 * Windows pour le Margolus (1920 × 1080, scène active, 300 pas, graine 1) et
 * validation de l'empreinte contre la référence C du PC. */
#include <stdio.h>
#include "moteurs.h"

static const uint32_t EMPREINTE_PC = 0x7be7c4a1u;   /* ../../claude/windows : scène active, 300 pas */

typedef int (*fn_creer)(int, int, int);
typedef void (*fn_avancer)(int);

static double chrono(fn_creer c, fn_avancer a, void (*d)(void), int w, int h, int pas, uint32_t *e) {
    if (!c(w, h, SCENE_ACTIVE)) return -1;
    double t0 = horloge();
    a(pas);
    double t = (horloge() - t0) * 1e3 / pas;
    if (e) *e = margolus_empreinte();
    d();
    return t;
}

int mesurer(char *sortie, int taille, int fils) {
    uint32_t e1 = 0, en = 0;
    pool_fixer(1);
    double m1 = chrono(margolus_creer, margolus_avancer, margolus_detruire, 1920, 1080, 300, &e1);
    pool_fixer(fils);
    double mn = chrono(margolus_creer, margolus_avancer, margolus_detruire, 1920, 1080, 300, &en);
    double p = chrono(pression_creer, pression_avancer, pression_detruire, 1920, 1080, 300, 0);
    double l = chrono(lbm_creer, lbm_avancer, lbm_detruire, 480, 270, 300, 0);
    return snprintf(sortie, (size_t)taille,
        "Mesure (scène active, 300 pas, ms/pas)\n"
        "Margolus 1920×1080 : %.3f (1 fil), %.3f (%d fils)\n"
        "Empreinte : %08x / %08x, référence PC %08x : %s\n"
        "Pression 1920×1080, %d fils : %.3f\n"
        "LBM 480×270 : %.3f%s",
        m1, mn, fils, e1, en, EMPREINTE_PC, e1 == EMPREINTE_PC && en == EMPREINTE_PC ? "identique" : "DIFFÉRENTE",
        fils, p, l,
#ifdef _OPENMP
        " (OpenMP)"
#else
        " (1 fil, construit sans OpenMP)"
#endif
    );
}
