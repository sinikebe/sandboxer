/*
 * Sable qui entre dans l'eau (issue #14), pour les moteurs Margolus.
 *
 * Dans un bloc 2 × 2, un grain qui tombe dans l'eau échange sa place avec
 * elle : l'eau monte d'une case. Quand le grain arrive d'un jet de sable, la
 * case qu'il quitte est dans l'air : l'eau y reste perchée, le grain suivant la
 * soulève encore, et l'eau, qui ne s'étale que lentement dans un moteur de
 * Margolus, forme un cône le long du jet.
 *
 * Après le pas de blocs, une passe séquentielle reprend ces cases : l'eau
 * soulevée dans l'air va au point le plus bas de la surface voisine (jusqu'à
 * PORTEE_SURFACE colonnes de chaque côté, en traversant le jet). Le jet
 * au-dessus de l'eau descend d'une case. Le bassin monte alors couche par
 * couche, comme de l'eau réelle. Sous l'eau (pile de sable immergée, nuage
 * qui coule), rien ne change.
 *
 * La passe ne fait que déplacer des cases : le nombre de chaque matériau est
 * conservé. Elle suit l'ordre des lignes puis des colonnes : même résultat sur
 * un ou plusieurs fils, et dans le moteur C++ margolus-etat.
 *
 * Vue sur une grille : m(x, y) = c[y * ligne + x], 0 <= x < w, 0 <= y < h.
 */
#ifndef SURFACE_H
#define SURFACE_H

#include "sim.h"

enum { PORTEE_SURFACE = 512, SABLE_TRAVERSE = 16, HAUTEUR_JET = 16 };

/* Limites de la passe. Un jet dans un bassin soulève l'eau en quelques
 * dizaines de cases par pas ; un nuage de sable et d'eau qui tombe ou du
 * sable qui coule dans tout un bassin, en des dizaines de milliers. Au-delà
 * d'un cas pour CAS_PAR_COLONNE colonnes du monde, la passe est sautée pour ce
 * pas, et au plus BUDGET_SURFACE colonnes par colonne du monde sont visitées
 * par pas. Dans les deux cas, l'eau reste où elle est, comme avant. */
enum { BUDGET_SURFACE = 16, CAS_PAR_COLONNE = 2 };

/* LEVE[s << 4 | aléa] : cases du haut du bloc (bit 0 : a, bit 1 : b) où l'eau
 * prend la place d'un grain. */
static uint8_t LEVE[4096];

static inline unsigned leve_bloc(uint32_t s, uint32_t r) {
    unsigned m = 0;
    if ((s & 3u) == SABLE && (r & 3u) == EAU) m |= 1u;
    if (((s >> 2) & 3u) == SABLE && ((r >> 2) & 3u) == EAU) m |= 2u;
    return m;
}

/* À appeler après construire_table(). */
static inline void construire_surface(void) {
    for (uint32_t i = 0; i < 4096; i++) LEVE[i] = (uint8_t)leve_bloc(i >> 4, TABLE[i]);
}

/* Point le plus bas de la surface autour de la colonne tx, en partant de la
 * ligne ty. Suit la plus haute ligne d'eau colonne par colonne : monte dans
 * l'eau, descend dans l'air, traverse au plus SABLE_TRAVERSE colonnes de
 * sable de suite (un jet, même large ou clairsemé : grains à la ligne suivie
 * ou en vol sous l'air), s'arrête sur la rive ou la roche. Rend l'indice de la case d'air au-dessus de l'eau
 * la plus basse (la plus proche à égalité), ou -1 (aussi quand *budget,
 * décompté à chaque colonne, est épuisé). */
static inline int surface_basse_vue(const uint8_t *c, int ligne, int w, int h,
                                    int tx, int ty, int premier, long *budget) {
    int meilleur = -1, ligneMeilleure = -1;
    int rang[2] = { ty, ty }, sable[2] = { 0, 0 }, ouvert[2] = { 1, 1 };
    for (int d = 1; d <= PORTEE_SURFACE && (ouvert[0] || ouvert[1]); d++)
        for (int k = 0; k < 2; k++) {
            if (!ouvert[k]) continue;
            if (--*budget < 0) return -1;
            const int x = tx + (k == 0 ? premier : -premier) * d;
            if (x < 0 || x >= w) { ouvert[k] = 0; continue; }
            int r = rang[k];
            const uint8_t m = c[r * ligne + x];
            if (m == SABLE) {
                if (++sable[k] > SABLE_TRAVERSE) ouvert[k] = 0;
                continue;
            }
            if (m == EAU) {
                while (r > 0 && c[(r - 1) * ligne + x] == EAU) r--;
            } else if (m == AIR) {
                while (r + 1 < h && c[(r + 1) * ligne + x] == AIR) r++;
                if (r + 1 < h && c[(r + 1) * ligne + x] == SABLE) {
                    /* Un grain en vol sous l'air, ou la rive : colonne de sable. */
                    if (++sable[k] > SABLE_TRAVERSE) ouvert[k] = 0;
                    continue;
                }
                if (r + 1 >= h || c[(r + 1) * ligne + x] != EAU) { ouvert[k] = 0; continue; }
                r++;
            } else {
                ouvert[k] = 0;
                continue;
            }
            sable[k] = 0;
            rang[k] = r;
            if (r > 0 && c[(r - 1) * ligne + x] == AIR && r > ligneMeilleure) {
                ligneMeilleure = r;
                meilleur = (r - 1) * ligne + x;
            }
        }
    return meilleur;
}

/* L'eau en (x, y) vient de prendre la place d'un grain. Si la colonne au-dessus
 * d'elle n'est que du sable jusqu'à l'air (le jet, à HAUTEUR_JET cases au
 * plus), l'eau va au point le plus bas de la surface voisine et le jet descend
 * d'une case : *haut reçoit la ligne de la case du jet qui devient de l'air.
 * Rend l'indice de la case d'air où va l'eau, ou -1 si elle reste là : sous
 * l'eau, loin de tout bassin, ou sans surface pas plus haute que le jet. */
static inline int destination_eau_soulevee(const uint8_t *c, int ligne, int w, int h,
                                           int x, int y, uint32_t sel, int *haut, long *budget) {
    if (c[y * ligne + x] != EAU || *budget <= 0) return -1;
    int r = y - 1;
    for (; r >= 0; r--) {
        const uint8_t m = c[r * ligne + x];
        if (m == AIR) break;
        if (m != SABLE || r == y - HAUTEUR_JET) return -1;
    }
    *haut = r + 1 < y ? r + 1 : y;
    /* Le bassin : de l'eau à côté, ou sous le grain. */
    int bassin = (x > 0 && c[y * ligne + x - 1] == EAU) || (x + 1 < w && c[y * ligne + x + 1] == EAU);
    for (int b = y + 1; !bassin && b < h && b <= y + HAUTEUR_JET; b++) {
        const uint8_t m = c[b * ligne + x];
        if (m == EAU) bassin = 1;
        else if (m != SABLE) break;
    }
    if (!bassin) return -1;
    const int cote = (hash32((uint32_t)(y * w + x) ^ sel) & 1u) ? 1 : -1;
    const int d = surface_basse_vue(c, ligne, w, h, x, y, cote, budget);
    return d >= 0 && d / ligne >= *haut ? d : -1;
}

static inline uint32_t sel_surface(uint32_t graine, uint32_t pas) {
    return sel_du_pas(graine, pas) ^ 0x9e3779b9u;
}

/* Passe séquentielle sur la grille de sim.h. leve (ligne * hp octets) marque
 * les cases où l'eau a pris la place d'un grain ; lignes (hp octets), les
 * lignes de blocs qui en ont ; cas, leur nombre. Les deux sont remis à zéro. */
static inline void placer_eau_soulevee(grille *g, uint32_t graine, uint32_t pas,
                                       uint8_t *leve, uint8_t *lignes, long cas) {
    const uint32_t sel = sel_surface(graine, pas);
    uint8_t *c0 = cellule(g, 0, 0);
    long budget = (long)BUDGET_SURFACE * g->w;
    const int sauter = cas * CAS_PAR_COLONNE > g->w;
    for (int y = 1; y <= g->h; y++) {
        if (!lignes[y]) continue;
        lignes[y] = 0;
        uint8_t *l = leve + y * g->ligne;
        if (sauter) { __builtin_memset(l, 0, (size_t)g->ligne); continue; }
        for (int x = 1; x <= g->w; x++) {
            /* Sauter 8 cases sans marque d'un coup. */
            if (!(x & 7)) {
                uint64_t mot;
                while (x + 8 <= g->w && (__builtin_memcpy(&mot, l + x, 8), mot == 0)) x += 8;
            }
            if (!l[x]) continue;
            leve[y * g->ligne + x] = 0;
            int haut;
            const int d = destination_eau_soulevee(c0, g->ligne, g->w, g->h, x - 1, y - 1, sel, &haut, &budget);
            if (d < 0) continue;
            /* Rotation : l'eau va en d, le jet descend d'une case, l'air de d
             * prend la place du haut du jet. */
            c0[d] = EAU;
            for (int r = y - 1; r > haut; r--) c0[r * g->ligne + x - 1] = SABLE;
            c0[haut * g->ligne + x - 1] = AIR;
        }
    }
}

/* Pas de référence (règle bloc par bloc) suivi de la passe de surface. */
static inline void pas_reference_surface(grille *g, uint32_t graine, uint32_t pas,
                                         uint8_t *leve, uint8_t *lignes) {
    int o = (int)(pas & 1u);
    uint32_t sel = sel_du_pas(graine, pas);
    long cas = 0;
    for (int y = o; y + 1 < g->hp; y += 2) {
        uint8_t *l0 = g->c + y * g->ligne, *l1 = l0 + g->ligne;
        for (int x = o; x + 1 < g->ligne; x += 2) {
            uint32_t s = l0[x] | l0[x + 1] << 2 | l1[x] << 4 | l1[x + 1] << 6;
            regle_bloc(l0 + x, l0 + x + 1, l1 + x, l1 + x + 1,
                       alea_bloc(sel, (uint32_t)(y * g->ligne + x)));
            uint32_t r = l0[x] | l0[x + 1] << 2 | l1[x] << 4 | l1[x + 1] << 6;
            unsigned m = leve_bloc(s, r);
            if (m & 1u) leve[y * g->ligne + x] = 1, cas++;
            if (m & 2u) leve[y * g->ligne + x + 1] = 1, cas++;
            if (m) lignes[y] = 1;
        }
    }
    placer_eau_soulevee(g, graine, pas, leve, lignes, cas);
}

/* Table + saut des blocs inertes, puis la passe de surface. Avec OpenMP, les
 * lignes de blocs se répartissent sur les fils : chaque ligne n'écrit que ses
 * propres marques. */
static inline void pas_table_surface(grille *g, uint32_t graine, uint32_t pas,
                                     uint8_t *leve, uint8_t *lignes) {
    int o = (int)(pas & 1u);
    uint32_t sel = sel_du_pas(graine, pas);
    long cas = 0;
#ifdef _OPENMP
    #pragma omp parallel for schedule(static) reduction(+:cas)
#endif
    for (int y = o; y < g->hp - 1; y += 2) {
        uint8_t *l0 = g->c + y * g->ligne, *l1 = l0 + g->ligne;
        int marque = 0;
        for (int x = o; x + 1 < g->ligne; x += 2) {
            uint32_t s = l0[x] | l0[x + 1] << 2 | l1[x] << 4 | l1[x + 1] << 6;
            if (INERTE[s]) continue;
            uint32_t i = s << 4 | alea_bloc(sel, (uint32_t)(y * g->ligne + x));
            uint32_t r = TABLE[i];
            l0[x] = r & 3; l0[x + 1] = (r >> 2) & 3;
            l1[x] = (r >> 4) & 3; l1[x + 1] = (uint8_t)(r >> 6);
            if (LEVE[i]) {
                if (LEVE[i] & 1u) leve[y * g->ligne + x] = 1, cas++;
                if (LEVE[i] & 2u) leve[y * g->ligne + x + 1] = 1, cas++;
                marque = 1;
            }
        }
        if (marque) lignes[y] = 1;
    }
    placer_eau_soulevee(g, graine, pas, leve, lignes, cas);
}

#endif
