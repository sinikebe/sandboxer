// Exécute isolément les passes natives de mouillage pour mesurer leurs stocks
// avant et après. Les autres passes (pression, chute des grains, etc.) feraient
// d'autres travaux pendant un pas complet. Les altitudes et les énergies de
// liaison ci-dessous sont reconstruites à partir des états et des débits.
#include "../../engines/gpu/noyau.hpp"
#include <sandboxer/grid.h>
#include <sandboxer/pbf.h>
#include <sandboxer/pipes.h>
#include <array>
#include <memory>
#include <cstdio>
#include <stdexcept>
namespace {
using namespace sbx::noyau;
constexpr int w = 7, h = 7;
using Image = std::array<ivec4, w*h>;
int at(ivec2 p) { return p.y*w + p.x; }

#define SBX_NOYAU(...) __VA_ARGS__
struct Grille {
    isampler2D M,V,P,CX,CS,GX;
    ivec2 taille{w,h}, centre, tailleC;
    int gravite=24, amorti=6, omega=256, damier=0, axe=0, phase=0, rayon=0, depot=0, prolonge=0, neuf=0;
    uint sel=0;
#include "../../engines/gpu/pores.inc"
#include "../../engines/grid/grille.inc"
};
struct Tuyaux {
    isampler2D T,F,N;
    ivec2 taille{w,h}, centre;
    int absorption=1, phasePores=0, frottement=6, talus=160, seuil=64, rayon=0, mince=32;
    ivec4 quantite;
#include "../../engines/gpu/pores.inc"
#include "../../engines/pipes/tuyaux.inc"
};
struct Pbf {
    isampler2D X,S,W;
    isampler2D2 G;
    ivec2 taille{w,h}, cases{w,h}, centre;
    int absorption=1, phasePores=0, phase=0, rayon=0, echelle=1, rangee=1;
    uint sel=0;
#include "../../engines/gpu/pores.inc"
#include "../../engines/pbf/pbf_grille.inc"
};
struct Particules {
    isampler2D X,Q,S,W; isampler2D2 G;
    ivec2 taille{w,h}, cases{w,h};
    int absorption=1, rangee=1, echelle=1, fins=2, gravite=1311;
#include "../../engines/pbf/pbf.inc"
};
#undef SBX_NOYAU

using Entier = std::int64_t;
struct Stock { Entier eau=0, potentiel=0, cinetique=0, surface=0; };
Entier surface(int stock, int capacite) {
    return -1024LL*std::min(stock,capacite/2) -128LL*std::max(0,stock-capacite/2);
}
void verifier(bool ok, const char* raison) { if (!ok) throw std::runtime_error(raison); }
void comparer(const Stock& a, const Stock& b, ivec4 e) {
    verifier(a.eau==b.eau,"masse d'eau");
    verifier(b.potentiel-a.potentiel==e.x,"variation du premier moment de la masse");
    verifier(b.cinetique-a.cinetique==e.y,"variation de l'énergie cinétique native");
    verifier(b.surface-a.surface==e.z,"variation de l'énergie des sites libres");
    verifier(e.w>=0 && e.w+e.x+e.y+e.z==0,"chaleur libérée");
}
template<class Kernel> ivec4 effectuer(Kernel& k, Image& dest) {
    ivec4 energie(0);
    for (int y=0;y<h;++y) for (int x=0;x<w;++x) {
        const auto r=k.effetPores(ivec2(x,y));
        dest[y*w+x]=r.matiere;
        energie=energie+r.energie;
    }
    return energie;
}

void grille(int phase, ivec2 cible, bool courant, bool cloison) {
    Grille k;
    const ivec2 donneur(2,2);
    Image m, v, apres;
    m.fill(ivec4(3,0,0,0));
    m[at(donneur)]=ivec4(0,1024,0,0);
    m[at(cible)]=ivec4(cloison ? 3 : 2,0,0,0);
    v.fill(ivec4(courant ? 192 : 0,0,0,0));
    k.phase=phase; k.V={v.data(),w}; k.M={m.data(),w};
    auto stock=[&] {
        Stock s;
        for (int i=0;i<w*h;++i) {
            const int eau=m[i].y+m[i].z;
            s.eau+=eau; s.potentiel-=256LL*(i/w)*eau;
            s.cinetique+=(courant ? 192LL : 0)*m[i].y;
            s.surface+=surface(m[i].z,256);
        }
        return s;
    };
    for (int t=0;t<20;++t) {
        auto avant=stock();
        auto e=effectuer(k,apres);
        m=apres;
        comparer(avant,stock(),e);
    }
    const int attendu=cloison ? 0 : cible.y<donneur.y && !courant ? 128 : 256;
    verifier(m[at(cible)].z==attendu,"capacité ou remontée sans énergie, grille");
}

void pbf(int direction, ivec2 cible, bool courant, bool cloison) {
    Pbf k;
    const ivec2 donneur(3,3);
    std::array<ivec2,w*h> voisins{};
    voisins[at(donneur)]=ivec2(1);
    // Le centre d'une particule peut se trouver entre deux centres de pixel.
    const int y256=3*256+(direction==1 ? 128 : 96);
    ivec4 particule(3*65536+32768,y256*256,courant ? 16384 : 0,0), poids(256,0,0,0);
    Image s{}, apres;
    s[at(cible)]=ivec4(cloison ? 3 : 2,0,0,0);
    k.phasePores=direction; k.G={voisins.data(),w}; k.W={&poids,1};
    k.X={&particule,1}; k.S={s.data(),w};
    auto stock=[&] {
        const int ret=s[at(cible)].y;
        return Stock{poids.x+ret, -Entier(y256)*poids.x-Entier(256*cible.y+128)*ret,
                     Entier(courant ? (256*256)/(1311/8) : 0)*poids.x, surface(ret,64)};
    };
    for (int t=0;t<20;++t) {
        auto avant=stock();
        auto e=effectuer(k,apres);
        s=apres; poids=k.passePoids(ivec2(0,0));
        comparer(avant,stock(),e);
    }
    const int attendu=cloison ? 0 : cible.y<donneur.y && !courant ? 32 : 64;
    verifier(s[at(cible)].y==attendu,"capacité ou remontée sans énergie, PBF");
}

void tuyaux(int niveau, int eau, int hauteurCible, bool courant, bool cloison) {
    Tuyaux k;
    k.talus=65536; // isoler la sorption ; le transport du lit est testé séparément
    const ivec2 source(2,2), cible(3,2);
    Image t, f{}, apres, flux;
    t.fill(ivec4(0,0,1,0));
    t[at(source)]=ivec4(niveau,eau,0,0);
    t[at(cible)]=ivec4(hauteurCible,0,cloison,0);
    f[at(cible)]=ivec4(courant ? 12*eau : 0,0,0,0);
    k.T={t.data(),w}; k.F={f.data(),w}; k.N={apres.data(),w};
    auto stock=[&] {
        Stock s;
        for (int i=0;i<w*h;++i) {
            const ivec4 c=t[i];
            s.eau+=c.y+c.w;
            // Intégrale 2 ∫ z dm avec eau libre entre H et H+F, et
            // eau retenue répartie dans le sable entre 0 et H.
            s.potentiel+=Entier(c.y)*(2LL*c.x+c.y)+Entier(c.w)*c.x;
            s.cinetique+=Entier(f[i].x)*f[i].x/80+Entier(f[i].y)*f[i].y/80;
            s.surface-=1024LL*(c.w-c.z/2)+128LL*(c.z/2);
        }
        return s;
    };
    for (int j=0;j<20;++j) {
        const auto avant=stock(); auto e=effectuer(k,apres);
        for (int y=0;y<h;++y) for(int x=0;x<w;++x) {
            const ivec2 p(x,y); const auto f1=k.passeFreinPores(p);
            const int chaleur=k.chaleurConduites(p,f1);
            e.y-=chaleur; e.w+=chaleur; flux[at(p)]=f1;
        }
        t=apres; f=flux; comparer(avant,stock(),e);
    }
    if (!cloison && hauteurCible < 2*eau+1024)
        verifier(t[at(cible)].w>0,"colonne de destination sèche");
    else verifier(t[at(cible)].w==0,"mur ou hauteur inaccessible franchis");
}
void transportHumide() {
    Tuyaux k;
    auto stock=[](const Image& capture) {
        Stock s;
        for (ivec4 c : capture) if (c.z != 1) {
            verifier(c.w>=0 && c.z/2>=0 && c.z/2<=c.x/4-c.x/8 &&
                     c.w-c.z/2>=0 && c.w-c.z/2<=c.x/8,"sites occupés hors capacité");
            s.eau+=c.w+c.y; s.potentiel+=Entier(c.w)*c.x;
            s.surface-=1024LL*(c.w-c.z/2)+128LL*(c.z/2);
        }
        return s;
    };
    for (int eau : {250,249,125,31}) {
        Image mat{}, nouveau;
        const int centre=at({3,3});
        mat[centre]=ivec4(1000,0,2*std::max(0,eau-125),eau);
        // Une pente sèche qui rejoint la colonne humide peut apporter
        // du travail. Une autre vallée reçoit du sable vers quatre faces.
        mat[at({4,3})]=ivec4(2000,0,0,0);
        k.T={mat.data(),w};
        bool transporte=false;
        for (int tour=0;tour<24;++tour) {
            k.phasePores=tour%4;
            const auto avant=stock(mat);
            Entier travail=0;
            for (int y=0;y<h;++y) for (int x=0;x<w;++x) {
                const ivec2 p(x,y), q=k.voisinePores(p,k.phasePores);
                const ivec4 a=k.terrain(p), b=k.terrain(q);
                if (a.x<=b.x) continue;
                auto g=k.glissementPore(a,b);
                const Entier delta=Entier(g.source.w)*g.source.x+Entier(g.cible.w)*g.cible.x-
                                   Entier(a.w)*a.x-Entier(b.w)*b.x;
                const double disponible=2.5*(double(a.x)*a.x+double(b.x)*b.x-
                                    double(g.source.x)*g.source.x-double(g.cible.x)*g.cible.x);
                verifier(g.variationLiee==delta && g.travailSolide==std::max<Entier>(0,delta) &&
                         g.travailSolide<=disponible,"travail du squelette sec");
                travail+=g.travailSolide;
                transporte|=g.source.w!=a.w;
            }
            const auto e=effectuer(k,nouveau);
            mat=nouveau;
            auto apres=stock(mat);
            apres.potentiel-=travail;
            comparer(avant,apres,e);
            for (auto c:mat) verifier(c.y==0,"désorption par arrondissement pendant le transport");
        }
        verifier(transporte,"aucun transport testé");
    }
    const auto ponctuel=k.glissementPore(ivec4(1000,0,250,250),ivec4(0));
    verifier(ponctuel.source.x==920 && ponctuel.source.w==230 && ponctuel.cible.w==20 &&
             ponctuel.source.y==0 && ponctuel.cible.y==0 && ponctuel.variationLiee==-36800,
             "transport de la colonne saturée de 1000 dans une colonne vide");
}
// Comparaison des passes effectivement exécutées par OpenGL ES, avec
// relecture des quatre compteurs et bascule entre les deux implémentations.
void verifierGpu(const sbx_engine& moteur) {
    constexpr int W=65, H=36;
    std::vector<std::uint8_t> mat(W*H), a(W*H), b(W*H);
    for (int y=0;y<H;++y) for (int x=0;x<W;++x)
        mat[y*W+x]=y>=H-2 ? SBX_ROCK : y>=H/2 ? SBX_SAND : y>=H/3 && x<W/2 ? SBX_WATER : SBX_AIR;
    for (unsigned mode : {0u, unsigned(SBX_SAND_ABSORPTION)}) {
        sbx_scene sc{W,H,mat.data(),nullptr,nullptr,1,mode};
        std::vector<int> cfg(moteur.presets[0].values,moteur.presets[0].values+moteur.setting_count);
        int gi=-1;
        for (int i=0;i<moteur.setting_count;++i) if(std::string(moteur.settings[i].id)=="gpu")gi=i;
        verifier(gi>=0,"réglage GPU absent");
        cfg[gi]=0;
        using Monde=std::unique_ptr<sbx_world,decltype(moteur.world_destroy)>;
        Monde cpu(moteur.world_create(&sc,cfg.data()),moteur.world_destroy);
        cfg[gi]=1; Monde gpu(moteur.world_create(&sc,cfg.data()),moteur.world_destroy);
        verifier(cpu && gpu && moteur.setting(gpu.get(),gi,-1)==1,"exécution OpenGL ES requise");
        double derniere=0;
        for (int t=0;t<48;t+=4) {
            if(t==24) verifier(moteur.setting(cpu.get(),gi,1)==1 && moteur.setting(gpu.get(),gi,0)==0,"bascule GPU");
            moteur.step(cpu.get(),4); moteur.step(gpu.get(),4);
            sbx_wetting_energy ec{}, eg{};
            verifier(moteur.wetting_energy(cpu.get(),&ec) && moteur.wetting_energy(gpu.get(),&eg),"lecture énergie");
            verifier(ec.potential==eg.potential && ec.kinetic==eg.kinetic && ec.surface==eg.surface && ec.thermal==eg.thermal,"énergie CPU/GPU");
            verifier(ec.potential+ec.kinetic+ec.surface+ec.thermal==0 && ec.thermal>=derniere,"conservation CPU/GPU");
            moteur.read_sand_saturation(cpu.get(),a.data()); moteur.read_sand_saturation(gpu.get(),b.data());
            verifier(a==b,"saturation CPU/GPU");
            derniere=ec.thermal;
        }
        verifier((derniere>0)==(mode!=0),"témoin ou chaleur absente");
    }
}
}
int main(int argc, char** argv) {
    try {
        if (argc==2 && std::string(argv[1])=="--exiger-gpu") {
            sbx_set_thread_count(1);
            for (const auto* e : {sbx_grid_engine(),sbx_pbf_engine(),sbx_pipes_engine()}) verifierGpu(*e);
        }
        Particules k;
        verifier(k.pondere(1<<24,255)==16711680 && k.pondere(-257,255)==-255 &&
                 k.pondere(1<<24,0)==0 && k.pondere(-(1<<24),256)==-(1<<24),"densité PBF fractionnaire");
        grille(0,{3,2},false,false); grille(1,{2,3},true,false);
        grille(3,{2,1},false,false); grille(3,{2,1},true,false); grille(0,{3,2},true,true);
        pbf(1,{4,3},false,false); pbf(0,{3,4},true,false);
        pbf(2,{3,2},false,false); pbf(2,{3,2},true,false); pbf(1,{4,3},true,true);
        transportHumide();
        tuyaux(0,256,255,true,false); tuyaux(64,1024,96,false,false);
        tuyaux(0,64,512,false,false); tuyaux(0,32,4096,true,false);
        tuyaux(0,256,512,false,true);
    } catch (const std::exception& e) {std::fprintf(stderr,"%s\n",e.what());return 1;}
    return 0;
}
