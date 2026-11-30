/* Outils communs aux moteurs Claude construits sur la grille de sim.h. */
#ifndef GRILLE_CLAUDE_H
#define GRILLE_CLAUDE_H
#include <stdlib.h>
#include <stdio.h>
#include "../../prototypes/claude/c/sim.h"
#include "sbx_moteur.h"

/* Sans OpenMP (web), la variante sur un fil donne exactement la même grille. */
#ifndef _OPENMP
#define pas_table_saut_mt pas_table_saut
#endif

static inline uint8_t *grille_creer(grille *g, const SbxScene *s) {
    uint8_t *mem = (uint8_t *)malloc((size_t)TAILLE_GRILLE(s->largeur, s->hauteur));
    if (!mem) return 0;
    grille_vide(g, s->largeur, s->hauteur, mem);
    for (int y = 0; y < s->hauteur; y++)
        for (int x = 0; x < s->largeur; x++)
            *cellule(g, x, y) = s->materiaux[(size_t)y * s->largeur + x] & 3;
    return mem;
}

static inline void grille_deposer(grille *g, int cx, int cy, int r, int m) {
    if (m < SBX_EAU || m > SBX_ROCHE) return;
    for (int y = cy - r; y <= cy + r; y++)
        for (int x = cx - r; x <= cx + r; x++)
            if (x >= 0 && y >= 0 && x < g->w && y < g->h &&
                (x - cx) * (x - cx) + (y - cy) * (y - cy) <= r * r && *cellule(g, x, y) == AIR)
                *cellule(g, x, y) = (uint8_t)m;
}

static inline void grille_materiaux(grille *g, uint8_t *sortie) {
    for (int y = 0; y < g->h; y++) {
        const uint8_t *l = cellule(g, 0, y);
        uint8_t *o = sortie + (size_t)y * g->w;
        for (int x = 0; x < g->w; x++) o[x] = l[x];
    }
}

static inline int grille_inspecter(grille *g, int x, int y, SbxPixel *p) {
    if (x < 0 || y < 0 || x >= g->w || y >= g->h) return 0;
    p->materiau = *cellule(g, x, y); p->a_etat = 0; p->temperature = 0; p->humidite = 0;
    return 1;
}
#endif
