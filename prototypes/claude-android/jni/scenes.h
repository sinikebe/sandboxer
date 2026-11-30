/* Scènes de départ, dans une grille de sim.h. Les deux premières sont celles
 * du prototype PC (scene_demo, scene_active) ; la rupture de barrage reprend
 * celle des bancs de pression et du LBM, à l'échelle de la grille. */
#ifndef SCENES_H
#define SCENES_H
#include "../../claude/c/sim.h"
#include "moteurs.h"

static inline void scene_barrage(grille *g) {
    int w = g->w, h = g->h;
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++)
            *cellule(g, x, y) = y >= h - h / 12 ? SABLE : (x < w / 4 && y >= h / 4) ? EAU : AIR;
}

static inline void scene_remplir(grille *g, int scene) {
    if (scene == SCENE_ACTIVE) scene_active(g, 1);
    else if (scene == SCENE_BARRAGE) scene_barrage(g);
    else scene_demo(g);
}

static inline void grille_peindre(grille *g, int cx, int cy, int r, int m) {
    if (m < AIR || m > ROCHE) return;
    for (int y = cy - r; y <= cy + r; y++)
        for (int x = cx - r; x <= cx + r; x++)
            if (x >= 0 && y >= 0 && x < g->w && y < g->h && (x - cx) * (x - cx) + (y - cy) * (y - cy) <= r * r)
                *cellule(g, x, y) = (uint8_t)m;
}

static inline void grille_couleurs(grille *g, uint32_t *px) {
    for (int y = 0; y < g->h; y++) {
        const uint8_t *l = cellule(g, 0, y);
        uint32_t *o = px + (long)y * g->w;
        for (int x = 0; x < g->w; x++) o[x] = COULEURS[l[x] & 3];
    }
}

/* Un pas Margolus (table + saut des blocs inertes), lignes de blocs réparties
 * sur les fils du pool. Même résultat quel que soit le nombre de fils. */
typedef struct { grille *g; uint32_t sel; int o; } tache_pas;
static void tranche_pas(int id, int n, void *p) {
    tache_pas *t = (tache_pas *)p;
    grille *g = t->g; uint32_t sel = t->sel; int o = t->o;
    for (int y = o + 2 * id; y + 1 < g->hp; y += 2 * n) { CORPS_PAS_TABLE(1) }
}
static inline void pas_margolus(grille *g, uint32_t graine, uint32_t pas) {
    tache_pas t = { g, sel_du_pas(graine, pas), (int)(pas & 1u) };
    pool_executer(tranche_pas, &t);
}
#endif
