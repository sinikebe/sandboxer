/*
 * Prototype Claude n° 2 (non définitif) : eau en Lattice Boltzmann à surface
 * libre, sable en pixels.
 *
 *  - Eau : D2Q9, collision BGK, gravité par décalage de vitesse. Surface libre
 *    à la Körner et al. (2005) : chaque cellule est GAZ, INTERFACE ou FLUIDE.
 *    Une cellule d'interface porte une masse partielle ; elle se remplit ou se
 *    vide et la couche d'interface se déplace d'une cellule à la fois.
 *  - Masse en virgule fixe (entier, UN = 2^20 par cellule pleine à densité 1).
 *    Chaque échange entre deux cellules voisines est calculé des deux côtés
 *    par la même expression flottante de signe opposé, puis arrondi : les deux
 *    côtés ajoutent exactement des quantités opposées. La masse totale d'eau
 *    est donc conservée exactement, sans opération atomique.
 *  - Sable : pixels déplacés par blocs 2 × 2 de Margolus (chute et glissement
 *    à 45°). Le sable est un obstacle (rebond) pour l'eau. Quand un grain prend
 *    la place d'une cellule d'eau, tout l'état de cette cellule (type, masse,
 *    distributions) remonte dans la case libérée : un pixel d'eau monte d'une
 *    case, comme dans le besoin (issue #19). Pas à la surface d'un bassin ni dans un jet
 *    de sable (issue #14) : le grain emporte la masse d'eau et la verse au
 *    point le plus bas de la surface voisine, ou la rend à l'eau qu'il
 *    touche.
 *  - Gouttes isolées : une cellule d'interface sans voisine FLUIDE ne peut pas
 *    se déplacer en LBM (aucun voisin avec qui échanger de la masse). Elle est
 *    alors traitée comme un pixel qui tombe, par les mêmes blocs de Margolus.
 *
 * Toutes les passes sont des « gather » (chaque cellule n'écrit que son propre
 * état) ou des blocs disjoints : parallèles sans synchronisation (OpenMP ici,
 * GPU possible avec la même structure).
 */
#ifndef LBM_H
#define LBM_H

/* À compiler avec -fno-math-errno -fno-trapping-math (GCC, Clang) : sans ces
 * deux options, le noyau de calcul n'est pas vectorisé (la racine carrée peut
 * toucher errno, les comparaisons lever une exception flottante) et coûte
 * 2,4 fois plus cher. Les résultats ne changent pas. */
#include "../common/transport_pore.h"
#include <math.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

enum { GAZ = 0, INTERF = 1, FLUIDE = 2, SABLE_L = 3, ROCHE_L = 4 };
enum { REMPLIE = 1, VIDEE = 2 };
#define UN (1 << 20)
#define UNF ((float)UN)
#define KAPPA 1e-3f
enum { CAPACITE_PORES = UN / 4, DEBIT_PORES = UN / 16 };

static const int CX[9] = {0, 1, 0, -1, 0, 1, -1, -1, 1};
static const int CY[9] = {0, 0, 1, 0, -1, 1, 1, -1, -1}; /* y vers le bas */
static const int OPP[9] = {0, 3, 4, 1, 2, 7, 8, 5, 6};
static const int MIROIR[9] = {0, 3, 2, 1, 4, 6, 5, 8, 7}; /* même c_y, c_x opposé */
static const float W9[9] = {4.f / 9, 1.f / 9, 1.f / 9, 1.f / 9, 1.f / 9,
                            1.f / 36, 1.f / 36, 1.f / 36, 1.f / 36};

/* Chaleur du choc et du mouillage sur la matrice solide. Elle se déplace avec
 * le grain, indépendamment du bilan cumulatif des transferts. */
typedef struct { double chaleur; SbxVitessePore vitesse; uint8_t en_vol; unsigned tassement; } ThermiqueGrain;

typedef struct {
    sbx_retained_transport_energy energie;
    int debut, fin;  /* intervalle des contacts à vérifier après la passe parallèle */
} LigneTransport;

typedef struct {
    int w, h, L, hp, n;  /* monde w × h, bord d'une cellule de roche, ligne L = w + 2 */
    int off[9];          /* décalage mémoire de la voisine x + c_q */
    uint8_t *t, *nt, *drap, *pres, *mob, *ligne_conv, *ligne_ca, *ligne_eau, *act;
    uint8_t *leve, *ligne_leve; /* eau soulevée par un grain (issue #14) */
    uint8_t *col3, *noy;  /* masque du cœur de l'eau, par ligne */
    uint8_t *garde;      /* C3 : cellules converties qui restent interface */
    uint8_t *ligne_don;  /* lignes qui ont un grain donneur (rend_eau_des_grains) */
    int32_t *m, *exc;
    int32_t *pores;      /* eau capillaire attachée au grain, distincte de l'eau déplacée en transit dans m */
    ThermiqueGrain *thermique;
    sbx_wetting_energy energie_mouillage;
    /* Disjoint rows in both parallel CA passes, summed in index order when read. */
    LigneTransport *transport_lignes;
    int *appui_colonne;  /* indice signé du dernier support vérifié dans la colonne */
    int empreintes;
    sbx_sand_load_energy energie_appuis;
    uint8_t *nrec;
    float *rho, *eps, *epsn, *f[2];
    int cur;
    float g, tau;
    int ca_chaque;       /* lbm_pas : un pas de sable tous les ca_chaque pas d'eau */
    uint32_t pas;        /* pas d'eau (LBM) faits */
    uint32_t pas_ca;     /* pas de sable (blocs de Margolus) faits */
    uint32_t sel_graine; /* graine de la scène, mêlée à l'aléa du vol du sable (0 : prototypes) */
    int *relie;          /* par colonne : ligne de la dernière case servie par la surface en cache, ou -1 */
    /* repos : l'eau s'endort après CALME_PAS pas d'eau sans conversion, sans
     * déplacement de sable ou de goutte près d'elle et sous la vitesse
     * V_CALME ; elle n'est alors plus calculée. Un déplacement près de l'eau
     * (ou lbm_reveille) la réveille. */
    float v2max;         /* plus grande vitesse au carré du dernier pas d'eau */
    int calme, dort;
    /* compteurs de diagnostic */
    long conv_pas, ca_echanges;
    long mouilles;       /* grains de sable qui portent encore de l'eau */
    long budget_surface; /* colonnes que surface_basse peut encore visiter ce pas */
} lbm;

static inline int est_eau(uint8_t t) { return t == INTERF || t == FLUIDE; }

static inline float feq(int q, float r, float ux, float uy) {
    float cu = CX[q] * ux + CY[q] * uy;
    return W9[q] * r * (1.f + 3.f * cu + 4.5f * cu * cu - 1.5f * (ux * ux + uy * uy));
}

static void lbm_init(lbm *s, int w, int h, float g, float tau) {
    memset(s, 0, sizeof *s);
    s->w = w; s->h = h; s->L = w + 2; s->hp = h + 2; s->n = s->L * s->hp;
    for (int q = 0; q < 9; q++) s->off[q] = CY[q] * s->L + CX[q];
    int n = s->n;
    s->t = calloc(n, 1); s->nt = calloc(n, 1); s->drap = calloc(n, 1); s->pres = calloc(n, 1); s->mob = calloc(n, 1);
    s->ligne_conv = calloc(s->hp, 1); s->ligne_ca = calloc(s->hp, 1);
    s->ligne_eau = calloc(s->hp, 1); s->act = calloc(s->hp, 1);
    s->garde = calloc(n, 1); s->col3 = calloc(n, 1); s->noy = calloc(n, 1);
    s->leve = calloc(n, 1); s->relie = calloc(s->L, sizeof(int)); s->ligne_leve = calloc(s->hp, 1); s->ligne_don = calloc(s->hp, 1);
    s->m = calloc(n, 4); s->exc = calloc(n, 4); s->nrec = calloc(n, 1);
    s->rho = calloc(n, 4); s->eps = calloc(n, 4); s->epsn = calloc(n, 4);
    s->f[0] = calloc((size_t)9 * n, 4); s->f[1] = calloc((size_t)9 * n, 4);
    s->g = g; s->tau = tau; s->ca_chaque = 1;
}
static int lbm_active_thermique(lbm *s) {
    if (!s->thermique) s->thermique = (ThermiqueGrain*)calloc((size_t)s->n, sizeof *s->thermique);
    return s->thermique != NULL;
}
static int lbm_active_pores(lbm *s) {
    s->pores = (int32_t*)calloc((size_t)s->n, sizeof *s->pores);
    s->transport_lignes = (LigneTransport*)calloc((size_t)s->hp, sizeof *s->transport_lignes);
    s->appui_colonne = (int*)calloc((size_t)s->L, sizeof *s->appui_colonne);
    return s->pores && s->transport_lignes && s->appui_colonne && lbm_active_thermique(s);
}
static void lbm_libere(lbm *s) {
    free(s->t); free(s->nt); free(s->drap); free(s->pres); free(s->mob); free(s->ligne_conv); free(s->ligne_ca); free(s->ligne_eau); free(s->act);
    free(s->leve); free(s->relie); free(s->ligne_leve); free(s->garde); free(s->col3); free(s->noy); free(s->ligne_don);
    free(s->m); free(s->exc); free(s->pores); free(s->thermique); free(s->transport_lignes); free(s->appui_colonne); free(s->nrec); free(s->rho); free(s->eps); free(s->epsn); free(s->f[0]); free(s->f[1]);
}
static inline int idx(const lbm *s, int x, int y) { return (y + 1) * s->L + (x + 1); }
/* Distributions rangées par ligne : pour chaque ligne y, les 9 directions
 * l'une après l'autre (9 × L flottants contigus). Un pas ne lit que trois
 * zones mémoire voisines au lieu de 27 flux éloignés (SoA global). */
#define FI(q, i, y) ((size_t)(y) * 8 * L + (size_t)(q) * L + (size_t)(i))
static inline size_t fidx(const lbm *s, int q, int i) { const int L = s->L; return FI(q, i, i / L); }

/* Charge une grille 0 air, 1 eau, 2 sable (w × h, ligne w). Densité
 * hydrostatique dans l'eau pour démarrer sans onde de compression. */
static void lbm_charge(lbm *s, const uint8_t *c) {
    int n = s->n, w = s->w, h = s->h;
    memset(s->t, ROCHE_L, n);
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++) {
            uint8_t v = c[y * w + x];
            s->t[idx(s, x, y)] = v == 3 ? ROCHE_L : v == 2 ? SABLE_L : v == 1 ? FLUIDE : GAZ;
        }
    for (int x = 0; x < w; x++) {
        int prof = 0;
        for (int y = 0; y < h; y++) {
            int i = idx(s, x, y);
            if (!est_eau(s->t[i])) { prof = 0; continue; }
            float r = 1.f + 3.f * s->g * prof++;
            s->rho[i] = r; s->m[i] = (int32_t)lrintf(r * UNF); s->eps[i] = 1.f;
            for (int q = 0; q < 9; q++) s->f[0][fidx(s, q, i)] = s->f[1][fidx(s, q, i)] = feq(q, r, 0, 0);
        }
    }
    for (int i = 0; i < n; i++)
        if (s->t[i] == FLUIDE)
            for (int q = 1; q < 9; q++)
                if (s->t[i + s->off[q]] == GAZ) { s->t[i] = INTERF; break; }
    memset(s->ligne_eau, 1, s->hp); memset(s->ligne_ca, 1, s->hp);
    s->cur = 0; s->pas = 0; s->pas_ca = 0; s->calme = 0; s->dort = 0;
}

/* act[y] = 1 si une ligne marquée se trouve à moins de r lignes de y */
static void dilate(const lbm *s, const uint8_t *a, const uint8_t *b, int ra, int rb, uint8_t *out) {
    for (int y = 0; y < s->hp; y++) {
        uint8_t v = 0;
        for (int d = -ra; d <= ra && !v; d++) { int z = y + d; if (z >= 0 && z < s->hp) v |= a[z]; }
        if (b) for (int d = -rb; d <= rb && !v; d++) { int z = y + d; if (z >= 0 && z < s->hp) v |= b[z]; }
        out[y] = v;
    }
}

/* Noyau du cœur de l'eau : cellules fluides dont les 8 voisines sont fluides.
 * Mêmes calculs que le cas général, sans branche et écrits direction par
 * direction pour que le compilateur les vectorise sur x. */
static float noyau_coeur(const lbm *s, const float *restrict S, float *restrict D, int y, int a, int b,
                        float om, float gt) {
    const int L = s->L;
#define SRC(q) (S + FI(q, -s->off[q], y - CY[q]))   /* f_q de la voisine x - c_q */
    const float *restrict s0 = S + FI(0, 0, y), *restrict s1 = SRC(1), *restrict s2 = SRC(2),
                *restrict s3 = SRC(3), *restrict s4 = SRC(4), *restrict s5 = SRC(5),
                *restrict s6 = SRC(6), *restrict s7 = SRC(7), *restrict s8 = SRC(8);
#undef SRC
    const float *restrict o1 = S + FI(1, 0, y), *restrict o2 = S + FI(2, 0, y), *restrict o3 = S + FI(3, 0, y),
                *restrict o4 = S + FI(4, 0, y), *restrict o5 = S + FI(5, 0, y), *restrict o6 = S + FI(6, 0, y),
                *restrict o7 = S + FI(7, 0, y), *restrict o8 = S + FI(8, 0, y);
    float *restrict d0 = D + FI(0, 0, y), *restrict d1 = D + FI(1, 0, y), *restrict d2 = D + FI(2, 0, y),
          *restrict d3 = D + FI(3, 0, y), *restrict d4 = D + FI(4, 0, y), *restrict d5 = D + FI(5, 0, y),
          *restrict d6 = D + FI(6, 0, y), *restrict d7 = D + FI(7, 0, y), *restrict d8 = D + FI(8, 0, y);
    int32_t *restrict m = s->m;
    float *restrict rho = s->rho, *restrict epsn = s->epsn;
    const float vmax = sqrtf(0.09f);
    float vm = 0.f;
    #pragma omp simd reduction(max:vm)
    for (int x = a; x < b; x++) {
        const float f0 = s0[x], f1 = s1[x], f2 = s2[x], f3 = s3[x], f4 = s4[x],
                    f5 = s5[x], f6 = s6[x], f7 = s7[x], f8 = s8[x];
        /* échange de masse : ce qui arrive par q moins ce qui part par l'opposée */
        const int32_t dm = (int32_t)((f1 - o3[x]) * UNF) + (int32_t)((f2 - o4[x]) * UNF)
                         + (int32_t)((f3 - o1[x]) * UNF) + (int32_t)((f4 - o2[x]) * UNF)
                         + (int32_t)((f5 - o7[x]) * UNF) + (int32_t)((f6 - o8[x]) * UNF)
                         + (int32_t)((f7 - o5[x]) * UNF) + (int32_t)((f8 - o6[x]) * UNF);
        const float r = f0 + f1 + f2 + f3 + f4 + f5 + f6 + f7 + f8;
        const float ir = 1.f / r;
        float ux = (f1 - f3 + f5 - f6 - f7 + f8) * ir;
        float uy = (f2 - f4 + f5 + f6 - f7 - f8) * ir + gt;
        const float v2 = ux * ux + uy * uy;
        const float vc = v2 > 0.09f ? v2 : 0.09f;
        vm = v2 > vm ? v2 : vm;
        const float k = vmax / sqrtf(vc);   /* garde-fou de stabilité : 1 sous 0,3 cellule par pas */
        ux *= k; uy *= k;
        const float base = 1.f - 1.5f * (ux * ux + uy * uy);
        const float ra = r * (1.f / 9), rd = r * (1.f / 36);
        const float xp = ux + uy, xm = ux - uy;
        const float ax = base + 4.5f * ux * ux, ay = base + 4.5f * uy * uy;
        const float ap = base + 4.5f * xp * xp, am = base + 4.5f * xm * xm;
        d0[x] = f0 + (r * (4.f / 9) * base - f0) * om;
        d1[x] = f1 + (ra * (ax + 3.f * ux) - f1) * om;
        d3[x] = f3 + (ra * (ax - 3.f * ux) - f3) * om;
        d2[x] = f2 + (ra * (ay + 3.f * uy) - f2) * om;
        d4[x] = f4 + (ra * (ay - 3.f * uy) - f4) * om;
        d5[x] = f5 + (rd * (ap + 3.f * xp) - f5) * om;
        d7[x] = f7 + (rd * (ap - 3.f * xp) - f7) * om;
        d8[x] = f8 + (rd * (am + 3.f * xm) - f8) * om;
        d6[x] = f6 + (rd * (am - 3.f * xm) - f6) * om;
        m[x] += dm;
        rho[x] = r;
        epsn[x] = 1.f;
    }
    return vm;
}

static inline int coeur(const lbm *s, int x) {
    if (s->t[x] != FLUIDE) return 0;
    for (int q = 1; q < 9; q++) if (s->t[x + s->off[q]] != FLUIDE) return 0;
    return 1;
}

/* ---- phase A : propagation (tirée), échange de masse, collision ---- */
static long phase_flux(lbm *s) {
    const int L = s->L;
    const float *S = s->f[s->cur];
    float *D = s->f[s->cur ^ 1];
    const float om = 1.f / s->tau, gt = s->tau * s->g;
    long total = 0;
    float v2max = 0.f;
    /* l'eau se déplace d'au plus deux lignes par pas (conversion + goutte) */
    dilate(s, s->ligne_eau, 0, 2, 0, s->act);
    #pragma omp parallel for schedule(dynamic, 4) reduction(+:total) reduction(max:v2max)
    for (int y = 1; y < s->hp - 1; y++) {
        int eau = 0, conv = 0;
        if (!s->act[y]) { s->ligne_eau[y] = 0; s->ligne_conv[y] = 0; continue; }
        /* cœur : la cellule et ses 8 voisines sont fluides (masque par ligne,
         * calculé en deux boucles simples sur des octets) */
        uint8_t *restrict col = s->col3 + y * L, *restrict noy = s->noy + y * L;
        {
            const uint8_t *restrict th = s->t + (y - 1) * L, *restrict tc = s->t + y * L, *restrict tb = s->t + (y + 1) * L;
            for (int c = 0; c < L; c++) col[c] = (uint8_t)((th[c] == FLUIDE) & (tc[c] == FLUIDE) & (tb[c] == FLUIDE));
            noy[0] = noy[L - 1] = 0;
            for (int c = 1; c < L - 1; c++) noy[c] = col[c - 1] & col[c] & col[c + 1];
        }
        for (int x = y * L + 1; x < y * L + L - 1; x++) {
            uint8_t tx = s->t[x];
            if (!est_eau(tx)) continue;
            eau = 1;
            if (s->noy[x]) {
                int b = x + 1;
                while (s->noy[b]) b++;
                float vm = noyau_coeur(s, S, D, y, x, b, om, gt);
                if (vm > v2max) v2max = vm;
                x = b - 1;
                continue;
            }
            float fo[9], fi[9];
            for (int q = 0; q < 9; q++) fo[q] = S[FI(q, x, y)];
            float r0 = 0, ux0 = 0, uy0 = 0;
            if (tx == INTERF) {
                for (int q = 0; q < 9; q++) { r0 += fo[q]; ux0 += CX[q] * fo[q]; uy0 += CY[q] * fo[q]; }
                ux0 /= r0; uy0 /= r0;
            }
            int32_t dm = 0;
            const float ex = s->eps[x];
            fi[0] = fo[0];
            for (int q = 1; q < 9; q++) {
                int yv = x - s->off[q];
                uint8_t ty = s->t[yv];
                int o = OPP[q];
                if (est_eau(ty)) {
                    float a = S[FI(q, yv, y - CY[q])];
                    fi[q] = a;
                    float wg = (tx == INTERF && ty == INTERF) ? 0.5f * (ex + s->eps[yv]) : 1.f;
                    dm += (int32_t)(wg * (a - fo[o]) * UNF);
                } else if (ty >= SABLE_L) {
                    /* Paroi verticale (solide à côté et en diagonale) : réflexion
                     * miroir. La distribution vient de la voisine du dessus ou
                     * du dessous, qui l'a envoyée vers la paroi ; l'échange de
                     * masse avec elle est calculé de la même façon des deux
                     * côtés. Sans cela un film d'une cellule restait collé au
                     * mur pendant des dizaines de milliers de pas (issue #48).
                     * Ailleurs (fond, coins, voisine sans eau) : rebond. */
                    int nv = x - CY[q] * L;
                    if (CX[q] && CY[q] && s->t[x - CX[q]] >= SABLE_L && est_eau(s->t[nv])) {
                        float a = S[FI(MIROIR[q], nv, y - CY[q])];
                        fi[q] = a;
                        float wg = (tx == INTERF && s->t[nv] == INTERF) ? 0.5f * (ex + s->eps[nv]) : 1.f;
                        dm += (int32_t)(wg * (a - fo[o]) * UNF);
                    } else fi[q] = fo[o];                            /* rebond */
                } else {
                    fi[q] = feq(q, 1.f, ux0, uy0) + feq(o, 1.f, ux0, uy0) - fo[o]; /* gaz : pression 1 */
                }
            }
            float r = 0, ux = 0, uy = 0;
            for (int q = 0; q < 9; q++) { r += fi[q]; ux += CX[q] * fi[q]; uy += CY[q] * fi[q]; }
            ux /= r; uy /= r;
            uy += gt;
            float v2 = ux * ux + uy * uy;
            if (v2 > v2max) v2max = v2;
            float k = v2 > 0.09f ? 0.3f / sqrtf(v2) : 1.f;        /* garde-fou de stabilité */
            ux *= k; uy *= k;
            for (int q = 0; q < 9; q++) D[FI(q, x, y)] = fi[q] + (feq(q, r, ux, uy) - fi[q]) * om;
            int32_t mx = (s->m[x] += dm);
            s->rho[x] = r;
            /* fraction de remplissage du pas suivant (tampon séparé : les
             * voisines lisent encore l'ancienne pendant cette passe) */
            s->epsn[x] = tx == FLUIDE ? 1.f : fminf(fmaxf(mx / (r * UNF), 0.f), 1.f);
            /* phase B fusionnée : interface remplie ou vidée ? */
            if (tx == INTERF) {
                uint8_t d = 0;
                if ((float)mx > (1.f + KAPPA) * r * UNF) d = REMPLIE;
                else if ((float)mx < -KAPPA * r * UNF) d = VIDEE;
                else {
                    /* Enfermée (sans gaz autour) : devient fluide, et son
                     * déficit de masse est pris aux interfaces voisines (C3).
                     * Sans voisine pour l'absorber, elle reste interface :
                     * sinon une cellule à moitié vide compterait pour un pixel
                     * plein et le volume visible gonflerait (vu sur la pluie). */
                    int gaz = 0;
                    for (int q = 1; q < 9; q++) gaz |= s->t[x + s->off[q]] == GAZ;
                    if (!gaz) d = REMPLIE;
                }
                s->drap[x] = d; conv += d != 0;
            }
        }
        s->ligne_eau[y] = (uint8_t)eau; s->ligne_conv[y] = conv != 0; total += conv;
    }
    s->cur ^= 1;
    float *e = s->eps; s->eps = s->epsn; s->epsn = e;
    s->v2max = v2max;
    return total;
}

#define POUR_LIGNES_CONV(y)                                                    \
    for (int y = 1; y < s->hp - 1; y++)                                         \
        if (!(s->ligne_conv[y - 1] | s->ligne_conv[y] | s->ligne_conv[y + 1])) continue; else

/* Cellules à moins d'une case d'une conversion (pres[x] != 0) ; les autres
 * sont sautées par paquets de 8. */
#define POUR_CELLULES(y, x)                                                     \
    POUR_LIGNES_CONV(y) for (int x = y * L + 1; x < y * L + L - 1; x++)         \
        if (!s->pres[x]) { uint64_t w_; memcpy(&w_, s->pres + x, 8); if (!w_) x += 7; continue; } else

/* ---- phase C : conversions de type et redistribution exacte de masse ---- */
static void phase_conversion(lbm *s) {
    const int L = s->L;
    float *F = s->f[s->cur];
    /* C0 : voisinage des conversions */
    #pragma omp parallel for schedule(dynamic, 8)
    POUR_LIGNES_CONV(y) for (int x = y * L + 1; x < y * L + L - 1; x++) {
        const uint8_t *d0 = s->drap + x - L - 1, *d1 = d0 + L, *d2 = d1 + L;
        s->pres[x] = d0[0] | d0[1] | d0[2] | d1[0] | d1[1] | d1[2] | d2[0] | d2[1] | d2[2];
    }
    /* C1 : nouveaux types */
    #pragma omp parallel for schedule(dynamic, 8)
    POUR_CELLULES(y, x) {
        uint8_t tx = s->t[x], d = s->drap[x], nt = tx;
        if (d == REMPLIE) nt = FLUIDE;
        else if (tx == GAZ || d == VIDEE) {
            int rempl = 0;
            for (int q = 1; q < 9; q++) rempl |= s->drap[x + s->off[q]] == REMPLIE;
            if (tx == GAZ) nt = rempl ? INTERF : GAZ;
            else nt = rempl ? INTERF : GAZ;      /* vidage annulé à côté d'un remplissage */
        }
        s->nt[x] = nt;
    }
    /* C2 : le fluide voisin d'une cellule vidée devient interface */
    #pragma omp parallel for schedule(dynamic, 8)
    POUR_CELLULES(y, x) {
        if (s->nt[x] != FLUIDE) continue;
        for (int q = 1; q < 9; q++) {
            int v = x + s->off[q];
            if (s->drap[v] == VIDEE && s->nt[v] == GAZ) { s->nt[x] = INTERF; break; }
        }
    }
    /* C3 : excédent de chaque cellule convertie et nombre de receveuses.
     * Une cellule vidée sans receveuse reste interface (la masse ne se perd pas). */
    for (int change = 1; change; ) {   /* se termine : nt ne fait que passer à INTERF */
        change = 0;
        #pragma omp parallel for schedule(dynamic, 8) reduction(|:change)
        POUR_CELLULES(y, x) {
            uint8_t d = s->drap[x];
            int32_t e = 0; int k = 0;
            if (d == REMPLIE && s->nt[x] != INTERF) e = s->m[x] - (int32_t)lrintf(s->rho[x] * UNF);
            else if (d == VIDEE && s->nt[x] == GAZ) e = s->m[x];
            if (e) {
                for (int q = 1; q < 9; q++) k += s->nt[x + s->off[q]] == INTERF;
                /* vidée, ou enfermée en déficit, sans receveuse : reste interface */
                if (k == 0 && (d == VIDEE || e < 0)) { s->garde[x] = 1; e = 0; change = 1; }
                else if (k == 0) e = 0;
            }
            s->exc[x] = e; s->nrec[x] = (uint8_t)k;
        }
        /* Les cellules qui restent interface changent de type après la passe :
         * pendant la passe, les voisines lisent encore l'ancien type, et le
         * résultat ne dépend pas de l'ordre des fils (issue #48). Le tour
         * suivant recompte les receveuses avec les nouveaux types. */
        if (change) {
            #pragma omp parallel for schedule(dynamic, 8)
            POUR_CELLULES(y, x) if (s->garde[x]) { s->garde[x] = 0; s->nt[x] = INTERF; }
        }
    }
    /* C4 : chaque receveuse rassemble sa part ; reste entier à la première
     * receveuse dans l'ordre des directions. exc n'est que lu ici : chaque
     * cellule écrit seulement sa propre masse. */
    #pragma omp parallel for schedule(dynamic, 8)
    POUR_CELLULES(y, x) {
        int32_t nm = s->m[x] - s->exc[x];
        if (s->nt[x] == INTERF)
            for (int q = 1; q < 9; q++) {
                int c = x - s->off[q];          /* donneuse c, avec x = c + c_q */
                int32_t e = s->exc[c];
                if (!e) continue;
                int k = s->nrec[c];
                int32_t part = e / k, reste = e - part * k;
                int premiere = 1;
                for (int p = 1; p < q; p++) if (s->nt[c + s->off[p]] == INTERF) { premiere = 0; break; }
                nm += part + (premiere ? reste : 0);
            }
        s->m[x] = nm;
    }
    /* C5 : une nouvelle cellule d'interface (ancien gaz) reçoit l'équilibre
     * de la moyenne de ses voisines d'eau. */
    #pragma omp parallel for schedule(dynamic, 8)
    POUR_CELLULES(y, x) {
        if (s->t[x] != GAZ || s->nt[x] != INTERF) continue;
        float r = 0, ux = 0, uy = 0; int k = 0;
        for (int q = 1; q < 9; q++) {
            int v = x + s->off[q];
            if (!est_eau(s->t[v])) continue;
            float rv = 0, jx = 0, jy = 0;
            for (int p = 0; p < 9; p++) { float a = F[FI(p, v, y + CY[q])]; rv += a; jx += CX[p] * a; jy += CY[p] * a; }
            r += rv; ux += jx / rv; uy += jy / rv; k++;
        }
        if (k) { r /= k; ux /= k; uy /= k; } else r = 1.f;
        for (int p = 0; p < 9; p++) F[FI(p, x, y)] = feq(p, r, ux, uy);
        s->rho[x] = r;
    }
    /* C6 : nouveaux types, fraction de remplissage, remise à zéro */
    #pragma omp parallel for schedule(dynamic, 8)
    POUR_CELLULES(y, x) {
        uint8_t t = s->nt[x];
        s->t[x] = t;
        s->exc[x] = 0; s->drap[x] = 0;
        s->eps[x] = t == FLUIDE ? 1.f : t == INTERF ? fminf(fmaxf(s->m[x] / (s->rho[x] * UNF), 0.f), 1.f) : 0.f;
    }
}

/* ---- phase D : sable et gouttes isolées, blocs de Margolus ---- */
static const uint8_t POIDS[5] = {0, 1, 1, 2, 255};

static inline void lbm_arrivee_grain(lbm *s, int i, int dx, int dy, int pilote) {
    ThermiqueGrain *grain = &s->thermique[i];
    if (s->pores && s->pores[i]) {
        sbx_deplacer_eau_portee(s->pores[i],dx,dy,s->g,s->pas_ca,pilote,&grain->vitesse,&grain->en_vol,
                                &grain->chaleur,&s->transport_lignes[i/s->L].energie);
    } else {
        grain->en_vol = 0;
        grain->vitesse.x = ((dx > 0) - (dx < 0)) / (double)s->ca_chaque;
        grain->vitesse.y = ((dy > 0) - (dy < 0)) / (double)s->ca_chaque;
        grain->vitesse.pas = s->pas_ca; grain->vitesse.capture = 0;
    }
}
static inline sbx_retained_transport_energy lbm_energie_transport(const lbm *s) {
    sbx_retained_transport_energy total = {0};
    if (!s->transport_lignes) return total;
    for (int y=0;y<s->hp;++y) {
        const sbx_retained_transport_energy e = s->transport_lignes[y].energie;
        total.potential += e.potential; total.kinetic += e.kinetic; total.thermal += e.thermal;
        total.carrier_work += e.carrier_work; total.external_work += e.external_work;
    }
    return total;
}

static inline void deplace_etat(lbm *s, const int ci[4], const int p[4]) {
    float *F = s->f[s->cur];
    uint8_t t[4]; int32_t m[4]; float r[4], e[4], f[4][9];
    const int L = s->L, y0 = ci[0] / L;
    if (s->thermique) {
        int32_t avant[4]; ThermiqueGrain grains[4];
        for (int k = 0; k < 4; ++k) { avant[k] = s->pores ? s->pores[ci[k]] : 0; grains[k] = s->thermique[ci[k]]; }
        for (int k = 0; k < 4; ++k) {
            int j = p[k];
            if (j == k) continue;
            if (s->pores) s->pores[ci[k]] = avant[j];
            s->thermique[ci[k]] = grains[j];
            if (s->t[ci[j]] == SABLE_L)
                lbm_arrivee_grain(s,ci[k],(k & 1) - (j & 1),(k >> 1) - (j >> 1),0);
        }
    }
    for (int k = 0; k < 4; k++) {
        int i = ci[k], yi = y0 + (k >> 1);
        t[k] = s->t[i]; m[k] = s->m[i]; r[k] = s->rho[i]; e[k] = s->eps[i];
        if (est_eau(t[k])) for (int q = 0; q < 9; q++) f[k][q] = F[FI(q, i, yi)];
    }
    for (int k = 0; k < 4; k++) {
        if (p[k] == k) continue;
        int i = ci[k], j = p[k], yi = y0 + (k >> 1);
        s->t[i] = t[j]; s->m[i] = m[j]; s->rho[i] = r[j]; s->eps[i] = e[j];
        if (est_eau(t[j])) for (int q = 0; q < 9; q++) F[FI(q, i, yi)] = f[j][q];
    }
}

/* Un grain mouillé qui s'enfonce dans la masse d'eau rend peu à peu sa masse
 * aux cellules fluides qu'il croise : leurs distributions sont mises à
 * l'échelle, leur densité monte un peu et la pression repousse l'eau vers la
 * surface. */
static inline void donne_au_fluide(lbm *s, int grain, int eau, int y) {
    const int L = s->L;
    float *F = s->f[s->cur];
    /* au plus 10 % de la cellule par passage : la densité reste proche de 1 */
    int32_t don = s->m[grain], plafond = (int32_t)(0.10f * UNF);
    if (don > plafond) don = plafond;
    if (don <= 0 || s->rho[eau] > 1.08f) return;
    float k = 1.f + don / (s->rho[eau] * UNF);
    for (int q = 0; q < 9; q++) F[FI(q, eau, y)] *= k;
    s->rho[eau] *= k;
    s->m[eau] += don;
    s->m[grain] -= don;
}

/* Un grain mouillé qui a du gaz dans son bloc y laisse l'eau qu'il porte, en
 * une goutte (au plus une cellule pleine, au repos). Dans un bloc qui bouge
 * (jet, pluie de sable), seulement à côté du grain ou dessous : l'eau quitte
 * le grain et tombe à côté, sans remonter le jet. Dans un bloc immobile (tas
 * sec), aussi dessus : l'eau se pose sur le tas au lieu de rester cachée dans
 * le sable. Le bloc est à ce fil : pas de course. */
static inline void egoutte(lbm *s, const int ci[4], int y, int dessus) {
    const int L = s->L;
    float *F = s->f[s->cur];
    for (int k = 0; k < 4; k++) {
        int g = ci[k];
        if (s->t[g] != SABLE_L || s->m[g] <= 0) continue;
        static const int ORDRE[4][3] = {{2, 3, 1}, {3, 2, 0}, {3, 0, 1}, {2, 1, 0}};
        for (int o = 0; o < 3; o++) {
            int j = ORDRE[k][o];
            if ((j >> 1) < (k >> 1) && !dessus) break;
            int c = ci[j];
            if (s->t[c] != GAZ) continue;
            int32_t m = s->m[g] < UN ? s->m[g] : UN;
            int yc = y + (j >> 1);
            for (int q = 0; q < 9; q++) F[FI(q, c, yc)] = feq(q, 1.f, 0.f, 0.f);
            s->t[c] = INTERF; s->rho[c] = 1.f; s->m[c] = m; s->eps[c] = m / UNF;
            s->m[g] -= m;
            break;
        }
    }
}

/* Grains mouillés (issue #14) : un grain de sable qui porte une masse d'eau
 * la répartit entre ses voisines d'interface de la même ligne ou de la ligne
 * du dessous (jamais au-dessus : l'eau ne doit pas remonter le jet) qui
 * bordent une masse d'eau (voisine fluide, pas un film le long du jet). Parts
 * entières, reste à la première dans l'ordre des directions comme en C4 : la
 * masse totale reste exacte. Une interface qui se remplit fait monter la
 * surface par les conversions habituelles. Sans receveuse, le grain garde la
 * masse et la porte en tombant. Deux passes « gather », parallèles. */
static inline int receveuse(const lbm *s, int c, int q) {
    int v = c + s->off[q];
    if (CY[q] < 0 || s->t[v] != INTERF) return 0;
    for (int p = 1; p < 9; p++) if (s->t[v + s->off[p]] == FLUIDE) return 1;
    return 0;
}
/* Sans interface voisine, un grain mouillé sous l'eau (au fond, dans le tas)
 * rend sa masse aux cellules fluides voisines peu denses, par petites parts
 * (PORE par voisine et par passe) mises à l'échelle de leurs distributions :
 * l'eau des pores rejoint la masse d'eau sans la comprimer. */
#define PORE ((int32_t)(0.05f * UNF))
static inline int fluide_receveuse(const lbm *s, int c, int q) {
    int v = c + s->off[q];
    return s->t[v] == FLUIDE && (s->mob[v] & 2);   /* densité lue avant les passes */
}
static void rend_eau_des_grains(lbm *s) {
    const int L = s->L;
    float *F = s->f[s->cur];
    long reste = 0;
    /* ligne_don : lignes où un grain donne ; les passes suivantes ne
     * regardent que ces lignes et leurs voisines */
    #pragma omp parallel for schedule(dynamic, 8) reduction(+:reste)
    for (int y = 1; y < s->hp - 1; y++) {
        uint8_t don = 0;
        if (s->act[y]) for (int x = y * L + 1; x < y * L + L - 1; x++) {
            if (s->t[x] != SABLE_L || !s->m[x]) continue;
            int k = 0;
            for (int q = 1; q < 9; q++) k += receveuse(s, x, q);
            if (k) { s->exc[x] = s->m[x]; s->nrec[x] = (uint8_t)k; don = 1; continue; }
            for (int q = 1; q < 9; q++) k += fluide_receveuse(s, x, q);
            if (k) {
                /* une masse négative (dette prise à une interface en cours de
                 * vidage) se rend de la même façon */
                int32_t e = s->m[x] > k * PORE ? k * PORE : s->m[x] < -k * PORE ? -k * PORE : s->m[x];
                s->exc[x] = e; s->nrec[x] = (uint8_t)(k | 0x80); don = 1;
                if (e != s->m[x]) reste++;
            } else reste++;
        }
        s->ligne_don[y] = don;
    }
    s->ligne_don[0] = s->ligne_don[s->hp - 1] = 0;
    #pragma omp parallel for schedule(dynamic, 8)
    for (int y = 1; y < s->hp - 1; y++)
        if (s->ligne_don[y - 1] | s->ligne_don[y] | s->ligne_don[y + 1]) for (int x = y * L + 1; x < y * L + L - 1; x++) {
            uint8_t t = s->t[x];
            if (t == SABLE_L) { s->m[x] -= s->exc[x]; continue; }
            if (!est_eau(t)) continue;
            int32_t recu = 0;
            for (int q = 1; q < 9; q++) {
                int c = x - s->off[q];          /* donneur c, avec x = c + c_q */
                int32_t e = s->exc[c];
                if (!e) continue;
                int fl = s->nrec[c] >> 7, k = s->nrec[c] & 0x7f;
                if (!(fl ? fluide_receveuse(s, c, q) : receveuse(s, c, q))) continue;
                int32_t part = e / k, r = e - part * k;
                int premiere = 1;
                for (int p = 1; p < q; p++)
                    if (fl ? fluide_receveuse(s, c, p) : receveuse(s, c, p)) { premiere = 0; break; }
                recu += part + (premiere ? r : 0);
            }
            if (!recu) continue;
            if (t == FLUIDE) {
                float k = 1.f + recu / (s->rho[x] * UNF);
                for (int q = 0; q < 9; q++) F[FI(q, x, y)] *= k;
                s->rho[x] *= k;
            }
            s->m[x] += recu;
            if (t == INTERF) s->eps[x] = fminf(fmaxf(s->m[x] / (s->rho[x] * UNF), 0.f), 1.f);
        }
    #pragma omp parallel for schedule(dynamic, 8)
    for (int y = 1; y < s->hp - 1; y++) if (s->ligne_don[y]) memset(s->exc + y * L, 0, sizeof(int32_t) * (size_t)L);
    s->mouilles = reste;
}
#undef PORE

/* Surface de l'eau autour de la colonne du grain g (issue #14) : on suit la
 * plus haute cellule d'eau colonne par colonne, jusqu'à PORTEE colonnes de
 * chaque côté, en traversant au plus 16 colonnes de sable (le jet, même
 * large) et en s'arrêtant au rivage ou à la roche. Renvoie la cellule
 * d'interface de surface d'une masse d'eau (voisine fluide, pas une goutte)
 * la plus basse (la plus proche à égalité, côté droit d'abord aux pas
 * pairs), ou -1. Au plus 16 colonnes visitées par colonne du monde et par
 * pas (budget_surface) : un nuage de sable et d'eau demanderait des milliers
 * de parcours. Budget épuisé : -2. */
#define PORTEE 512
static int surface_basse(lbm *s, int g) {
    const int L = s->L, gx = g % L, gy = g / L;
    int best = -1, bestRow = -1, first = (s->pas_ca & 2) ? 1 : -1;
    if (s->budget_surface <= 0) return -2;
    int row[2] = {gy, gy}, sable[2] = {0, 0}, ouvert[2] = {1, 1};
    for (int d = 1; d <= PORTEE && (ouvert[0] | ouvert[1]); d++)
        for (int k = 0; k < 2; k++) {
            if (!ouvert[k]) continue;
            if (--s->budget_surface < 0) return -2;
            int c = gx + (k ? -first : first) * d, r = row[k];
            if (c < 1 || c > s->w) { ouvert[k] = 0; continue; }
            uint8_t t = s->t[r * L + c];
            if (t == SABLE_L) { if (++sable[k] > 16) ouvert[k] = 0; continue; }
            sable[k] = 0;
            if (est_eau(t)) {
                while (r > 1 && est_eau(s->t[(r - 1) * L + c])) r--;
            } else if (t == GAZ) {
                while (r + 1 < s->hp - 1 && s->t[(r + 1) * L + c] == GAZ) r++;
                if (!est_eau(s->t[(r + 1) * L + c])) { ouvert[k] = 0; continue; }   /* rivage */
                r++;
            } else { ouvert[k] = 0; continue; }
            row[k] = r;
            int i = r * L + c;
            /* surface d'une masse d'eau (voisine fluide), pas une goutte */
            if (s->t[i] == INTERF && s->t[i - L] == GAZ && r > bestRow && (float)s->m[i] < s->rho[i] * UNF) {
                int masse = 0;
                for (int q = 1; q < 9 && !masse; q++) masse = s->t[i + s->off[q]] == FLUIDE;
                if (masse) { bestRow = r; best = i; }
            }
        }
    return best;
}
#undef PORTEE

/* Verse la masse des grains mouillés au point le plus bas de la surface
 * voisine ; sans surface reliée, dans le gaz juste au-dessus du grain. Passe séquentielle (lignes dans l'ordre) : déterministe, sans
 * course. Une interface trop pleine se convertit au pas suivant et fait
 * monter la surface à cet endroit ; le versement suivant va alors ailleurs,
 * et la nappe monte couche par couche. */
static void porte_a_la_surface(lbm *s) {
    const int L = s->L;
    for (int y = 1; y < s->hp - 1; y++) {
        if (!s->act[y]) continue;
        for (int x = y * L + 1; x < y * L + L - 1; x++) {
            if (s->t[x] != SABLE_L || s->m[x] == 0) continue;
            int v = surface_basse(s, x);
            if (v == -2) return;         /* budget épuisé : les grains gardent l'eau */
            if (v >= 0) {
                s->m[v] += s->m[x];
                s->m[x] = 0;
                s->eps[v] = fminf(fmaxf(s->m[v] / (s->rho[v] * UNF), 0.f), 1.f);
                continue;
            }
            /* Pas de surface reliée (paquet d'eau d'un nuage, grain enfoui
             * dans un tas) : l'eau remonte la colonne de sable jusqu'à la
             * première case qui n'est pas du sable. Dans le gaz, elle y forme
             * une goutte ; dans l'eau, elle s'y ajoute. Un grain enfoui ne
             * garde donc plus son eau (issue #48). */
            int c = x - L, yc = y - 1;
            while (s->t[c] == SABLE_L) { c -= L; yc--; }
            float *F = s->f[s->cur];
            if (s->t[c] == GAZ && s->m[x] > 0) {
                int32_t m = s->m[x] < UN ? s->m[x] : UN;
                for (int q = 0; q < 9; q++) F[FI(q, c, yc)] = feq(q, 1.f, 0.f, 0.f);
                s->t[c] = INTERF; s->rho[c] = 1.f; s->m[c] = m; s->eps[c] = m / UNF;
                s->m[x] -= m;
                s->ligne_eau[yc] = 1; s->ligne_ca[yc] = 1;
            } else if (s->t[c] == INTERF) {
                s->m[c] += s->m[x];
                s->m[x] = 0;
                s->eps[c] = fminf(fmaxf(s->m[c] / (s->rho[c] * UNF), 0.f), 1.f);
            } else if (s->t[c] == FLUIDE && s->rho[c] < 1.08f) {
                int32_t don = s->m[x], plafond = (int32_t)(0.10f * UNF);
                if (don > plafond) don = plafond;
                if (don < -plafond) don = -plafond;
                float k = 1.f + don / (s->rho[c] * UNF);
                for (int q = 0; q < 9; q++) F[FI(q, c, yc)] *= k;
                s->rho[c] *= k; s->m[c] += don; s->m[x] -= don;
            }
        }
    }
}

/* La case x est-elle dans la même nappe que les cases déjà servies par la
 * surface en cache ? Oui s'il existe un chemin d'eau et de sable jusqu'à l'une
 * d'elles : le long de la ligne de x (64 colonnes au plus de chaque côté, 16
 * colonnes de sable de suite au plus, comme surface_basse), puis en remontant
 * une colonne (16 lignes au plus) jusqu'à la dernière case servie de cette
 * colonne (relie). Ni la roche ni l'air ne relient : deux volumes étanches
 * peuvent occuper les mêmes colonnes (cloison en escalier), et deux bassins à
 * ciel ouvert séparés par une rive sèche ne communiquent que par l'air. Dans
 * le doute la destination est recalculée. */
static int meme_bassin(lbm *s, int x) {
    const int L = s->L, cx = x % L, y = x / L;
    for (int sens = -1; sens <= 1; sens += 2) {
        int sable = 0;
        for (int d = sens < 0 ? 0 : 1; d <= 64; d++) {
            int c = cx + sens * d;
            if (c < 1 || c > s->w) break;
            uint8_t t = s->t[y * L + c];
            if (t == ROCHE_L || t == GAZ) break;
            if (t == SABLE_L) { if (++sable > 16) break; } else sable = 0;
            int r = s->relie[c];
            if (r < 0 || y - r > 16) continue;
            int relie = 1;
            for (int z = r + 1; z < y && relie; z++) relie = s->t[z * L + c] != ROCHE_L && s->t[z * L + c] != GAZ;
            if (relie) { s->relie[cx] = y; return 1; }
        }
    }
    return 0;
}

/* Eau soulevée par le sable (issues #14 et #48). Quand un grain prend la place
 * d'une cellule d'eau par l'échange habituel, l'eau monte dans la case du
 * grain (marquée dans leve). Si cette case est au-dessus de la surface la
 * plus basse du bassin voisin (surface_basse), le sable est en train de
 * pomper l'eau vers le haut, grain après grain : sa masse va à cette surface
 * et la case devient du gaz, où le grain du dessus tombera. L'eau déplacée
 * par le sable se répartit ainsi sur la surface, comme le ferait la pression.
 * Passe séquentielle (lignes dans l'ordre) : déterministe. */
static void place_eau_soulevee(lbm *s) {
    const int L = s->L;
    int cache_v = -1, cache_x = 0;
    for (int y = 1; y < s->hp - 1; y++) {
        if (!s->ligne_leve[y]) continue;
        s->ligne_leve[y] = 0;
        for (int x = y * L + 1; x < y * L + L - 1; x++) {
            if (!s->leve[x]) continue;
            s->leve[x] = 0;
            if (!est_eau(s->t[x])) continue;
            /* Au-dessus de la surface du bassin : c'est la surface trouvée
             * autour du jet qui le dit, quelle que soit la largeur du jet et
             * même s'il y a de l'eau au-dessus de la case. Un jet dispersé
             * par le vol du sable est large et plein d'eau : chaque grain qui
             * le traverse remonte une case d'eau, plus vite que l'eau LBM ne
             * redescend, et une tour d'eau se dressait autour du jet. Les
             * anciens critères (jet de sable plein de moins de 16 cases, lame
             * d'eau de moins de 32) dépendaient de la taille du monde
             * (issue #48). La surface trouvée pour une case voisine sert
             * encore tant qu'elle n'est pas trop pleine : un parcours par
             * jet, pas par case. Seulement pour une case du même bassin
             * nappe que celles que cette surface a déjà servies
             * (meme_bassin) : l'eau ne doit pas changer de bassin. */
            int v = cache_v;
            if (v < 0 || abs(x % L - cache_x) > 64 || s->t[v] != INTERF || s->t[v - L] != GAZ ||
                (float)s->m[v] >= 3.f * s->rho[v] * UNF || !meme_bassin(s, x)) {
                v = surface_basse(s, x);
                cache_v = v; cache_x = x % L;
                for (int c = 0; c < L; c++) s->relie[c] = -1;
                s->relie[cache_x] = y;
            }
            if (v < 0 || v / L <= y + 1) continue;
            s->m[v] += s->m[x];
            s->eps[v] = fminf(fmaxf(s->m[v] / (s->rho[v] * UNF), 0.f), 1.f);
            s->t[x] = GAZ; s->m[x] = 0; s->eps[x] = 0.f;
            s->ligne_ca[y] = 1;
        }
    }
}

/* Air libre sur la ligne de la case a (issue #14) : au moins 10 cases de gaz
 * sur les 12 voisines (6 de chaque côté). Vrai juste au-dessus de la surface
 * d'un bassin, même avec le jet ; faux dans un mélange dense de sable et
 * d'eau. Ne lit que la ligne du bloc, traitée par le même fil. */
static inline int air_libre(const lbm *s, int a) {
    int n = 0;
    for (int d = 1; d <= 6; d++) n += (s->t[a - d] == GAZ) + (s->t[a + d] == GAZ);
    return n >= 10;
}

/* Eau prise dans un jet (issue #14) : sur la ligne de la cellule, la suite
 * de cases qui ne sont pas du gaz (sable, eau) est courte : moins de 16 cases,
 * bordée de gaz des deux côtés. C'est le cas d'un jet de sable, d'une goutte
 * ou du sommet d'une bosse, pas d'une masse d'eau, d'un mélange dense de sable
 * et d'eau ni d'eau enfermée (la roche compte comme fermée). Ne lit que la
 * ligne du bloc, traitée par le même fil. */
static inline int eau_a_l_air(const lbm *s, int b) {
    int n = 1;
    for (int sens = -1; sens <= 1; sens += 2)
        for (int d = 1; ; d++) {
            uint8_t t = s->t[b + sens * d];
            if (t == GAZ) break;
            if (t == ROCHE_L || ++n >= 16) return 0;
        }
    return 1;
}

/* Aléa du vol du sable : hachage (pas, position du bloc), sans état partagé,
 * même résultat quel que soit le nombre de fils (lowbias32, comme sim.h). */
static inline uint32_t hash_ca(uint32_t x) {
    x ^= x >> 16; x *= 0x7feb352du;
    x ^= x >> 15; x *= 0x846ca68bu;
    x ^= x >> 16;
    return x;
}
static inline uint32_t alea_ca(uint32_t sel, uint32_t indice) { return hash_ca(indice ^ sel); }

/* A wet ledge may close a shallow diagonal. Use exactly the same geometry
 * when deciding whether a column can transmit a load and when moving it. */
static inline uint8_t lbm_cohesion(const lbm *s, int i, int y) {
    const int L = s->L;
    if (!s->pores || s->pores[i] < CAPACITE_PORES / 4 ||
        s->t[i+L] != SABLE_L || s->pores[i+L] < CAPACITE_PORES / 4) return 0;
    uint8_t c = 0;
    if (y+2 >= s->hp-1 || s->t[i+2*L-1] >= SABLE_L) c |= 16;
    if (y+2 >= s->hp-1 || s->t[i+2*L+1] >= SABLE_L) c |= 32;
    return c;
}

/* The CA has no subcell catch-up or inter-grain collision solver. For its
 * bound-water kinetic stock the only immobile bed is a load path to rock
 * without a free sliding direction. Sand or liquid moving with a grain
 * cannot thermalise its absolute velocity. Read one geometry snapshot
 * between the two parallel phases; no thread reads a neighbour's mutable
 * flight flag. Per-column memoisation bounds the search in a tall stack. */
static void lbm_freiner_sur_sol(lbm *s) {
    const int L = s->L;
    int initialise = 0;
    for (int y=s->h; y>=1; --y) {
        if (!(s->act[y-1] | s->act[y] | s->act[y+1])) continue;
        LigneTransport *ligne = &s->transport_lignes[y];
        if (!ligne->fin) continue;
        if (!initialise) { memset(s->appui_colonne,0,(size_t)L*sizeof(int)); initialise=1; }
        for (int i=ligne->debut; i<=ligne->fin; ++i) {
            if (s->t[i]!=SABLE_L || !s->thermique[i].en_vol || s->t[i+L]<SABLE_L) continue;
            const int col=i-y*L, memo=s->appui_colonne[col], dernier=abs(memo);
            int j=i, r=y;
            while (j!=dernier && s->t[j]==SABLE_L && s->t[j+L]>=SABLE_L) {
                const uint8_t cohesion=lbm_cohesion(s,j,r);
                if ((!(cohesion & 16) && s->t[j-1]<SABLE_L && s->t[j+L-1]<SABLE_L) ||
                    (!(cohesion & 32) && s->t[j+1]<SABLE_L && s->t[j+L+1]<SABLE_L)) break;
                j+=L; ++r;
            }
            const int fixe=j==dernier ? memo>0 : s->t[j]==ROCHE_L;
            s->appui_colonne[col]=fixe ? i : -i;
            if (fixe) {
                ThermiqueGrain *grain=&s->thermique[i];
                sbx_arreter_eau_portee(s->pores[i],&grain->vitesse,&grain->en_vol,
                                       &grain->chaleur,&ligne->energie);
            }
        }
    }
}

/* Rend 1 si un pixel s'est déplacé à moins de 3 lignes d'une ligne d'eau. */
static int phase_ca(lbm *s) {
    const int L = s->L;
    /* Lignes à examiner : près de l'eau, ou près d'un déplacement au pas
     * précédent. Ailleurs rien ne peut avoir changé sous un grain. Quand
     * l'eau dort, rien ne bouge près d'elle : seulement près d'un déplacement. */
    if (s->dort) {
        int actif = 0;
        for (int y = 0; y < s->hp; y++) actif |= s->ligne_ca[y];
        if (!actif) { s->pas_ca++; return 0; }
        dilate(s, s->ligne_ca, 0, 3, 0, s->act);
    } else dilate(s, s->ligne_eau, s->ligne_ca, 4, 3, s->act);
    /* mobilité : sable, ou interface sans voisine fluide (goutte, filet),
     * seulement si une case plus légère est dessous ou en diagonale dessous */
    #pragma omp parallel for schedule(dynamic, 8)
    for (int y = 1; y < s->hp - 1; y++) {
        if (!(s->act[y - 1] | s->act[y] | s->act[y + 1])) continue;
        int debut=0, fin=0;
        for (int x = y * L + 1; x < y * L + L - 1; x++) {
            uint8_t t = s->t[x], mb = 0;
            if (t == SABLE_L || t == INTERF) {
                uint8_t w = POIDS[t];
                mb = POIDS[s->t[x + L - 1]] < w || POIDS[s->t[x + L]] < w || POIDS[s->t[x + L + 1]] < w;
                if (mb && t == INTERF)
                    for (int q = 1; q < 9; q++) if (s->t[x + s->off[q]] == FLUIDE) { mb = 0; break; }
            }
            /* bit 1 : cellule fluide peu dense, qui peut recevoir l'eau d'un
             * grain mouillé (rend_eau_des_grains) ; bit 2 : interface qui borde
             * une masse d'eau (voisine fluide), pas une goutte. Lus avant les
             * déplacements : pas de course entre blocs. */
            uint8_t bord = 0, bulle = 0;
            if (t == INTERF) for (int q = 1; q < 9; q++) if (s->t[x + s->off[q]] == FLUIDE) { bord = 1; break; }
            /* bit 3 : bulle, une interface sans gaz autour, sous une cellule
             * fluide. Elle ne peut ni se remplir ni se vider (aucune voisine
             * pour combler son déficit) : elle remonte d'une case par pas,
             * comme une bulle, jusqu'à la surface où elle se fond dans
             * l'interface. Sans cela elle restait prise dans l'eau pour
             * toujours, affichée comme un point d'air (issue #48). */
            if (t == INTERF && s->t[x - L] == FLUIDE) {
                bulle = 1;
                for (int q = 1; q < 9; q++) if (s->t[x + s->off[q]] == GAZ) { bulle = 0; break; }
            }
            const uint8_t cohesion = mb && t==SABLE_L ? lbm_cohesion(s,x,y) : 0;
            if (s->pores && t==SABLE_L && s->thermique[x].en_vol && s->t[x+L]>=SABLE_L) {
                if (!debut) debut=x;
                fin=x;
            }
            s->mob[x] = (uint8_t)(mb | (t == FLUIDE && s->rho[x] < 1.08f) << 1 |
                                  bord << 2 | bulle << 3 | cohesion);
        }
        if (s->pores) { s->transport_lignes[y].debut=debut; s->transport_lignes[y].fin=fin; }
    }
    if (s->pores) lbm_freiner_sur_sol(s);
    int o = (int)(s->pas_ca & 1u);
    const uint32_t sel = hash_ca(0x5ab1eu ^ s->sel_graine ^ hash_ca(s->pas_ca));
    long ech = 0;
    /* grains mouillés restés sans receveuse : réessai tous les 16 pas de sable */
    int mouille = s->mouilles != 0 && s->pas_ca % 16 == 0;
    long leves = 0;
    int pres_eau = 0;
    s->budget_surface = 16L * s->w;
    #pragma omp parallel for schedule(dynamic, 4) reduction(+:ech) reduction(|:mouille) reduction(+:leves) reduction(|:pres_eau)
    for (int y = o; y < s->hp - 1; y += 2) {
        int bouge = 0, leve = 0;
        if (!(s->act[y] | s->act[y + 1])) { s->ligne_ca[y] = 0; s->ligne_ca[y + 1] = 0; continue; }
        for (int x = y * L + o; x + 1 < y * L + L; x += 2) {
            int ci[4] = {x, x + 1, x + L, x + L + 1};
            if (!((s->mob[ci[0]] | s->mob[ci[1]] | s->mob[ci[2]] | s->mob[ci[3]]) & 9)) {
                if (s->mouilles) egoutte(s, ci, y, 1);
                continue;
            }
            int p[4] = {0, 1, 2, 3}, tmp;
#define WT(k) POIDS[s->t[ci[p[k]]]]
#define MB(k) (s->mob[ci[p[k]]] & 1)
#define SW(a, b) (tmp = p[a], p[a] = p[b], p[b] = tmp)
/* Un grain qui entre dans l'eau (issue #14). Dans la masse d'eau, dans de
 * l'eau enfermée et dans un mélange dense de sable et d'eau, l'eau remonte
 * dans la case libérée (besoin, issue #19). À la surface d'une nappe (interface qui
 * borde l'eau fluide) ou dans un jet de sable (eau_a_l_air), la case libérée
 * est dans l'air : y remonter l'eau ferait une bosse autour du jet, et le
 * grain suivant la remonterait encore, jusqu'en haut du jet. */
#define NAPPE(c) (s->t[ci[p[c]]] == INTERF && (s->mob[ci[p[c]]] & 4))
#define ENTRE(a, b) (s->t[ci[p[a]]] == SABLE_L && est_eau(s->t[ci[p[b]]]) && \
                     ((NAPPE(b) && air_libre(s, ci[a])) || eau_a_l_air(s, ci[p[b]])))
#define CEDE(b, c) (s->m[ci[p[c]]] += s->m[ci[p[b]]], \
                    s->m[ci[p[b]]] = 0, s->t[ci[p[b]]] = GAZ, s->eps[ci[p[b]]] = 0.f)
#define EMPORTE(a, b) (s->m[ci[p[a]]] += s->m[ci[p[b]]], mouille = 1, \
                       s->m[ci[p[b]]] = 0, s->t[ci[p[b]]] = GAZ, s->eps[ci[p[b]]] = 0.f)
#define DONNE(a, b) (s->t[ci[p[a]]] == SABLE_L && s->m[ci[p[a]]] && s->t[ci[p[b]]] == FLUIDE ? \
                     donne_au_fluide(s, ci[p[a]], ci[p[b]], y + (p[b] >> 1)) : (void)0)
/* Quand ENTRE, à la surface d'un bassin (nappe, air libre au-dessus), le
 * grain emporte la masse de la cellule d'eau (EMPORTE) et la case libérée
 * devient du gaz ; porte_a_la_surface verse ensuite cette masse au point le
 * plus bas de la surface voisine, comme l'eau réelle qui répartit le volume
 * déplacé sur toute sa surface. Ailleurs (jet, paquet d'eau en l'air), la
 * masse va d'abord à la voisine du bloc si elle borde une masse d'eau (CEDE),
 * sinon la cellule d'eau est poussée de côté dans le gaz du bloc, à la même
 * hauteur, d'où elle tombe (ROT) ; sinon le grain l'emporte. Une goutte
 * (interface sans voisine fluide) n'est jamais emportée : sans gaz à côté, le
 * grain prend sa place si elle est posée (tas, fond), et attend si elle tombe
 * encore. */
#define GOUTTE(b) (s->t[ci[p[b]]] == INTERF && !(s->mob[ci[p[b]]] & 4))
#define POSEE(b) (!(s->mob[ci[p[b]]] & 1))
/* a reçoit c, b reçoit a, c reçoit b */
#define ROT(a, b, c) (tmp = p[a], p[a] = p[c], p[c] = p[b], p[b] = tmp)
/* a : grain, b : eau sous lui, c : voisine de b sur sa ligne dans le bloc,
 * cote : c peut recevoir la goutte poussée de côté (chute verticale) */
#define TOMBE(a, b, c, cote) do {                                              \
                if (!ENTRE(a, b)) {                                             \
                    DONNE(a, b);                                                \
                    if (s->t[ci[p[a]]] == SABLE_L && est_eau(s->t[ci[p[b]]]))   \
                        s->leve[ci[a]] = 1, leve++;                             \
                    SW(a, b);                                                   \
                }                                                               \
                else if (NAPPE(b) && air_libre(s, ci[a])) { EMPORTE(a, b); SW(a, b); } \
                else if (!GOUTTE(b) && NAPPE(c)) { CEDE(b, c); SW(a, b); }      \
                else if ((cote) && WT(c) == 0) ROT(a, b, c);                   \
                else if (!GOUTTE(b)) { EMPORTE(a, b); SW(a, b); }               \
                else if (POSEE(b)) SW(a, b);                                    \
            } while (0)
            /* Vol du sable (règle de Margolus de l'issue #40) : un grain seul
             * en haut du bloc, sans rien de solide à côté, dessous ni en
             * diagonale, part en diagonale 1 fois sur 4 dans l'air et 3 fois
             * sur 4 dans l'eau. Le sable qui se détache d'une pile s'en
             * éloigne au lieu de tomber le long de la paroi : une tour
             * s'écroule vite et un jet se disperse. */
#define LIBRE(k) (s->t[ci[k]] < SABLE_L)
#define VOL(a, v, b, d) (s->t[ci[a]] == SABLE_L && MB(a) && LIBRE(v) && LIBRE(b) && LIBRE(d) && \
                         (int)(alea_ca(sel, (uint32_t)x) & 3u) < (s->t[ci[d]] == GAZ ? 1 : 3))
            if (VOL(0, 1, 2, 3)) TOMBE(0, 3, 2, 0);
            else if (VOL(1, 0, 3, 2)) TOMBE(1, 2, 3, 0);
            if (p[0] == 0 && p[1] == 1 && p[2] == 2) {
            if (MB(0) && WT(0) > WT(2)) TOMBE(0, 2, 3, 1);
            if (MB(1) && WT(1) > WT(3)) TOMBE(1, 3, 2, 1);
            if ((s->mob[ci[p[0]]] & (32 | 1)) == 1 && WT(0) > WT(3) && WT(0) > WT(1)) TOMBE(0, 3, 2, 0);
            else if ((s->mob[ci[p[1]]] & (16 | 1)) == 1 && WT(1) > WT(2) && WT(1) > WT(0)) TOMBE(1, 2, 3, 0);
            }
#undef LIBRE
#undef VOL
            /* bulles : la cellule du bas remonte sous une cellule fluide */
            if (p[0] == 0 && p[1] == 1 && p[2] == 2) {
                if ((s->mob[ci[2]] & 8) && s->t[ci[0]] == FLUIDE) SW(0, 2);
                if ((s->mob[ci[3]] & 8) && s->t[ci[1]] == FLUIDE) SW(1, 3);
            }
#undef WT
#undef MB
#undef SW
#undef ENTRE
#undef EMPORTE
#undef CEDE
#undef GOUTTE
#undef POSEE
#undef ROT
#undef TOMBE
#undef NAPPE
#undef DONNE
            if (p[0] != 0 || p[1] != 1 || p[2] != 2) { deplace_etat(s, ci, p); bouge = 1; ech++; }
            egoutte(s, ci, y, 0);
        }
        if (leve) { s->ligne_leve[y] = 1; leves += leve; }
        if (bouge)
            for (int d = -3; d <= 4; d++) { int z = y + d; if (z >= 0 && z < s->hp) pres_eau |= s->ligne_eau[z]; }
        /* une ligne marquée 2 par un dépôt reste marquée une phase de plus */
        s->ligne_ca[y] = (uint8_t)(bouge ? 1 : s->ligne_ca[y] > 1);
        s->ligne_ca[y + 1] = (uint8_t)(bouge ? 1 : s->ligne_ca[y + 1] > 1);
    }
    if (o) s->ligne_ca[0] = 0;
    s->ca_echanges += ech;
    if (leves) place_eau_soulevee(s);
    if (mouille) { porte_a_la_surface(s); rend_eau_des_grains(s); }
    /* réparation : une cellule fluide voisine du gaz devient interface */
    #pragma omp parallel for schedule(dynamic, 8)
    for (int y = 1; y < s->hp - 1; y++) {
        if (!(s->ligne_ca[y - 1] | s->ligne_ca[y] | s->ligne_ca[y + 1])) continue;
        for (int x = y * L + 1; x < y * L + L - 1; x++) {
            if (s->t[x] != FLUIDE) continue;
            for (int q = 1; q < 9; q++)
                if (s->t[x + s->off[q]] == GAZ) {
                    s->t[x] = INTERF;
                    s->eps[x] = fminf(fmaxf(s->m[x] / (s->rho[x] * UNF), 0.f), 1.f);
                    break;
                }
        }
    }
    s->pas_ca++;
    return pres_eau;
}

#ifdef LBM_PROFIL
#include <time.h>
static double lbm_t[3];
static double lbm_h(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec + t.tv_nsec * 1e-9; }
#define LBM_T(i, e) do { double t_ = lbm_h(); e; lbm_t[i] += lbm_h() - t_; } while (0)
#else
#define LBM_T(i, e) e
#endif
#define V_CALME 1e-3f    /* cellule par pas d'eau */
#define CALME_PAS 256
/* Réveille l'eau (dépôt de matière, changement de réglage). */
static void lbm_reveille(lbm *s) { s->dort = 0; s->calme = 0; }

/* Premier moment des populations de la cellule après le pas LBM. */
static SbxVitessePore lbm_vitesse_eau(const lbm *s, int i) {
    SbxVitessePore v = {0., 0., s->pas_ca};
    double r = 0.;
    for (int q = 0; q < 9; ++q) {
        double f = s->f[s->cur][fidx(s, q, i)];
        r += f; v.x += f * CX[q]; v.y += f * CY[q];
    }
    if (r > 0.) { v.x /= r; v.y /= r; }
    return v;
}

/* La masse m de Körner règle la fraction remplie ; les distributions portent
 * la densité et la vitesse intrinsèques de la phase liquide. En retirant un
 * volume à une cellule, l'eau libre restante garde donc sa vitesse et sa
 * densité. L'eau prélevée reste liée au grain lors des permutations suivantes. */
static void mouiller_face(lbm *s, int a, int b) {
    if (s->t[a] != SABLE_L) {
        if (s->t[b] != SABLE_L) return;
        const int tmp = a; a = b; b = tmp;
    }
    const int libre = s->t[b] != SABLE_L;
    int dy = a / s->L - b / s->L;
    if (libre && (!est_eau(s->t[b]) || s->m[b] <= 0)) return;
    /* Entre deux grains la différence de charge hydraulique peut favoriser
     * celui du bas même si les deux saturations sont proches. */
    if (!libre && s->pores[b] - s->pores[a] + dy * CAPACITE_PORES / SBX_HAUTEUR_CAPILLAIRE < 0.) {
        const int tmp = a; a = b; b = tmp; dy = -dy;
    }
    const int de = libre ? s->m[b] : s->pores[b];
    const int q = sbx_debit_pore(libre, de, s->pores[a], CAPACITE_PORES, dy, DEBIT_PORES);
    if (!q) return;
    SbxVitessePore vd = libre ? lbm_vitesse_eau(s, b) : sbx_vitesse_pore(s->thermique[b].vitesse, s->pas_ca);
    ThermiqueGrain *grain = &s->thermique[a];
    grain->vitesse = sbx_vitesse_pore(grain->vitesse, s->pas_ca);
    sbx_wetting_energy e = sbx_mouillage_contact(libre, de, s->pores[a], CAPACITE_PORES,
                                                 q, dy, s->g, vd, &grain->vitesse);
    grain->chaleur += e.thermal;
    sbx_ajouter_mouillage(&s->energie_mouillage, e);
    s->pores[a] += q;
    if (!libre) {
        s->pores[b] -= q;
    } else {
        s->m[b] -= q;
        s->t[b] = s->m[b] ? INTERF : GAZ;
        s->eps[b] = s->m[b] ? fminf(1.f, s->m[b] / (s->rho[b] * UNF)) : 0.f;
        if (!s->m[b]) {
            for (int k = 1; k < 9; ++k) {
                const int v = b + s->off[k];
                if (s->t[v] == FLUIDE) s->t[v] = INTERF;
            }
        }
        s->ligne_eau[b / s->L] = 1;
        lbm_reveille(s);
    }
    s->ligne_ca[a / s->L] = s->ligne_ca[b / s->L] = 2;
}

/* Une face sur quatre par pas de sable : toutes les faces cardinales sont
 * parcourues en quatre pas, sans propagation instantanée à travers un massif. */
static void mouiller_sable(lbm *s) {
    const int vertical = s->pas_ca & 1u, decalage = (s->pas_ca >> 1) & 1u;
    const int dx = !vertical, dy = vertical, voisin = dx + dy * s->L;
    for (int y = 1 + dy * decalage; y <= s->h - dy; y += 1 + dy)
        for (int x = 1 + dx * decalage; x <= s->w - dx; x += 1 + dx) {
            const int a = y * s->L + x;
            mouiller_face(s, a, a + voisin);
        }
}
/* Un pas d'eau (LBM). Sans effet quand l'eau dort. */
static void lbm_pas_eau(lbm *s) {
    if (s->dort) return;
    long k;
    LBM_T(0, k = phase_flux(s));
    if (k) { LBM_T(1, phase_conversion(s)); s->conv_pas++; }
    if (!k && s->v2max < V_CALME * V_CALME) s->calme++; else s->calme = 0;
    s->pas++;
}
/* Un pas de sable, de gouttes et de bulles (blocs de Margolus). */
static void lbm_pas_sable(lbm *s) {
    int pres;
    if (s->pores) mouiller_sable(s);
    LBM_T(2, pres = phase_ca(s));
    if (pres) lbm_reveille(s);
    else if (s->calme >= CALME_PAS) s->dort = 1;
}
/* Pas des prototypes : un pas d'eau, et un pas de sable tous les ca_chaque. */
static void lbm_pas(lbm *s) {
    lbm_pas_eau(s);
    if (s->dort ? 1 : s->pas % s->ca_chaque == 0) lbm_pas_sable(s);
}

/* Dépose un grain de sable dans une case de gaz sans masse d'eau (pinceau).
 * Rend 1 si le grain est posé. */
static int lbm_depose_sable(lbm *s, int x, int y) {
    if (x < 0 || y < 0 || x >= s->w || y >= s->h) return 0;
    int i = idx(s, x, y);
    if (s->t[i] != GAZ || s->m[i] != 0) return 0;
    s->t[i] = SABLE_L;
    /* 2 : la ligne reste à examiner pendant les deux phases des blocs. Dans
     * la première, le grain peut être en bas de son bloc, où il ne bouge pas. */
    s->ligne_ca[y + 1] = 2;
    return 1;
}

/* ---- mesures ---- */
/* Grille visible 0 air, 1 eau (fluide, ou interface remplie à moitié), 2 sable, 3 roche. */
static void lbm_matiere(const lbm *s, uint8_t *c) {
    for (int y = 0; y < s->h; y++)
        for (int x = 0; x < s->w; x++) {
            int i = idx(s, x, y);
            uint8_t t = s->t[i];
            c[y * s->w + x] = t == ROCHE_L ? 3 : t == SABLE_L ? 2 : (t == FLUIDE || (t == INTERF && s->eps[i] >= 0.5f)) ? 1 : 0;
        }
}
static int64_t lbm_masse_libre(const lbm *s) {
    int64_t t = 0;
    for (int i = 0; i < s->n; i++) t += s->m[i];
    return t;
}
static int64_t lbm_masse_retenue(const lbm *s) {
    int64_t t = 0;
    if (s->pores) for (int i = 0; i < s->n; ++i) t += s->pores[i];
    return t;
}
static int64_t lbm_masse(const lbm *s) {   /* somme exacte, en unités de UN */
    return lbm_masse_libre(s) + lbm_masse_retenue(s);
}
static long lbm_compte(const lbm *s, uint8_t type) {
    long k = 0;
    for (int i = 0; i < s->n; i++) k += s->t[i] == type;
    return k;
}
static int lbm_gaz_sans_masse(const lbm *s) {
    for (int i = 0; i < s->n; i++) if (!est_eau(s->t[i]) && s->t[i] != SABLE_L && s->m[i]) return 0;
    return 1;
}

#endif
