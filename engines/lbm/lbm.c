/* Moteur LBM (préréglage « claude-lbm ») : eau en Lattice Boltzmann à surface libre, sable en
 * pixels (prototype prototypes/claude-lbm). La roche de la scène est
 * chargée telle quelle : une paroi pour l'eau comme pour le sable (issue #48). */
#include <stdio.h>
#include <stdlib.h>
#include "lbm.h"
#include "appui.h"
#include "sbx_interne.h"
#include "volumes_cellules.h"

/* Gravité : choisie pour que la compression de l'eau au fond d'une colonne
 * haute comme le monde reste à 16 % (3 × g × hauteur = 0,16), limite au-delà
 * de laquelle le volume visible varie trop et le calcul devient instable.
 * 1e-4 à 540 lignes, 3e-4 à 180. */
#define GRAVITE_FOIS_HAUTEUR 0.054f
/* Réglages (issue #48).
 * cadence : pas d'eau (LBM) par pas de simulation. Le sable tombe d'un pixel
 *   par pas ; l'eau LBM ne dépasse pas 0,3 pixel par pas d'eau. À x4, l'eau
 *   tombe et s'étale à une vitesse proche de celle du sable, pour un coût
 *   multiplié d'autant.
 * viscosite : temps de relaxation tau (viscosité (tau - 0,5) / 3). Une eau plus
 *   visqueuse fait moins de vagues et se met à niveau plus vite. */
enum { R_CADENCE, R_VISCOSITE, NB_REGLAGES };
static const int CADENCES[] = {1, 2, 4};
static const float TAUS[] = {0.6f, 1.0f, 2.0f};
enum { NB_CADENCES = 3, NB_TAUS = 3, CADENCE_DEFAUT = 2, TAU_DEFAUT = 2 };
typedef struct { lbm s; SbxVolumesCellules *volumes; int pret; int32_t fuite; int v[NB_REGLAGES]; } monde;

/* Essai du contrôle de masse (issue #18) : avec la variable d'environnement
 * SBX_LBM_FUITE=n, chaque pas retire n unités de masse (UN = une cellule) à
 * une cellule de fluide. sandboxer-regression doit alors échouer. */
static void fuir(monde *m) {
    lbm *S = &m->s;
    for (int i = 0; i < S->n; i++)
        if (S->t[i] == FLUIDE && S->m[i] >= m->fuite) { S->m[i] -= m->fuite; return; }
}

static void *creer(const SbxScene *sc, const int *valeurs) {
    monde *m = (monde *)calloc(1, sizeof *m);
    size_t n = (size_t)sc->largeur * sc->hauteur;
    uint8_t *c = (uint8_t *)malloc(n);
    if (!m || !c) { free(m); free(c); return 0; }
    m->v[R_CADENCE] = valeurs ? valeurs[R_CADENCE] : CADENCE_DEFAUT;
    m->v[R_VISCOSITE] = valeurs ? valeurs[R_VISCOSITE] : TAU_DEFAUT;
    if (m->v[R_CADENCE] < 0 || m->v[R_CADENCE] >= NB_CADENCES || m->v[R_VISCOSITE] < 0 || m->v[R_VISCOSITE] >= NB_TAUS) {
        free(m); free(c); return 0;
    }
    for (size_t i = 0; i < n; i++) {
        uint8_t v = sc->materiaux[i];
        c[i] = v == SBX_ROCHE ? 3 : v == SBX_SABLE ? 2 : v == SBX_EAU ? 1 : 0;
    }
    lbm_init(&m->s, sc->largeur, sc->hauteur, GRAVITE_FOIS_HAUTEUR / (float)sc->hauteur, TAUS[m->v[R_VISCOSITE]]);
    m->pret = m->s.f[1] != 0;
    /* Ce moteur ne dépose que du sable. Sans eau initiale le monde reste sec. */
    if (m->pret && (sc->interactions & SBX_ABSORPTION) && memchr(c, SBX_EAU, n)) {
        m->pret = lbm_active_pores(&m->s);
    }
    if (m->pret && (sc->interactions & SBX_EMPREINTES)) {
        m->pret = lbm_active_thermique(&m->s);
        m->s.empreintes = 1;
    }
    if (m->pret) {
        lbm_charge(&m->s, c);
        m->s.ca_chaque = CADENCES[m->v[R_CADENCE]];
        /* La graine de la scène choisit le tirage du vol du sable. */
        m->s.sel_graine = hash_ca((uint32_t)sc->graine);
    }
    free(c);
    if (!m->pret) { lbm_libere(&m->s); free(m); return 0; }
    const char *fuite = getenv("SBX_LBM_FUITE");
    m->fuite = fuite ? (int32_t)atoi(fuite) : 0;
    return m;
}
static void detruire(void *p) { monde *m = (monde *)p; if (m) { if (m->pret) lbm_libere(&m->s); sbx_liberer_volumes(m->volumes); } free(m); }
static void avancer(void *p, int n) {
    monde *m = (monde *)p;
    const int eau = CADENCES[m->v[R_CADENCE]];
    for (int i = 0; i < n; i++) {
        for (int k = 0; k < eau; k++) lbm_pas_eau(&m->s);
        lbm_pas_sable(&m->s);
        if (m->fuite > 0) fuir(m);
    }
}
static int reglage(void *p, int i, int v) {
    monde *m = (monde *)p;
    if (i < 0 || i >= NB_REGLAGES) return -1;
    if (v >= 0 && v < (i == R_CADENCE ? NB_CADENCES : NB_TAUS) && v != m->v[i]) {
        m->v[i] = v;
        if (i == R_CADENCE) m->s.ca_chaque = CADENCES[v];
        if (i == R_VISCOSITE) { m->s.tau = TAUS[v]; lbm_reveille(&m->s); }
    }
    return m->v[i];
}
/* Seul le sable se dépose, dans l'air sans masse d'eau : ajouter de l'eau
 * demanderait de créer des distributions et une interface. */
static void deposer(void *p, int cx, int cy, int r, int mat) {
    lbm *S = &((monde *)p)->s;
    if (mat != SBX_SABLE) return;
    for (int y = cy - r; y <= cy + r; y++)
        for (int x = cx - r; x <= cx + r; x++) {
            if (x < 0 || y < 0 || x >= S->w || y >= S->h || (x - cx) * (x - cx) + (y - cy) * (y - cy) > r * r) continue;
            lbm_depose_sable(S, x, y);
        }
}
static void materiaux(void *p, uint8_t *o) { lbm_matiere(&((monde *)p)->s, o); sbx_marquer_corps(((monde *)p)->volumes,o); }
static uint8_t saturation(const lbm *s, int i) {
    return s->pores && s->t[i] == SABLE_L ? (uint8_t)(s->pores[i] * 255 / CAPACITE_PORES) : 0;
}
static int inspecter(void *p, int x, int y, SbxPixel *px) {
    lbm *S = &((monde *)p)->s;
    if (x < 0 || y < 0 || x >= S->w || y >= S->h) return 0;
    int i = idx(S, x, y);
    uint8_t t = S->t[i];
    px->materiau = t == ROCHE_L ? SBX_ROCHE : t == SABLE_L ? SBX_SABLE : (t == FLUIDE || (t == INTERF && S->eps[i] >= 0.5f)) ? SBX_EAU : SBX_AIR;
    if (sbx_case_occupee(((monde*)p)->volumes, y*S->w+x)) px->materiau = SBX_CORPS;
    px->a_etat = 0; px->temperature = 0; px->humidite = 0;
    if (S->thermique && t == SABLE_L) {
        px->a_etat = 1;
        px->temperature = (int16_t)fmin(32767., S->thermique[i].chaleur / (2. * UN + (S->pores ? S->pores[i] : 0)));
    }
    px->saturation = saturation(S, i);
    return 1;
}
static int case_monde(const lbm *s, int i) { return idx(s, i % s->w, i / s->w); }
static int lire_volume(void *p, int k) {
    lbm *s = &((monde *)p)->s;
    const int i = case_monde(s, k);
    if (s->t[i] == ROCHE_L) return SBX_ROCHE;
    if (s->t[i] == SABLE_L) return SBX_SABLE;
    return s->m[i] ? SBX_EAU : SBX_AIR;
}
static void reveiller_case(lbm *s, int i) {
    int y = i / s->L;
    s->ligne_ca[y] = 1;
    s->ligne_eau[y - 1] = s->ligne_eau[y] = s->ligne_eau[y + 1] = 1;
    lbm_reveille(s);
}
static void echanger_volume(void *p, int de, int vers) {
    lbm *s = &((monde *)p)->s;
    const int a = case_monde(s, de), b = case_monde(s, vers);
    s->t[b] = s->t[a] == FLUIDE ? INTERF : s->t[a];
    s->m[b] = s->m[a];
    s->rho[b] = s->rho[a];
    s->eps[b] = s->eps[a];
    if (s->pores) { s->pores[b] = s->pores[a]; s->pores[a] = 0; }
    if (s->thermique) {
        s->thermique[b] = s->thermique[a];
        memset(&s->thermique[a], 0, sizeof *s->thermique);
        if (s->t[b] == SABLE_L) {
            const int dx = b % s->L - a % s->L, dy = b / s->L - a / s->L;
            SbxVitessePore *v = &s->thermique[b].vitesse;
            v->x = ((dx > 0) - (dx < 0)) / (double)s->ca_chaque;
            v->y = ((dy > 0) - (dy < 0)) / (double)s->ca_chaque;
            v->pas = s->pas_ca; v->capture = 0;
        }
    }
    s->t[a] = GAZ;
    s->m[a] = 0;
    s->rho[a] = s->eps[a] = 0;
    for (int t = 0; t < 2; ++t)
        for (int q = 0; q < 9; ++q) {
            s->f[t][fidx(s, q, b)] = s->f[t][fidx(s, q, a)];
            s->f[t][fidx(s, q, a)] = 0;
        }
    reveiller_case(s, a);
    reveiller_case(s, b);
}
static void paroi_volume(void *p, int k, int occupe) {
    lbm *s = &((monde *)p)->s;
    const int i = case_monde(s, k);
    s->t[i] = occupe ? ROCHE_L : GAZ;
    s->rho[i] = s->eps[i] = 0;
    if (!occupe)
        for (int q = 1; q < 9; ++q) {
            const int j = i + s->off[q];
            if (s->t[j] == FLUIDE) s->t[j] = INTERF;
        }
    reveiller_case(s, i);
}
static int occuper(void *p, const SbxBande *b, int n) {
    monde *m = (monde *)p;
    const SbxAccesCellules acces = {lire_volume, echanger_volume, paroi_volume};
    return sbx_volumes_cellules(&m->volumes, m->s.w, m->s.h, b, n, &acces, p);
}
static void statistique(void *p, char *t, int n) {
    snprintf(t, (size_t)n, "MASSE EAU %lld", (long long)(lbm_masse(&((monde *)p)->s) / UN));
}

/* Transfert entre les populations est et ouest de D2Q9. La masse de chaque
 * cellule reste intacte, y compris les fractions des cellules d'interface. */
static void remuer(void *p, const SbxContactEau *contacts, int n) {
    lbm *s = &((monde *)p)->s;
    for (int k = 0; k < n; ++k) {
        const SbxContactEau c = contacts[k];
        const int vers = c.sens > 0 ? 1 : 3;
        for (int y = c.y - c.rayon; y <= c.y + c.rayon; ++y)
            for (int x = c.x - c.rayon; x <= c.x + c.rayon; ++x) {
                if (x < 0 || x >= s->w || y < 0 || y >= s->h ||
                    (x-c.x)*(x-c.x) + (y-c.y)*(y-c.y) > c.rayon*c.rayon) continue;
                const int i = idx(s, x, y);
                if (!est_eau(s->t[i]) || s->m[i] <= 0) continue;
                float *f = s->f[s->cur];
                const size_t a = fidx(s, vers, i), b = fidx(s, OPP[vers], i);
                const float transfert = fminf(.018f, fmaxf(0.f, .2f * f[b]));
                f[a] += transfert;
                f[b] -= transfert;
                lbm_reveille(s);
            }
    }
}
static int64_t masse_eau(void *p) { return lbm_masse(&((monde *)p)->s); }
static int bilan_eau_sable(void *p, SbxEauSable *bilan) {
    if (!bilan) return 0;
    const lbm *s = &((monde *)p)->s;
    bilan->libre = lbm_masse_libre(s);
    bilan->retenue = lbm_masse_retenue(s);
    bilan->unites_par_masse = 1;
    return 1;
}
static int energie_mouillage(void *p, SbxEnergieMouillage *out) {
    if (!out) return 0;
    *out = ((monde *)p)->s.energie_mouillage;
    return 1;
}
static int appuyer_sable(void *p, const SbxAppuiSable *appuis, int n) {
    monde *m = (monde*)p;
    return lbm_appuis(&m->s,appuis,n,m->volumes);
}
static int energie_appuis(void *p, SbxEnergieAppui *out) {
    if (!out) return 0;
    *out = ((monde*)p)->s.energie_appuis;
    return 1;
}
static void saturations_sable(void *p, uint8_t *out) {
    const lbm *s = &((monde *)p)->s;
    if (!s->pores) { memset(out, 0, (size_t)s->w * s->h); return; }
    for (int y = 0; y < s->h; ++y)
        for (int x = 0; x < s->w; ++x)
            out[y * s->w + x] = saturation(s, idx(s, x, y));
}

static const char *const V_CADENCE[] = {"x1", "x2", "x4"};
static const char *const L_CADENCE[] = {"X1", "X2", "X4"};
static const char *const V_VISCOSITE[] = {"faible", "moyenne", "forte"};
static const char *const L_VISCOSITE[] = {"FAIBLE", "MOYENNE", "FORTE"};
static const SbxReglage REGLAGES[] = {
    {"cadence", "CADENCE DE L EAU", NB_CADENCES, V_CADENCE, L_CADENCE, 1},
    {"viscosite", "VISCOSITE", NB_TAUS, V_VISCOSITE, L_VISCOSITE, 1},
};
static const int V_DEFAUT[] = {CADENCE_DEFAUT, TAU_DEFAUT};
static const SbxPrereglage PREREGLAGES[] = { { "claude-lbm", "CLAUDE LBM", V_DEFAUT } };

const SbxMoteur sbx_moteur_lbm = {
    "lbm", "LBM", SBX_DETERMINISTE, SBX_TOUS_MATERIAUX,
    SBX_BIT(SBX_SABLE), NB_REGLAGES, REGLAGES, 1, PREREGLAGES,
    "gravite 0.054 / hauteur ; cadence : 1, 2 ou 4 pas d eau par pas ; viscosite : tau 0.6, 1.0, 2.0 ; eau au repos non calculee",
    creer, detruire, avancer, deposer, materiaux, inspecter, statistique, reglage, masse_eau, NULL, NULL, remuer, occuper,
    NULL, NULL, bilan_eau_sable, saturations_sable, energie_mouillage, appuyer_sable, energie_appuis
};
