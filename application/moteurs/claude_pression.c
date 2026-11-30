/* Moteur Claude Margolus + pression : Margolus, puis une passe de pression
 * tous les PERIODE pas pour mettre l'eau à niveau (prototype
 * prototypes/claude-pression, réglage retenu dans son README). */
#include "../../prototypes/claude-pression/c/pression.h"
#include "grille_claude.h"

enum { PERIODE = 4, DEBIT_DIV = 8 };
typedef struct { grille g; uint8_t *mem; pression p; uint32_t graine, pas; int actif; long deplaces; } monde;

static void *creer(const SbxScene *s) {
    construire_table();
    monde *m = (monde *)calloc(1, sizeof *m);
    if (!m || !(m->mem = grille_creer(&m->g, s))) { free(m); return 0; }
    if (!pression_init(&m->p, &m->g, PERIODE, DEBIT_DIV, sbx_fils())) {
        pression_libere(&m->p); free(m->mem); free(m); return 0;
    }
    m->graine = s->graine ? s->graine : 1;
    m->actif = 1;
    return m;
}
static void detruire(void *q) { monde *m = (monde *)q; if (!m) return; pression_libere(&m->p); free(m->mem); free(m); }
static void avancer(void *q, int n) {
    monde *m = (monde *)q;
    for (int i = 0; i < n; i++, m->pas++) {
        pas_table_saut_mt(&m->g, m->graine, m->pas);
        if (m->actif && m->pas % PERIODE == 0) m->deplaces += pas_pression(&m->p, &m->g, m->graine, m->pas);
    }
}
static void deposer(void *q, int x, int y, int r, int mat) { grille_deposer(&((monde *)q)->g, x, y, r, mat); }
static void materiaux(void *q, uint8_t *o) { grille_materiaux(&((monde *)q)->g, o); }
static int inspecter(void *q, int x, int y, SbxPixel *px) { return grille_inspecter(&((monde *)q)->g, x, y, px); }
static void statistique(void *q, char *t, int n) { snprintf(t, (size_t)n, "PIXELS DEPLACES %ld", ((monde *)q)->deplaces); }
static int mode(void *q, int nouveau) { monde *m = (monde *)q; if (nouveau >= 0) m->actif = nouveau; return m->actif; }

const SbxMoteur sbx_moteur_claude_pression = {
    "claude-pression", "CLAUDE PRESSION", SBX_DETERMINISTE, SBX_TOUS_MATERIAUX,
    SBX_BIT(SBX_EAU) | SBX_BIT(SBX_SABLE), "M PRESSION", "M SANS PRESSION",
    creer, detruire, avancer, deposer, materiaux, inspecter, statistique, mode
};
