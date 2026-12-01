/* Moteur LBM (préréglage « claude-lbm ») : eau en Lattice Boltzmann à surface libre, sable en
 * pixels (prototype prototypes/claude-lbm). Le chargeur ne connaît que l'air,
 * l'eau et le sable : la roche intérieure devient de l'air. */
#include <stdio.h>
#include <stdlib.h>
#include "../../prototypes/claude-lbm/lbm.h"
#include "sbx_moteur.h"

static const float GRAVITE = 1e-4f, TAU = 0.6f;
typedef struct { lbm s; int pret; int32_t fuite; } monde;

/* Essai du contrôle de masse (issue #18) : avec la variable d'environnement
 * SBX_LBM_FUITE=n, chaque pas retire n unités de masse (UN = une cellule) à
 * une cellule de fluide. sandboxer-regression doit alors échouer. */
static void fuir(monde *m) {
    lbm *S = &m->s;
    for (int i = 0; i < S->n; i++)
        if (S->t[i] == FLUIDE && S->m[i] >= m->fuite) { S->m[i] -= m->fuite; return; }
}

static void *creer(const SbxScene *sc, const int *valeurs) {
    (void)valeurs;
    monde *m = (monde *)calloc(1, sizeof *m);
    size_t n = (size_t)sc->largeur * sc->hauteur;
    uint8_t *c = (uint8_t *)malloc(n);
    if (!m || !c) { free(m); free(c); return 0; }
    for (size_t i = 0; i < n; i++) {
        uint8_t v = sc->materiaux[i];
        c[i] = v == SBX_SABLE ? 2 : v == SBX_EAU ? 1 : 0;
    }
    lbm_init(&m->s, sc->largeur, sc->hauteur, GRAVITE, TAU);
    m->pret = m->s.f[1] != 0;
    if (m->pret) lbm_charge(&m->s, c);
    free(c);
    if (!m->pret) { free(m); return 0; }
    const char *fuite = getenv("SBX_LBM_FUITE");
    m->fuite = fuite ? (int32_t)atoi(fuite) : 0;
    return m;
}
static void detruire(void *p) { monde *m = (monde *)p; if (m && m->pret) lbm_libere(&m->s); free(m); }
static void avancer(void *p, int n) {
    monde *m = (monde *)p;
    for (int i = 0; i < n; i++) { lbm_pas(&m->s); if (m->fuite > 0) fuir(m); }
}
/* Seul le sable se dépose, dans l'air sans masse d'eau : ajouter de l'eau
 * demanderait de créer des distributions et une interface. */
static void deposer(void *p, int cx, int cy, int r, int mat) {
    lbm *S = &((monde *)p)->s;
    if (mat != SBX_SABLE) return;
    for (int y = cy - r; y <= cy + r; y++)
        for (int x = cx - r; x <= cx + r; x++) {
            if (x < 0 || y < 0 || x >= S->w || y >= S->h || (x - cx) * (x - cx) + (y - cy) * (y - cy) > r * r) continue;
            int i = idx(S, x, y);
            if (S->t[i] == GAZ && S->m[i] == 0) { S->t[i] = SABLE_L; S->ligne_ca[y + 1] = 1; }
        }
}
static void materiaux(void *p, uint8_t *o) { lbm_matiere(&((monde *)p)->s, o); }
static int inspecter(void *p, int x, int y, SbxPixel *px) {
    lbm *S = &((monde *)p)->s;
    if (x < 0 || y < 0 || x >= S->w || y >= S->h) return 0;
    int i = idx(S, x, y);
    uint8_t t = S->t[i];
    px->materiau = t == SABLE_L ? SBX_SABLE : (t == FLUIDE || (t == INTERF && S->eps[i] >= 0.5f)) ? SBX_EAU : SBX_AIR;
    px->a_etat = 0; px->temperature = 0; px->humidite = 0;
    return 1;
}
static void statistique(void *p, char *t, int n) {
    snprintf(t, (size_t)n, "MASSE EAU %lld", (long long)(lbm_masse(&((monde *)p)->s) / UN));
}

static int64_t masse_eau(void *p) { return lbm_masse(&((monde *)p)->s); }

static const SbxPrereglage PREREGLAGES[] = { { "claude-lbm", "CLAUDE LBM", 0 } };

const SbxMoteur sbx_moteur_lbm = {
    "lbm", "LBM", 0, SBX_BIT(SBX_AIR) | SBX_BIT(SBX_EAU) | SBX_BIT(SBX_SABLE),
    SBX_BIT(SBX_SABLE), 0, 0, 1, PREREGLAGES, "gravite 1e-4, tau 0.6",
    creer, detruire, avancer, deposer, materiaux, inspecter, statistique, 0, masse_eau
};
