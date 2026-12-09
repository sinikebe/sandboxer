#ifndef SBX_APPUI_GRAINS_H
#define SBX_APPUI_GRAINS_H
#include "sbx_interne.h"
#include "volumes_cellules.h"
#include <math.h>

/* Plastic shear of a side-view bed. The contact displaces whole grains along
 * a connected row. Outside the shoe the last grains rise into the lowest
 * open pocket. Water occupying that pocket returns through the same chain.
 * Nothing crosses rock, an occupied site or an unsupported gap. */
enum { SBX_CISAILLEMENT = 12, SBX_BOURRELET = 3, SBX_TASSEMENT_MAX = 4 };
typedef struct {
    void *monde;
    int w, h;
    double g, masse_seche;
    int (*matiere)(void *, int);
    double (*masse)(void *, int);
    double (*saturation)(void *, int);
    unsigned (*tassement)(void *, int);
    void (*permuter)(void *, const int *, int);
    void (*durcir)(void *, int, unsigned, double);
    const SbxVolumesCellules *corps;
    SbxCaseDeCorps corps_occupe;
} SbxLitGrains;
typedef struct { int cases[1 + SBX_CISAILLEMENT + SBX_BOURRELET], n; double levee, seuil; } SbxTrajetGrains;

static inline int sbx_porte_grain(const SbxLitGrains *s, int i) {
    if (s->matiere(s->monde, i) != SBX_SABLE) return 0;
    if (i >= s->w) {
        const int au_dessus = i - s->w, mat = s->matiere(s->monde, au_dessus);
        if (mat == SBX_SABLE || (mat == SBX_ROCHE && !(s->corps_occupe && s->corps_occupe(s->corps, au_dessus)))) return 0;
    }
    return i / s->w == s->h - 1 || s->matiere(s->monde, i + s->w) >= SBX_SABLE;
}

static inline SbxTrajetGrains sbx_sortie_grains(const SbxLitGrains *s, SbxAppuiSable contact, int x, int dir) {
    SbxTrajetGrains best = {{0},0,0.,0.};
    const int base = contact.y * s->w, dep = base + x;
    int chemin[1 + SBX_CISAILLEMENT + SBX_BOURRELET]; chemin[0] = dep;
    for (int d = 1; d <= SBX_CISAILLEMENT; ++d) {
        const int col = x + d * dir;
        if (col < 0 || col >= s->w) break;
        const int i = base + col, m = s->matiere(s->monde, i);
        if (m > SBX_SABLE) break;
        chemin[d] = i;
        if (col >= contact.x0 && col < contact.x1) {
            if (m != SBX_SABLE) break;
            continue;
        }
        int fin = i, monte = 0;
        while (monte < SBX_BOURRELET && monte < contact.y && s->matiere(s->monde, fin) == SBX_SABLE) {
            fin -= s->w; ++monte; chemin[d+monte] = fin;
        }
        if (s->matiere(s->monde, fin) < SBX_SABLE &&
            (fin / s->w == s->h - 1 || s->matiere(s->monde, fin + s->w) >= SBX_SABLE)) {
            // Horizontal moves cost friction; only the vertical legs change
            // potential. The displaced liquid descends from the exit to dep.
            double levee = -monte * s->g * s->masse(s->monde, fin);
            for (int j = d; j < d + monte; ++j) levee += s->g * s->masse(s->monde, chemin[j]);
            const double poids = s->g * s->masse_seche;
            const double seuil = levee + poids * (1. + .2 * d + 2. * s->saturation(s->monde, dep) +
                                                   2.5 * s->tassement(s->monde, dep));
            if (!best.n || seuil < best.seuil) {
                best.n = 1 + d + monte; best.levee = levee; best.seuil = seuil;
                for (int j=0; j<best.n; ++j) best.cases[j] = chemin[j];
            }
        }
        if (m != SBX_SABLE) break;  // no chain beyond this open cell
    }
    return best;
}

static inline void sbx_cisailler_grain(const SbxLitGrains *s, SbxAppuiSable c, int x, int dir,
                                       SbxEnergieAppui *energie) {
    const int grain = c.y * s->w + x;
    if (!sbx_porte_grain(s,grain)) return;
    const unsigned couche = s->tassement(s->monde,grain);
    const double travail = c.pression * (double)s->h * s->masse_seche * s->g;  // force × one-cell stroke
    if (couche >= SBX_TASSEMENT_MAX || travail < s->masse_seche*s->g) return;
    SbxTrajetGrains chemin = sbx_sortie_grains(s,c,x,dir);
    const SbxTrajetGrains autre = sbx_sortie_grains(s,c,x,-dir);
    if (autre.n && (!chemin.n || autre.seuil < chemin.seuil)) chemin = autre;
    if (!chemin.n || travail < chemin.seuil) return;
    // Quasistatic extrusion ends with the original parcel velocities. Force
    // balance gives plastic resistance F_contact - dU/dz. Its work heats the
    // matrix; the exposed support hardens up to its densest packing.
    s->permuter(s->monde,chemin.cases,chemin.n);
    const int dessous = grain + s->w;
    const int porteur = c.y+1 < s->h && s->matiere(s->monde,dessous) == SBX_SABLE ? dessous : chemin.cases[1];
    const double chaleur = travail - chemin.levee;
    s->durcir(s->monde,porteur,couche+1,chaleur);
    energie->external_work += travail;
    energie->potential += chemin.levee;
    energie->thermal += chaleur;
}

static inline int sbx_appui_grains(const SbxLitGrains *s, SbxAppuiSable c, SbxEnergieAppui *e) {
    if (c.x0 < 0 || c.x1 > s->w || c.x0 >= c.x1 || c.y < 0 || c.y >= s->h ||
        !isfinite(c.pression) || c.pression <= 0.f || c.sens < -1 || c.sens > 1) return 0;
    const int base = c.y * s->w;
    int porte = 0;
    for (int x=c.x0; x<c.x1 && !porte; ++x) porte = sbx_porte_grain(s,base+x);
    if (!porte) return 0;
    // Centre first: a hole at an outside edge would break the shear chain.
    const int milieu = c.x0 + (c.x1 - c.x0 - 1) / 2;
    for (int d=0; milieu-d >= c.x0 || milieu+1+d < c.x1; ++d) {
        if (milieu-d >= c.x0) sbx_cisailler_grain(s,c,milieu-d, d==0 && c.sens ? c.sens : -1,e);
        if (milieu+1+d < c.x1) sbx_cisailler_grain(s,c,milieu+1+d,1,e);
    }
    return 1;
}
#endif
