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
 *    case, comme dans besoin.md.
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

#include <math.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

enum { GAZ = 0, INTERF = 1, FLUIDE = 2, SABLE_L = 3, ROCHE_L = 4 };
enum { REMPLIE = 1, VIDEE = 2 };
#define UN (1 << 20)
#define UNF ((float)UN)
#define KAPPA 1e-3f

static const int CX[9] = {0, 1, 0, -1, 0, 1, -1, -1, 1};
static const int CY[9] = {0, 0, 1, 0, -1, 1, 1, -1, -1}; /* y vers le bas */
static const int OPP[9] = {0, 3, 4, 1, 2, 7, 8, 5, 6};
static const float W9[9] = {4.f / 9, 1.f / 9, 1.f / 9, 1.f / 9, 1.f / 9,
                            1.f / 36, 1.f / 36, 1.f / 36, 1.f / 36};

typedef struct {
    int w, h, L, hp, n;  /* monde w × h, bord d'une cellule de roche, ligne L = w + 2 */
    int off[9];          /* décalage mémoire de la voisine x + c_q */
    uint8_t *t, *nt, *drap, *pres, *mob, *ligne_conv, *ligne_ca, *ligne_eau, *act;
    int32_t *m, *exc;
    uint8_t *nrec;
    float *rho, *eps, *epsn, *f[2];
    int cur;
    float g, tau;
    int ca_chaque;       /* pas de sable tous les ca_chaque pas LBM */
    uint32_t pas;
    /* compteurs de diagnostic */
    long conv_pas, ca_echanges;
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
    s->m = calloc(n, 4); s->exc = calloc(n, 4); s->nrec = calloc(n, 1);
    s->rho = calloc(n, 4); s->eps = calloc(n, 4); s->epsn = calloc(n, 4);
    s->f[0] = calloc((size_t)9 * n, 4); s->f[1] = calloc((size_t)9 * n, 4);
    s->g = g; s->tau = tau; s->ca_chaque = 1;
}
static void lbm_libere(lbm *s) {
    free(s->t); free(s->nt); free(s->drap); free(s->pres); free(s->mob); free(s->ligne_conv); free(s->ligne_ca); free(s->ligne_eau); free(s->act);
    free(s->m); free(s->exc); free(s->nrec); free(s->rho); free(s->eps); free(s->epsn); free(s->f[0]); free(s->f[1]);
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
            s->t[idx(s, x, y)] = v == 2 ? SABLE_L : v == 1 ? FLUIDE : GAZ;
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
    s->cur = 0; s->pas = 0;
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
 * Mêmes calculs que le cas général, sans branche, vectorisé sur x. */
static void noyau_coeur(const lbm *s, const float *restrict S, float *restrict D, int y, int a, int b,
                        float om, float gt) {
    const int L = s->L;
    const float *restrict src[9], *restrict own[9];
    float *restrict dst[9];
    for (int q = 0; q < 9; q++) {
        src[q] = S + FI(q, -s->off[q], y - CY[q]);   /* f_q de la voisine x - c_q */
        own[q] = S + FI(q, 0, y);
        dst[q] = D + FI(q, 0, y);
    }
    int32_t *restrict m = s->m;
    float *restrict rho = s->rho, *restrict epsn = s->epsn;
    #pragma omp simd
    for (int x = a; x < b; x++) {
        float fi[9];
        int32_t dm = 0;
        fi[0] = own[0][x];
        for (int q = 1; q < 9; q++) {
            fi[q] = src[q][x];
            dm += (int32_t)((fi[q] - own[OPP[q]][x]) * UNF);
        }
        float r = 0, ux = 0, uy = 0;
        for (int q = 0; q < 9; q++) { r += fi[q]; ux += CX[q] * fi[q]; uy += CY[q] * fi[q]; }
        ux /= r; uy /= r;
        uy += gt;
        float v2 = ux * ux + uy * uy;
        float k = v2 > 0.09f ? 0.3f / sqrtf(v2) : 1.f;
        ux *= k; uy *= k;
        for (int q = 0; q < 9; q++) dst[q][x] = fi[q] + (feq(q, r, ux, uy) - fi[q]) * om;
        m[x] += dm;
        rho[x] = r;
        epsn[x] = 1.f;
    }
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
    /* l'eau se déplace d'au plus deux lignes par pas (conversion + goutte) */
    dilate(s, s->ligne_eau, 0, 2, 0, s->act);
    #pragma omp parallel for schedule(dynamic, 4) reduction(+:total)
    for (int y = 1; y < s->hp - 1; y++) {
        int eau = 0, conv = 0;
        if (!s->act[y]) { s->ligne_eau[y] = 0; s->ligne_conv[y] = 0; continue; }
        for (int x = y * L + 1; x < y * L + L - 1; x++) {
            uint8_t tx = s->t[x];
            if (!est_eau(tx)) continue;
            eau = 1;
            if (coeur(s, x)) {
                int b = x + 1;
                while (b < y * L + L - 1 && coeur(s, b)) b++;
                noyau_coeur(s, S, D, y, x, b, om, gt);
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
                    fi[q] = fo[o];                                   /* rebond */
                } else {
                    fi[q] = feq(q, 1.f, ux0, uy0) + feq(o, 1.f, ux0, uy0) - fo[o]; /* gaz : pression 1 */
                }
            }
            float r = 0, ux = 0, uy = 0;
            for (int q = 0; q < 9; q++) { r += fi[q]; ux += CX[q] * fi[q]; uy += CY[q] * fi[q]; }
            ux /= r; uy /= r;
            uy += gt;
            float v2 = ux * ux + uy * uy;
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
    for (int iter = 0, change = 1; change && iter < 8; iter++) {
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
                if (k == 0 && (d == VIDEE || e < 0)) { s->nt[x] = INTERF; e = 0; change = 1; }
                else if (k == 0) e = 0;
            }
            s->exc[x] = e; s->nrec[x] = (uint8_t)k;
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

static inline void deplace_etat(lbm *s, const int ci[4], const int p[4]) {
    float *F = s->f[s->cur];
    uint8_t t[4]; int32_t m[4]; float r[4], e[4], f[4][9];
    const int L = s->L, y0 = ci[0] / L;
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

static void phase_ca(lbm *s) {
    const int L = s->L;
    /* Lignes à examiner : près de l'eau, ou près d'un déplacement au pas
     * précédent. Ailleurs rien ne peut avoir changé sous un grain. */
    dilate(s, s->ligne_eau, s->ligne_ca, 4, 3, s->act);
    /* mobilité : sable, ou interface sans voisine fluide (goutte, filet),
     * seulement si une case plus légère est dessous ou en diagonale dessous */
    #pragma omp parallel for schedule(dynamic, 8)
    for (int y = 1; y < s->hp - 1; y++) {
        if (!(s->act[y - 1] | s->act[y] | s->act[y + 1])) continue;
        for (int x = y * L + 1; x < y * L + L - 1; x++) {
            uint8_t t = s->t[x], mb = 0;
            if (t == SABLE_L || t == INTERF) {
                uint8_t w = POIDS[t];
                mb = POIDS[s->t[x + L - 1]] < w || POIDS[s->t[x + L]] < w || POIDS[s->t[x + L + 1]] < w;
                if (mb && t == INTERF)
                    for (int q = 1; q < 9; q++) if (s->t[x + s->off[q]] == FLUIDE) { mb = 0; break; }
            }
            s->mob[x] = mb;
        }
    }
    int o = (int)(s->pas / s->ca_chaque & 1u);
    long ech = 0;
    #pragma omp parallel for schedule(dynamic, 4) reduction(+:ech)
    for (int y = o; y < s->hp - 1; y += 2) {
        int bouge = 0;
        if (!(s->act[y] | s->act[y + 1])) { s->ligne_ca[y] = 0; s->ligne_ca[y + 1] = 0; continue; }
        for (int x = y * L + o; x + 1 < y * L + L; x += 2) {
            int ci[4] = {x, x + 1, x + L, x + L + 1};
            if (!(s->mob[ci[0]] | s->mob[ci[1]] | s->mob[ci[2]] | s->mob[ci[3]])) continue;
            int p[4] = {0, 1, 2, 3}, tmp;
#define WT(k) POIDS[s->t[ci[p[k]]]]
#define MB(k) s->mob[ci[p[k]]]
#define SW(a, b) (tmp = p[a], p[a] = p[b], p[b] = tmp)
            if (MB(0) && WT(0) > WT(2)) SW(0, 2);
            if (MB(1) && WT(1) > WT(3)) SW(1, 3);
            if (MB(0) && WT(0) > WT(3) && WT(0) > WT(1)) SW(0, 3);
            else if (MB(1) && WT(1) > WT(2) && WT(1) > WT(0)) SW(1, 2);
#undef WT
#undef MB
#undef SW
            if (p[0] != 0 || p[1] != 1 || p[2] != 2) { deplace_etat(s, ci, p); bouge = 1; ech++; }
        }
        s->ligne_ca[y] = (uint8_t)bouge;
        s->ligne_ca[y + 1] = (uint8_t)bouge;
    }
    if (o) s->ligne_ca[0] = 0;
    s->ca_echanges += ech;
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
}

static void lbm_pas(lbm *s) {
    long k = phase_flux(s);
    if (k) { phase_conversion(s); s->conv_pas++; }
    if (s->pas % s->ca_chaque == 0) phase_ca(s);
    s->pas++;
}

/* ---- mesures ---- */
/* Grille visible 0 air, 1 eau (fluide, ou interface remplie à moitié), 2 sable. */
static void lbm_matiere(const lbm *s, uint8_t *c) {
    for (int y = 0; y < s->h; y++)
        for (int x = 0; x < s->w; x++) {
            int i = idx(s, x, y);
            uint8_t t = s->t[i];
            c[y * s->w + x] = t == SABLE_L ? 2 : (t == FLUIDE || (t == INTERF && s->eps[i] >= 0.5f)) ? 1 : 0;
        }
}
static int64_t lbm_masse(const lbm *s) {   /* somme exacte, en unités de UN */
    int64_t t = 0;
    for (int i = 0; i < s->n; i++) t += s->m[i];
    return t;
}
static long lbm_compte(const lbm *s, uint8_t type) {
    long k = 0;
    for (int i = 0; i < s->n; i++) k += s->t[i] == type;
    return k;
}
static int lbm_gaz_sans_masse(const lbm *s) {
    for (int i = 0; i < s->n; i++) if (!est_eau(s->t[i]) && s->m[i]) return 0;
    return 1;
}

#endif
