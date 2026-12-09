#include "lbm.h"
#include <stdio.h>
#ifdef _OPENMP
#include <omp.h>
#endif
static int proche(double a,double b) {return fabs(a-b)<1e-8*fmax(1.,fmax(fabs(a),fabs(b)));}
static int chute(int en_vol) {
    enum { W=7,H=20,X=3,DEPART=2,SOL=H-2,Q=CAPACITE_PORES/2 };
    uint8_t c[W*H]; for(int y=0;y<H;++y) for(int x=0;x<W;++x)
        c[y*W+x]= x!=X || y>SOL ? 3 : y==DEPART ? 2 : 0;
    lbm humide,sec; lbm_init(&humide,W,H,.054f/H,1.f); lbm_init(&sec,W,H,.054f/H,1.f);
    int ok=lbm_active_pores(&humide) && lbm_active_pores(&sec);
    lbm_charge(&humide,c); lbm_charge(&sec,c);
    int poses=0, tombe=0, precedent=DEPART;
    const double v0=en_vol?.125:0.;
    const double k0=.5*Q*v0*v0;
    if (ok) {
        const int i=idx(&humide,X,DEPART);
        humide.pores[i]=Q; humide.thermique[i].en_vol=(uint8_t)en_vol;
        humide.thermique[i].vitesse=(SbxVitessePore){0.,v0,0,en_vol};
    }
    for (int t=0;t<55 && ok;++t) {
        lbm_pas_sable(&humide); lbm_pas_sable(&sec);
        int y=0; while(y<H && humide.t[idx(&humide,X,y)]!=SABLE_L) ++y;
        if (y==H || sec.t[idx(&sec,X,y)]!=SABLE_L) { ok=0; break; }
        int i=idx(&humide,X,y);
        ThermiqueGrain grain=humide.thermique[i]; const SbxVitessePore v=grain.vitesse;
        double u=humide.pores[i]*(double)humide.g*(DEPART-y);
        double k=.5*humide.pores[i]*(v.x*v.x+v.y*v.y);
        sbx_retained_transport_energy e=lbm_energie_transport(&humide), temoin=lbm_energie_transport(&sec);
        ok=lbm_masse_libre(&humide)==0 && lbm_masse_retenue(&humide)==Q && humide.pores[i]==Q &&
            proche(u,e.potential) && proche(k-k0,e.kinetic) && proche(grain.chaleur,e.thermal) &&
            proche(u+k+grain.chaleur,k0) && !e.carrier_work && !e.external_work &&
            !temoin.potential && !temoin.kinetic && !temoin.thermal && !sec.thermique[i].chaleur && !humide.energie_mouillage.thermal;
        // On this initial checkerboard parity, this row is the lower side
        // of a block: even a grain already in flight must wait in midair.
        if(!t && en_vol && (y!=DEPART || !proche(k,k0) || grain.chaleur)) ok=0;
        if(y>precedent) tombe=1;
        if(y<SOL && (grain.chaleur || (tombe && !(k>0.)))) ok=0;
        if(y==SOL && ++poses>1 && (k || !proche(grain.chaleur,k0+Q*(double)humide.g*(SOL-DEPART)))) ok=0;
        precedent=y;
    }
    ok=ok && poses>1;
    lbm_libere(&humide); lbm_libere(&sec); return ok;
}
int main(void) {
#ifdef _OPENMP
    omp_set_num_threads(1);
#endif
    int ok=chute(0) && chute(1);
#ifdef _OPENMP
    omp_set_num_threads(3);
    ok=ok && chute(0) && chute(1);
#endif
    if (ok) return 0;
    fputs("LBM: transport du grain humide, chute, choc ou levage incorrect\n",stderr); return 1;
}
