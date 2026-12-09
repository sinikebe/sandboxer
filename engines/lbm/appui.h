#ifndef SBX_LBM_APPUI_H
#define SBX_LBM_APPUI_H
#include "appui_grains.h"

/* The common bed uses unpadded indices; the D2Q9 lattice has a rock halo. */
static int lbm_site_appui(const lbm *s, int k) { return idx(s, k % s->w, k / s->w); }
static int lbm_mat_appui(void *p, int k) {
    lbm *s = (lbm*)p; const int i = lbm_site_appui(s,k);
    if (s->t[i] == SABLE_L) return SBX_SABLE;
    if (s->t[i] == GAZ && s->m[i] == 0) return SBX_AIR;
    if (est_eau(s->t[i]) && s->m[i] >= 0) return SBX_EAU;
    return SBX_ROCHE;
}
static double lbm_masse_appui(void *p, int k) {
    lbm *s = (lbm*)p; const int i = lbm_site_appui(s,k);
    return (s->t[i] == SABLE_L ? 2.*UN : 0.) + s->m[i] + (s->pores ? s->pores[i] : 0);
}
static double lbm_saturation_appui(void *p, int k) {
    lbm *s = (lbm*)p;
    return s->pores ? s->pores[lbm_site_appui(s,k)] / (double)CAPACITE_PORES : 0.;
}
static unsigned lbm_tassement(void *p, int k) {
    lbm *s = (lbm*)p; return s->thermique[lbm_site_appui(s,k)].tassement;
}
static void lbm_durcir(void *p, int k, unsigned couche, double chaleur) {
    lbm *s = (lbm*)p; ThermiqueGrain *grain = &s->thermique[lbm_site_appui(s,k)];
    if (couche > grain->tassement) grain->tassement = couche;
    grain->chaleur += chaleur;
}
static void lbm_cisailler(void *p, const int *chemin, int n) {
    lbm *s = (lbm*)p;
    for (int k=n-1; k>0; --k) {
        const int a = lbm_site_appui(s,chemin[k-1]), b = lbm_site_appui(s,chemin[k]);
#define SBX_PERMUTE(type,table) do { type tmp = (table)[a]; (table)[a] = (table)[b]; (table)[b] = tmp; } while (0)
        SBX_PERMUTE(uint8_t,s->t);
        SBX_PERMUTE(int32_t,s->m);
        SBX_PERMUTE(float,s->rho);
        SBX_PERMUTE(float,s->eps);
        SBX_PERMUTE(ThermiqueGrain,s->thermique);
        if (s->pores) SBX_PERMUTE(int32_t,s->pores);
#undef SBX_PERMUTE
        // The entire fluid packet moves, including its non-equilibrium stress
        // and its conserved velocity. Bed shear introduces no fictitious jet.
        if (est_eau(s->t[a]) || est_eau(s->t[b]))
            for (int t=0; t<2; ++t) for (int q=0; q<9; ++q) {
                size_t ia=fidx(s,q,a), ib=fidx(s,q,b); float tmp=s->f[t][ia];
                s->f[t][ia]=s->f[t][ib]; s->f[t][ib]=tmp;
            }
    }
    for (int k=0;k<n;++k) {
        const int i=lbm_site_appui(s,chemin[k]), y=i/s->L;
        s->ligne_ca[y] = 2;
        s->ligne_eau[y-1] = s->ligne_eau[y] = s->ligne_eau[y+1] = 1;
        if (s->t[i] == GAZ) for (int q=1; q<9; ++q) {
            int j=i+s->off[q]; if (s->t[j]==FLUIDE) s->t[j]=INTERF;
        }
        if (s->t[i] == FLUIDE) for (int q=1; q<9; ++q)
            if (s->t[i+s->off[q]]==GAZ) { s->t[i]=INTERF; break; }
    }
    lbm_reveille(s);
}
static int lbm_appuis(lbm *s, const SbxAppuiSable *contacts, int n, const SbxVolumesCellules *corps) {
    if (!s->empreintes || !contacts || n<=0) return 0;
    const SbxLitGrains lit = {s,s->w,s->h,s->g,2.*UN,lbm_mat_appui,lbm_masse_appui,
        lbm_saturation_appui,lbm_tassement,lbm_cisailler,lbm_durcir,corps,sbx_case_occupee};
    int acceptes = 0;
    for (int i=0; i<n; ++i) acceptes += sbx_appui_grains(&lit,contacts[i],&s->energie_appuis);
    return acceptes;
}
#endif
