#include "lbm.h"
#include "appui.h"
#include <stdio.h>

enum { W=38,H=28,Y=12,X=16 };
typedef struct { double thermal,potential,kinetic; int64_t sand,free,bound; } Stocks;
static Stocks stocks(const lbm *s) {
    Stocks z={0};
    for (int y=0;y<H;++y) for (int x=0;x<W;++x) {
        int i=idx(s,x,y); double mass=s->m[i],vx=0.,vy=0.;
        z.free+=s->m[i];
        if (s->t[i]==SABLE_L) {
            ++z.sand; int pore=s->pores?s->pores[i]:0; z.bound+=pore;
            mass+=2.*UN+pore; z.thermal+=s->thermique[i].chaleur;
            vx=s->thermique[i].vitesse.x; vy=s->thermique[i].vitesse.y;
        } else if (est_eau(s->t[i])) {
            double rho=0.;
            for (int q=0;q<9;++q) { double f=s->f[s->cur][fidx(s,q,i)]; rho+=f; vx+=CX[q]*f; vy+=CY[q]*f; }
            vx/=rho; vy/=rho;
        }
        z.kinetic+=.5*mass*(vx*vx+vy*vy); z.potential-=mass*s->g*y;
    }
    return z;
}
static int first_sand(const lbm *s,int x) {
    for (int y=0;y<H;++y) if (s->t[idx(s,x,y)]==SABLE_L) return y;
    return H;
}
static int equal(double a,double b) { return fabs(a-b)<1e-8*fmax(1.,fmax(fabs(a),fabs(b))); }
static int essai(int humide,float pression,int largeur,double *travail,int *creux) {
    lbm s; lbm_init(&s,W,H,.054f/H,1.f);
    if (!(humide?lbm_active_pores(&s):lbm_active_thermique(&s))) { lbm_libere(&s); return 0; }
    s.empreintes=1; uint8_t c[W*H];
    for (int y=0;y<H;++y) for (int x=0;x<W;++x)
        c[y*W+x]=x==0||x==W-1||y==H-1?3:y>=Y?2:humide&&y>=Y-2?1:0;
    lbm_charge(&s,c);
    for (int y=0;y<H;++y) for (int x=0;x<W;++x) {
        int i=idx(&s,x,y);
        if (s.t[i]==SABLE_L) {
            if (s.pores) s.pores[i]=CAPACITE_PORES;
            s.thermique[i].vitesse=(SbxVitessePore){.002*x,-.003*y,0,1};
        } else if (est_eau(s.t[i])) {
            for (int q=0;q<9;++q) s.f[s.cur][fidx(&s,q,i)]=feq(q,s.rho[i],.1f,0.f);
        }
    }
    const SbxAppuiSable enterre={X,X+1,Y+1,1.f,0};
    s.t[idx(&s,X-2,Y-1)]=ROCHE_L;
    const SbxAppuiSable sous_roche={X-2,X-1,Y,1.f,0};
    int ok=!lbm_appuis(&s,&enterre,1,NULL) && !lbm_appuis(&s,&sous_roche,1,NULL);
    Stocks avant=stocks(&s); int dernier=0;
    *travail=0.;
    for (int t=0;t<32 && ok;++t) {
        SbxAppuiSable a={X,X+largeur,first_sand(&s,X),pression,1};
        if (!lbm_appuis(&s,&a,1,NULL)) { ok=0; break; }
        Stocks fin=stocks(&s); SbxEnergieAppui e=s.energie_appuis;
        double courses=e.external_work/(pression*(double)H*2.*UN*s.g);
        ok=equal(fin.potential-avant.potential,e.potential) && equal(fin.kinetic-avant.kinetic,e.kinetic) &&
            equal(fin.thermal-avant.thermal,e.thermal) && equal(e.external_work,e.thermal+e.potential) &&
            equal(courses,round(courses)) && fin.sand==avant.sand && fin.free==avant.free && fin.bound==avant.bound;
        if (e.external_work>*travail) dernier=t;
        *travail=e.external_work;
        if (!t) { *creux=0; for(int x=X;x<X+largeur;++x) *creux+=first_sand(&s,x)-Y; }
    }
    ok=ok && dernier<15 && first_sand(&s,X)<=Y+4;
    lbm_libere(&s); return ok;
}
int main(void) {
    double faible,sec,humide,fort,large; int a,b,c,d,e;
    if (!essai(0,.02f,1,&faible,&a) || !essai(0,3.f/H,1,&sec,&b) || !essai(1,3.f/H,1,&humide,&c) ||
        !essai(1,.8f,1,&fort,&d) || !essai(0,.8f,5,&large,&e) ||
        faible!=0. || sec<=0. || humide!=0. || fort<=0. || e<=b) {
        fputs("LBM: profil, masse, travail ou durcissement des appuis incorrect\n",stderr); return 1;
    }
    return 0;
}
