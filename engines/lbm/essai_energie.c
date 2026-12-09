#include "lbm.h"
#include <stdio.h>

typedef struct { double mass, potential, kinetic, surface, thermal, px, py; } Stocks;

static Stocks stocks(const lbm *s) {
    Stocks b = {0};
    for (int y = 0; y < s->h; ++y) for (int x = 0; x < s->w; ++x) {
        const int i = idx(s, x, y), solid = s->t[i] == SABLE_L;
        if (!solid && !est_eau(s->t[i])) continue;
        double vx, vy;
        if (solid) {
            vx = s->thermique[i].vitesse.x; vy = s->thermique[i].vitesse.y;
            double empty = 1. - s->pores[i] / (double)CAPACITE_PORES;
            b.surface += .5 * 64. * s->g * CAPACITE_PORES * empty * empty;
            b.thermal += s->thermique[i].chaleur;
        } else {
            double rho = 0, jx = 0, jy = 0;
            for (int q = 0; q < 9; ++q) {
                double f = s->f[s->cur][fidx(s, q, i)];
                rho += f; jx += CX[q] * f; jy += CY[q] * f;
            }
            vx = jx / rho; vy = jy / rho;
        }
        double water = s->m[i] + s->pores[i], mass = (solid ? 2 * UN : 0) + water;
        b.mass += water; b.px += mass * vx; b.py += mass * vy;
        b.potential -= y * (double)s->g * mass;
        b.kinetic += .5 * mass * (vx * vx + vy * vy);
    }
    return b;
}
static int equal(double a, double b) { return fabs(a-b) < 1e-8 * fmax(1.,fmax(fabs(a),fabs(b))); }

/* A sealed pair isolates wetting from the independent isothermal BGK and
 * sand-advection steps. Exercise the same four-phase face scheduler as run(). */
static int chamber(int dy, int moving, double *firstHeat) {
    lbm s; enum { W = 6, H = 6 };
    lbm_init(&s,W,H,.054f/H,1.f);
    if (!lbm_active_pores(&s)) { lbm_libere(&s); return 0; }
    uint8_t c[W*H]; memset(c,3,sizeof c);
    const int x=2, y=2, nx=x+(dy==0), ny=y+dy, d=idx(&s,x,y), a=idx(&s,nx,ny);
    c[y*W+x]=1; c[ny*W+nx]=2; lbm_charge(&s,c);
    if (moving) {
        for (int q=0;q<9;++q) s.f[s.cur][fidx(&s,q,d)]=feq(q,1.f,.17f,-.08f);
        s.thermique[a].vitesse=(SbxVitessePore){-.07,.031,0,1};
    }
    const Stocks start=stocks(&s);
    int ok=1;
    *firstHeat=0.;
    for (int t=0;t<140 && ok;++t) {
        mouiller_sable(&s); ++s.pas_ca;
        const Stocks b=stocks(&s);
        const sbx_wetting_energy e=s.energie_mouillage;
        ok=equal(b.mass,start.mass) && equal(b.px,start.px) && equal(b.py,start.py) &&
            equal(b.thermal-start.thermal,e.thermal) && equal(b.potential-start.potential,e.potential) &&
            equal(b.kinetic-start.kinetic,e.kinetic) && equal(b.surface-start.surface,e.surface) &&
            equal(b.potential+b.kinetic+b.surface+b.thermal, start.potential+start.kinetic+start.surface+start.thermal);
        if (s.pores[a]) {
            if (*firstHeat==0.) *firstHeat=b.thermal;
            ok=ok && b.thermal>0. && e.surface<0. && (!moving || e.kinetic<0.) && (!dy || dy*e.potential<0.);
        }
    }
    ok=ok && (dy < 0 ? s.pores[a] == CAPACITE_PORES-CAPACITE_PORES/64 : s.pores[a] == CAPACITE_PORES);
    lbm_libere(&s); return ok;
}
int main(void) {
    double down, up, across, moving;
    if (!chamber(1,0,&down) || !chamber(-1,0,&up) || !chamber(0,0,&across) || !chamber(1,1,&moving) ||
        !equal(down-across,DEBIT_PORES*(double)(.054f/6)) || !equal(across-up,down-across) || !(moving>down)) {
        fputs("LBM: divergence du bilan local de mouillage en enceinte fermee\n",stderr); return 1;
    }
    return 0;
}
