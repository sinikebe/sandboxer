/* Moteur Claude Margolus : blocs de Margolus 2 × 2, table de transitions et
 * saut des blocs inertes (prototype prototypes/claude, version CPU). */
#include "grille_claude.h"

typedef struct { grille g; uint8_t *mem; uint32_t graine, pas; } monde;

static void *creer(const SbxScene *s) {
    construire_table();
    monde *m = (monde *)calloc(1, sizeof *m);
    if (!m || !(m->mem = grille_creer(&m->g, s))) { free(m); return 0; }
    m->graine = s->graine ? s->graine : 1;
    return m;
}
static void detruire(void *p) { monde *m = (monde *)p; if (m) free(m->mem); free(m); }
static void avancer(void *p, int n) {
    monde *m = (monde *)p;
    for (int i = 0; i < n; i++) pas_table_saut_mt(&m->g, m->graine, m->pas++);
}
static void deposer(void *p, int x, int y, int r, int mat) { grille_deposer(&((monde *)p)->g, x, y, r, mat); }
static void materiaux(void *p, uint8_t *o) { grille_materiaux(&((monde *)p)->g, o); }
static int inspecter(void *p, int x, int y, SbxPixel *px) { return grille_inspecter(&((monde *)p)->g, x, y, px); }

const SbxMoteur sbx_moteur_claude_margolus = {
    "claude-margolus", "CLAUDE MARGOLUS", SBX_DETERMINISTE, SBX_TOUS_MATERIAUX,
    SBX_BIT(SBX_EAU) | SBX_BIT(SBX_SABLE), 0, 0,
    creer, detruire, avancer, deposer, materiaux, inspecter, 0, 0
};
