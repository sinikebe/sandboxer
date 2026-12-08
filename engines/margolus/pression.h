/*
 * Passe de pression du prototype « Margolus + pression » (non définitif).
 *
 * Le cœur Margolus (../../claude/c/sim.h) ne déplace l'eau que d'une case par
 * pas, au hasard, et seulement en surface : un dôme d'eau s'aplatit par
 * diffusion, en un temps qui croît comme le carré de sa largeur. Cette passe
 * ajoute l'écoulement de masse qui manque.
 *
 * Idée : tous les pixels d'eau sont identiques, donc faire traverser la masse
 * d'eau à un volume revient à retirer un pixel de la surface haute d'une
 * nappe et à l'ajouter à un endroit libre plus bas de la même nappe. C'est le
 * principe des vases communicants : la pression se transmet à travers l'eau
 * connexe, quelle que soit sa forme (bassin, tube en U, dôme).
 *
 * Étapes d'une passe (une passe tous les `periode` pas Margolus) :
 *  1. étiqueter les nappes d'eau (composantes connexes en 4-voisinage) à partir
 *     des segments horizontaux d'eau de chaque ligne, avec une union-find : le
 *     coût suit le nombre de segments plus un balayage rapide (memchr) ;
 *  2. relever dans chaque nappe les sources (eau sous de l'air) et les
 *     destinations (air au-dessus d'une surface d'eau, ou air posé sur un
 *     appui au bout d'un segment d'eau) ;
 *  3. élaguer les candidats inutiles (gouttes en chute, nappes déjà planes),
 *     trier, puis dans chaque nappe apparier la source la plus haute avec la
 *     destination la plus basse, tant que la destination est strictement plus
 *     basse que la source et dans la limite d'un débit.
 * Chaque déplacement échange un pixel d'eau et un pixel d'air : les nombres de
 * pixels de chaque matériau sont conservés exactement. Chaque déplacement fait
 * baisser l'énergie potentielle de l'eau : la passe ne peut pas osciller.
 *
 * Parallélisme : les étapes 1 et 2 et l'élagage travaillent par bandes de
 * lignes, une par fil ; seules les unions entre bandes, le tri et
 * l'appariement (peu de données) restent sur un fil. Le résultat ne dépend
 * pas du nombre de fils : l'appariement se fait nappe par nappe et l'ordre
 * dans une nappe ne dépend que de la hauteur, de l'aléa et de la position.
 * L'aléa vient du même hachage que le cœur : le résultat est déterministe.
 */
#ifndef PRESSION_H
#define PRESSION_H

#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include "../common/blocks/sim.h"
#ifdef _OPENMP
#include <omp.h>
#endif

#define PRESSION_BANDES_MAX 64

typedef struct { int32_t x0, x1, y; } segment;

typedef struct {
    /* réglages */
    int periode;        /* une passe tous les `periode` pas Margolus */
    int debit_div;      /* débit max par nappe et par pas = pixels de surface / debit_div ;
                           une passe en déplace donc au plus surface * periode / debit_div (au moins 1) */
    int nbandes;        /* bandes de lignes, réparties dynamiquement entre les fils OpenMP */
    /* mémoire de travail */
    int L, hp, cap_ligne;           /* segments par ligne au plus : cap_ligne */
    segment *seg;                   /* indice d'un segment de la ligne y : y * cap_ligne + k */
    int32_t *parent, *fin;          /* union-find ; fin[y] = indice après le dernier segment de y */
    int32_t *h_src, *b_dst, *n_surf;/* par segment, puis par nappe (à l'indice de la racine) */
    uint64_t *src, *dst, *tmp;      /* candidats, rangés par bande */
    int32_t *cs, *cd;               /* segment de chaque candidat */
    int y0[PRESSION_BANDES_MAX + 1];
    int ns_b[PRESSION_BANDES_MAX], nd_b[PRESSION_BANDES_MAX];
    /* statistiques de la dernière passe */
    int nseg, nsrc, ndst, deplaces;
    /* facultatif (NULL par défaut, à fixer après pression_init) : reçoit pour
     * chaque déplacement l'indice de la source puis celui de la destination
     * (2 * ligne * hp entrées au plus), pour l'appelant qui porte un état par
     * pixel ou suit des tuiles actives */
    int32_t *journal;
} pression;

static inline int pression_init(pression *p, const grille *g, int periode, int debit_div, int nbandes) {
    memset(p, 0, sizeof *p);
    if (nbandes < 1) nbandes = 1;
    if (nbandes > PRESSION_BANDES_MAX) nbandes = PRESSION_BANDES_MAX;
    if (nbandes > g->h) nbandes = g->h;
    p->periode = periode; p->debit_div = debit_div; p->nbandes = nbandes;
    p->L = g->ligne; p->hp = g->hp; p->cap_ligne = g->ligne / 2 + 1;
    size_t ns = (size_t)p->hp * p->cap_ligne, n = (size_t)p->L * p->hp;
    p->seg = (segment *)malloc(sizeof(segment) * ns);
    p->parent = (int32_t *)malloc(sizeof(int32_t) * ns);
    p->h_src = (int32_t *)malloc(sizeof(int32_t) * ns);
    p->b_dst = (int32_t *)malloc(sizeof(int32_t) * ns);
    p->n_surf = (int32_t *)malloc(sizeof(int32_t) * ns);
    p->fin = (int32_t *)malloc(sizeof(int32_t) * p->hp);
    p->src = (uint64_t *)malloc(sizeof(uint64_t) * n);
    p->dst = (uint64_t *)malloc(sizeof(uint64_t) * n);
    p->tmp = (uint64_t *)malloc(sizeof(uint64_t) * n);
    p->cs = (int32_t *)malloc(sizeof(int32_t) * n);
    p->cd = (int32_t *)malloc(sizeof(int32_t) * n);
    /* bandes de lignes intérieures 1 .. hp-2, de hauteurs égales */
    for (int b = 0; b <= nbandes; b++) p->y0[b] = 1 + (int)((int64_t)(p->hp - 2) * b / nbandes);
    /* clés de tri : racine sur 21 bits, x et rang de hauteur sur 11 bits */
    return g->ligne <= 2048 && g->hp <= 2048 && ns < (1u << 21) && p->seg && p->parent &&
           p->h_src && p->b_dst && p->n_surf && p->fin && p->src && p->dst && p->tmp && p->cs && p->cd;
}
static inline void pression_libere(pression *p) {
    free(p->seg); free(p->parent); free(p->h_src); free(p->b_dst); free(p->n_surf); free(p->fin);
    free(p->src); free(p->dst); free(p->tmp); free(p->cs); free(p->cd);
}

static inline int32_t uf_racine(int32_t *par, int32_t i) {
    while (par[i] != i) { par[i] = par[par[i]]; i = par[i]; }
    return i;
}
/* La racine est toujours le plus petit indice : parent[i] <= i. */
static inline void uf_union(int32_t *par, int32_t a, int32_t b) {
    a = uf_racine(par, a); b = uf_racine(par, b);
    if (a < b) par[b] = a; else if (b < a) par[a] = b;
}

static inline uint64_t lit8(const uint8_t *q) { uint64_t v; memcpy(&v, q, 8); return v; }
#define UNS8 0x0101010101010101ull

/* Segments d'eau de la ligne y (lignes intérieures ; les bords sont de la roche). */
static inline void ligne_segments(pression *p, const grille *g, int y) {
    const int L = p->L;
    const uint8_t *l = g->c + (size_t)y * L;
    int32_t n = y * p->cap_ligne;
    int x = 1;
    for (;;) {
        const uint8_t *q = (const uint8_t *)memchr(l + x, EAU, (size_t)(L - 1 - x));
        if (!q) break;
        int x0 = (int)(q - l);
        x = x0;
        while (x + 8 <= L && lit8(l + x) == UNS8) x += 8;
        while (l[x] == EAU) x++;                /* s'arrête au plus tard sur la roche du bord */
        p->seg[n].x0 = x0; p->seg[n].x1 = x; p->seg[n].y = y;
        p->parent[n] = n;
        n++;
        if (x >= L - 1) break;
    }
    p->fin[y] = n;
}

/* Unions entre les segments de la ligne y et ceux de la ligne y - 1. */
static inline void ligne_unions(pression *p, int y) {
    int j = (y - 1) * p->cap_ligne, jfin = p->fin[y - 1];
    for (int i = y * p->cap_ligne; i < p->fin[y]; i++) {
        while (j < jfin && p->seg[j].x1 <= p->seg[i].x0) j++;
        for (int k = j; k < jfin && p->seg[k].x0 < p->seg[i].x1; k++) uf_union(p->parent, i, k);
    }
}

/* Candidats de la ligne y. Une passe tous les `periode` pas doit pouvoir faire
 * le travail de `periode` passes : chaque pixel de surface fournit jusqu'à
 * `periode` sources empilées (lui et l'eau juste dessous) et autant de
 * destinations empilées (l'air au-dessus) ; chaque bout de segment fournit
 * autant de destinations latérales (air posé sur un appui). Le tri fait
 * partir les sources du haut avant celles du dessous et remplir les
 * destinations du bas avant celles du dessus. Le bit 20 de x marque un pixel
 * de surface (sources, pour la mesure du niveau) ou une destination latérale,
 * dont la distance au segment suit à partir du bit 21. */
static inline void ligne_candidats(pression *p, const grille *g, int y, int *ns, int *nd, int cap,
                                   uint64_t *src, int32_t *cs, uint64_t *dst, int32_t *cd) {
    const int L = p->L, prof = p->periode;
    const uint8_t *l = g->c + (size_t)y * L, *bas = l + L;
    for (int i = y * p->cap_ligne; i < p->fin[y]; i++) {
        const segment s = p->seg[i];
        int h = 1 << 30, b = -1, nsurf = 0;
        if (*ns + (s.x1 - s.x0) * prof <= cap && *nd + (s.x1 - s.x0 + 2) * prof <= cap) {  /* sinon plein : rare */
            for (int x = s.x0; x < s.x1; x++) {
                if (l[x - L] != AIR) continue;
                nsurf++; h = y;
                for (int d = 0; d < prof && l[x + d * L] == EAU; d++) {
                    src[*ns] = (uint64_t)(y + d) << 32 | (uint32_t)x | (uint32_t)(d == 0) << 20; cs[(*ns)++] = i;
                }
                for (int d = 1; d <= prof && y - d >= 0 && l[x - d * L] == AIR; d++) {
                    dst[*nd] = (uint64_t)(y - d) << 32 | (uint32_t)x; cd[(*nd)++] = i;
                    if (y - d > b) b = y - d;
                }
            }
            for (int d = 0; d < prof && l[s.x0 - 1 - d] == AIR && bas[s.x0 - 1 - d] != AIR; d++) {
                dst[*nd] = (uint64_t)y << 32 | (uint32_t)(s.x0 - 1 - d) | 1u << 20 | (uint32_t)d << 21; cd[(*nd)++] = i; b = y;
            }
            for (int d = 0; d < prof && l[s.x1 + d] == AIR && bas[s.x1 + d] != AIR; d++) {
                dst[*nd] = (uint64_t)y << 32 | (uint32_t)(s.x1 + d) | 1u << 20 | (uint32_t)d << 21; cd[(*nd)++] = i; b = y;
            }
        }
        p->h_src[i] = h; p->b_dst[i] = b; p->n_surf[i] = nsurf;
    }
}

/* Étapes 1 et 2 sur toute la grille. Après l'appel, parent[i] est la racine
 * de chaque segment, et h_src / b_dst / n_surf, à l'indice d'une racine,
 * résument la nappe : surface la plus haute, destination la plus basse,
 * nombre de pixels de surface. */
static inline void pression_releve(pression *p, const grille *g) {
    const int B = p->nbandes;
    #pragma omp parallel for schedule(dynamic, 1) if (B > 1)
    for (int b = 0; b < B; b++) {
        int base = p->y0[b] * p->L, cap = (p->y0[b + 1] - p->y0[b]) * p->L;
        int ns = 0, nd = 0;
        for (int y = p->y0[b]; y < p->y0[b + 1]; y++) {
            ligne_segments(p, g, y);
            if (y > p->y0[b]) ligne_unions(p, y);   /* première ligne d'une bande : plus tard */
            ligne_candidats(p, g, y, &ns, &nd, cap, p->src + base, p->cs + base, p->dst + base, p->cd + base);
        }
        p->ns_b[b] = ns; p->nd_b[b] = nd;
    }
    /* unions entre bandes, puis aplatissement : parent[i] <= i, donc un seul
     * passage dans l'ordre suffit ; résumé de chaque nappe sur sa racine. */
    int nseg = 0;
    for (int b = 1; b < B; b++) ligne_unions(p, p->y0[b]);
    for (int y = 1; y < p->hp - 1; y++)
        for (int i = y * p->cap_ligne; i < p->fin[y]; i++) {
            int32_t r = p->parent[i] = p->parent[p->parent[i]];
            nseg++;
            if (r == i) continue;
            if (p->h_src[i] < p->h_src[r]) p->h_src[r] = p->h_src[i];
            if (p->b_dst[i] > p->b_dst[r]) p->b_dst[r] = p->b_dst[i];
            p->n_surf[r] += p->n_surf[i];
        }
    p->nseg = nseg;
}

/* Tri par base (11 bits par passe) de clés de 64 bits, sur les `bits` bits bas. */
static inline void tri_base(uint64_t *a, uint64_t *t, int n, int bits) {
    uint32_t h[2048];
    int passes = (bits + 10) / 11;
    for (int k = 0; k < passes; k++) {
        int dec = 11 * k;
        memset(h, 0, sizeof h);
        for (int i = 0; i < n; i++) h[(a[i] >> dec) & 2047]++;
        uint32_t s = 0;
        for (int b = 0; b < 2048; b++) { uint32_t c = h[b]; h[b] = s; s += c; }
        for (int i = 0; i < n; i++) t[h[(a[i] >> dec) & 2047]++] = a[i];
        uint64_t *e = a; a = t; t = e;
    }
    if (passes & 1) memcpy(t, a, sizeof(uint64_t) * n);   /* résultat dans le tableau d'origine */
}

/* Clé : racine (21 bits) | rang de hauteur (11) | aléa (16) | x (11) | 5 bits libres. */
#define CLE_X(k) ((int)(((k) >> 5) & 2047))
#define CLE_RACINE(k) ((int32_t)((k) >> 43))
#define CLE_RANG(k) ((int)(((k) >> 32) & 2047))

/* Une passe de pression complète. Retourne le nombre de pixels déplacés. */
static inline int pas_pression(pression *p, grille *g, uint32_t graine, uint32_t pas) {
    const int L = p->L, B = p->nbandes;
    const uint32_t sel = sel_du_pas(graine ^ 0x9e3779b9u, pas);
    pression_releve(p, g);
    /* élagage et clés, par bande : on ne garde qu'une source plus haute que
     * la destination la plus basse de sa nappe, et inversement. Les gouttes
     * en chute libre et les nappes déjà planes disparaissent ici. */
    #pragma omp parallel for schedule(dynamic, 1) if (B > 1)
    for (int b = 0; b < B; b++) {
        int base = p->y0[b] * L, ns = 0, nd = 0;
        uint64_t *src = p->src + base, *dst = p->dst + base;
        const int32_t *cs = p->cs + base, *cd = p->cd + base;
        for (int i = 0; i < p->ns_b[b]; i++) {
            uint32_t y = (uint32_t)(src[i] >> 32), x = (uint32_t)src[i] & 0xFFFFF;
            uint64_t r = (uint64_t)p->parent[cs[i]];
            if ((int32_t)y >= p->b_dst[r]) continue;
            uint64_t al = hash32(sel ^ (y * (uint32_t)L + x)) & 0xFFFF;
            src[ns++] = r << 43 | (uint64_t)y << 32 | al << 16 | (uint64_t)x << 5;
        }
        for (int i = 0; i < p->nd_b[b]; i++) {
            uint32_t y = (uint32_t)(dst[i] >> 32), x = (uint32_t)dst[i] & 0xFFFFF, lat = (uint32_t)dst[i] >> 20;
            uint64_t r = (uint64_t)p->parent[cd[i]];
            if ((int32_t)y <= p->h_src[r]) continue;
            uint64_t al = hash32(sel ^ (y * (uint32_t)L + x) ^ 0x5bd1e995u) & 0xFFFF;
            /* destinations latérales : la plus proche du segment d'abord, pour
             * que le front avance sans laisser de trou */
            if (lat) al = (uint64_t)((lat >> 1) < 15 ? (lat >> 1) : 15) << 12 | (al & 0xFFF);
            dst[nd++] = r << 43 | (uint64_t)(2047 - y) << 32 | al << 16 | (uint64_t)x << 5;
        }
        p->ns_b[b] = ns; p->nd_b[b] = nd;
    }
    /* regroupement des bandes, tri */
    int ns = 0, nd = 0;
    for (int b = 0; b < B; b++) {
        memmove(p->src + ns, p->src + p->y0[b] * L, sizeof(uint64_t) * p->ns_b[b]); ns += p->ns_b[b];
    }
    for (int b = 0; b < B; b++) {
        memmove(p->dst + nd, p->dst + p->y0[b] * L, sizeof(uint64_t) * p->nd_b[b]); nd += p->nd_b[b];
    }
    p->nsrc = ns; p->ndst = nd;
    p->deplaces = 0;
    if (ns == 0 || nd == 0) return 0;
    int rbits = 1; while ((1 << rbits) < p->hp * p->cap_ligne) rbits++;
    tri_base(p->src, p->tmp, ns, 43 + rbits);
    tri_base(p->dst, p->tmp, nd, 43 + rbits);
    /* appariement nappe par nappe */
    int deplaces = 0, i = 0, j = 0;
    while (i < ns && j < nd) {
        int32_t ri = CLE_RACINE(p->src[i]), rj = CLE_RACINE(p->dst[j]);
        if (ri < rj) { while (i < ns && CLE_RACINE(p->src[i]) == ri) i++; continue; }
        if (rj < ri) { while (j < nd && CLE_RACINE(p->dst[j]) == rj) j++; continue; }
        int i0 = i, j0 = j;
        while (i < ns && CLE_RACINE(p->src[i]) == ri) i++;
        while (j < nd && CLE_RACINE(p->dst[j]) == ri) j++;
        int lim = p->n_surf[ri] * p->periode / p->debit_div; if (lim < 1) lim = 1;
        for (int a = i0, b = j0; a < i && b < j && lim > 0; ) {
            int ys = CLE_RANG(p->src[a]), yd = 2047 - CLE_RANG(p->dst[b]);
            if (yd <= ys) break;                  /* plus rien à gagner dans cette nappe */
            uint8_t *cs = g->c + (size_t)ys * L + CLE_X(p->src[a]);
            uint8_t *cd = g->c + (size_t)yd * L + CLE_X(p->dst[b]);
            if (*cs != EAU) { a++; continue; }     /* garde-fous : une destination peut */
            if (*cd != AIR) { b++; continue; }     /* figurer plusieurs fois             */
            *cs = AIR; *cd = EAU;
            if (p->journal) {
                p->journal[2 * deplaces] = (int32_t)(cs - g->c);
                p->journal[2 * deplaces + 1] = (int32_t)(cd - g->c);
            }
            a++; b++; lim--; deplaces++;
        }
    }
    p->deplaces = deplaces;
    return deplaces;
}

/* ---- mesure du niveau ----
 * Pour chaque nappe d'au moins `min_pixels` pixels d'eau : dénivelé de la
 * surface libre = rangée de la surface la plus basse - rangée de la plus haute.
 * Retourne le plus grand dénivelé (0 = toutes les grandes nappes sont planes). */
static inline int pression_denivele(pression *p, grille *g, int min_pixels, int *nb_nappes) {
    pression_releve(p, g);
    size_t n = (size_t)p->hp * p->cap_ligne;
    int32_t *pix = (int32_t *)calloc(n, sizeof(int32_t)), *ymax = (int32_t *)malloc(sizeof(int32_t) * n);
    for (int y = 1; y < p->hp - 1; y++)
        for (int i = y * p->cap_ligne; i < p->fin[y]; i++) { pix[p->parent[i]] += p->seg[i].x1 - p->seg[i].x0; ymax[i] = -1; }
    for (int b = 0; b < p->nbandes; b++) {
        const uint64_t *src = p->src + (size_t)p->y0[b] * p->L;
        const int32_t *cs = p->cs + (size_t)p->y0[b] * p->L;
        for (int i = 0; i < p->ns_b[b]; i++) {
            if (!((src[i] >> 20) & 1)) continue;         /* pixels de surface seulement */
            int r = p->parent[cs[i]], y = (int)(src[i] >> 32);
            if (y > ymax[r]) ymax[r] = y;
        }
    }
    int pire = 0, nn = 0;
    for (int y = 1; y < p->hp - 1; y++)
        for (int i = y * p->cap_ligne; i < p->fin[y]; i++)
            if (p->parent[i] == i && pix[i] >= min_pixels && ymax[i] >= 0) {
                nn++;
                if (ymax[i] - p->h_src[i] > pire) pire = ymax[i] - p->h_src[i];
            }
    free(pix); free(ymax);
    if (nb_nappes) *nb_nappes = nn;
    return pire;
}

#endif
