#ifndef SBX_TRANSPORT_PORE_H
#define SBX_TRANSPORT_PORE_H
#include "mouillage_cellule.h"
#include <assert.h>
#include <math.h>

/* The automaton chooses the spatial hop, not a ballistic speed. Carry a
 * physical impact velocity on the travelling grain. Its bound-water share of
 * kinetic energy is 1/2 q |v|², in native mass quanta × cell²/time². The same
 * velocity also enters the inelastic sorption law if it captures more water. */
static inline double sbx_cinetique_portee(int q, SbxVitessePore v) {
    return .5 * q * (v.x*v.x + v.y*v.y);
}

/* Only a real collision arrests a flight: an idle Margolus parity is not
 * contact. The dry carrier's historical mechanics are outside this ledger. */
static inline void sbx_arreter_eau_portee(int q, SbxVitessePore *v, uint8_t *en_vol,
        double *chaleur, sbx_retained_transport_energy *e) {
    if (!*en_vol) return;
    *en_vol = 0;
    if (!q) return;
    const double choc = sbx_cinetique_portee(q, *v);
    e->kinetic -= choc;
    e->thermal += choc;
    *chaleur += choc;
    v->x = v->y = 0.;
}

static inline void sbx_deplacer_eau_portee(int q, int dx, int dy, double g, uint32_t pas,
        int pilote, SbxVitessePore *v, uint8_t *en_vol, double *chaleur,
        sbx_retained_transport_energy *e) {
    const double gravite = q * g * dy;  /* positive in a descent */
    e->potential -= gravite;
    if (pilote) {
        /* An imposed obstacle arrests a moving grain on contact, then pushes
         * it through the specified displacement quasistatically. The actuator
         * supplies q*g*rise and can receive work when it lowers the grain. */
        sbx_arreter_eau_portee(q,v,en_vol,chaleur,e);
        e->external_work -= gravite;
        return;
    }
    /* In these density rules sand is the heaviest mobile material. Only
     * occupancy can lift it; passive swaps/rotations place it lower. */
    assert(dy >= 0);
    if (dx == 0 && dy == 0) return;
    *v = sbx_vitesse_pore(*v,pas);
    const double avant = sbx_cinetique_portee(q,*v);
    const double norme2 = (double)dx*dx + (double)dy*dy;
    const double f = sqrt((v->x*v->x + v->y*v->y + 2.*g*dy) / norme2);
    v->x = dx*f; v->y = dy*f; v->capture = 1;
    e->kinetic += sbx_cinetique_portee(q,*v) - avant;
    *en_vol = 1;
}
#endif
