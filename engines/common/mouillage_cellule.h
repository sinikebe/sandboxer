#ifndef SBX_MOUILLAGE_CELLULE_H
#define SBX_MOUILLAGE_CELLULE_H
#include "../include/sandboxer/sandboxer.h"

/* Capillary head of an empty pore, in cells. Suction decreases linearly to
 * zero at saturation: a dry grain has a finite surface energy, and a column
 * in equilibrium cannot pump water indefinitely against gravity. */
#define SBX_HAUTEUR_CAPILLAIRE 64.0

static inline double sbx_surface_pore(double q, double capacite, double g) {
    const double vide = capacite - q;
    return .5 * g * SBX_HAUTEUR_CAPILLAIRE * vide * vide / capacite;
}

/* Stop at equal hydraulic heads. q, cap and the result are native mass
 * quanta, dy is receiver minus donor (positive down). */
static inline int sbx_debit_pore(int libre, int de, int vers, int cap, int dy, int limite) {
    const double ecart = (libre ? cap : de) - vers + dy * cap / SBX_HAUTEUR_CAPILLAIRE;
    const double equilibre = ecart / (libre ? 1 : 2);
    if (equilibre < 1.) return 0;
    if (limite > cap - vers) limite = cap - vers;
    if (limite > de) limite = de;
    return equilibre < limite ? (int)equilibre : limite;
}

typedef struct { double x, y; uint32_t pas; int capture; } SbxVitessePore;

/* A cellular move has a velocity for its arrival and the next contact pass.
 * A kinematic hop then comes to rest. A sub-cell impulse from wetting is
 * carried until the next material displacement or capture. */
static inline SbxVitessePore sbx_vitesse_pore(SbxVitessePore v, uint32_t pas) {
    if (!v.capture && pas - v.pas > 1u) { v.x = 0.; v.y = 0.; }
    v.pas = pas;
    return v;
}

/* Perfectly inelastic capture. Leftover water keeps its velocity; the grain
 * (including its bound water) takes its share of momentum. The contact's
 * heat is suction work + gravity work + relative kinetic energy dissipated
 * at sticking. Deposit this heat on the receiving grain. Unit of energy:
 * one native mass quantum times (cell / native time step)^2. */
static inline sbx_wetting_energy sbx_mouillage_contact(int libre, int de, int vers,
        int cap, int q, int dy, double g, SbxVitessePore vd, SbxVitessePore *vr) {
    const double masse = 8. * cap + vers;  /* dry sand density = 2 water cells */
    const double dx = vd.x - vr->x, dv = vd.y - vr->y;
    const double choc = .5 * (q * masse / (masse + q)) * (dx * dx + dv * dv);
    vr->capture = 1;
    vr->x += q / (masse + q) * dx;
    vr->y += q / (masse + q) * dv;
    const double tete = g * SBX_HAUTEUR_CAPILLAIRE;
    const double aspiration = tete * (1. - (vers + .5 * q) / cap);
    const double retrait = libre ? 0. : tete * (1. - (de - .5 * q) / cap);
    sbx_wetting_energy e;
    e.potential = -g * dy * q;
    e.kinetic = -choc;
    e.surface = sbx_surface_pore(vers + q, cap, g) - sbx_surface_pore(vers, cap, g);
    if (!libre) e.surface += sbx_surface_pore(de - q, cap, g) - sbx_surface_pore(de, cap, g);
    e.thermal = q * (aspiration - retrait + g * dy) + choc;
    return e;
}

static inline void sbx_ajouter_mouillage(sbx_wetting_energy *total, sbx_wetting_energy e) {
    total->potential += e.potential;
    total->kinetic += e.kinetic;
    total->surface += e.surface;
    total->thermal += e.thermal;
}
#endif
