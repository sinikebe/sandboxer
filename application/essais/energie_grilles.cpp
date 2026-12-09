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
template<class Kernel> ivec4 effectuer(Kernel& k, Image& dest, ivec4* transport=nullptr) {
    ivec4 energie(0);
    for (int y=0;y<h;++y) for (int x=0;x<w;++x) {
        const auto r=k.effetPores(ivec2(x,y));
        dest[y*w+x]=r.matiere;
        energie=energie+r.energie;
        if (transport) *transport=*transport+r.transport;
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
            s.eau+=c.w+c.y; s.potentiel+=Entier(c.w)*c.x+Entier(c.y)*(2LL*c.x+c.y);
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
            Entier travail=0, variationEau=0;
            for (int y=0;y<h;++y) for (int x=0;x<w;++x) {
                const ivec2 p(x,y), q=k.voisinePores(p,k.phasePores);
                const ivec4 a=k.terrain(p), b=k.terrain(q);
                if (a.x<=b.x) continue;
                auto g=k.glissementPore(a,b);
                auto gravite=[](ivec4 c) { return Entier(c.w)*c.x+Entier(c.y)*(2LL*c.x+c.y); };
                const Entier delta=gravite(g.source)+gravite(g.cible)-gravite(a)-gravite(b);
                const double disponible=2.5*(double(a.x)*a.x+double(b.x)*b.x-
                                    double(g.source.x)*g.source.x-double(g.cible.x)*g.cible.x);
                verifier(g.variationEau==delta && g.travailSolide==std::max<Entier>(0,delta) &&
                         g.travailSolide<=disponible,"travail du squelette sec");
                travail+=g.travailSolide; variationEau+=delta;
                transporte|=g.source.w!=a.w;
            }
            ivec4 natif(0);
            const auto e=effectuer(k,nouveau,&natif);
            verifier(natif.x==variationEau && natif.y==0 && natif.w==travail &&
                     natif.z>=0 && natif.x+natif.z==natif.w,"bilan isolé de l’avalanche humide");
            mat=nouveau;
            auto apres=stock(mat);
            apres.potentiel-=travail;
            comparer(avant,apres,e+ivec4(natif.x-natif.w,natif.y,0,natif.z));
            for (auto c:mat) verifier(c.y==0,"désorption par arrondissement pendant le transport");
        }
        verifier(transporte,"aucun transport testé");
    }
    const auto ponctuel=k.glissementPore(ivec4(1000,0,250,250),ivec4(0));
    verifier(ponctuel.source.x==920 && ponctuel.source.w==230 && ponctuel.cible.w==20 &&
             ponctuel.source.y==0 && ponctuel.cible.y==0 && ponctuel.variationEau==-36800,
             "transport de la colonne saturée de 1000 dans une colonne vide");
}
// Compare les mêmes paires de colonnes à la passe du pilote, y compris les
// hautes colonnes. Les stocks sont reconstruits en entiers de 64 bits, sans
// appeler les formules de la passe sous test.
void hydrostatique(bool gpu) {
    constexpr const char* texte =
#define SBX_NOYAU(...) #__VA_ARGS__
#include "../../engines/gpu/pores.inc"
#include "../../engines/pipes/tuyaux.inc"
#undef SBX_NOYAU
        "ivec4 couple(ivec2 p) { GlissementPore r=glissementPore(texelFetch(T,ivec2(0,0),0),texelFetch(T,ivec2(1,0),0));"
        "MouillagePore m=effetPores(ivec2(0,0));"
        "return p.x==0 ? r.source : (p.x==1 ? r.cible : (p.x==2 ? ivec4(r.variationEau,r.travailSolide,0,0)"
        " : (p.x==3 ? m.matiere : (p.x==4 ? m.energie : m.transport)))); }";
    constexpr const char* declarations = "uniform isampler2D T,F,N; uniform ivec2 taille,centre;"
        "uniform int phasePores,absorption,frottement,talus,seuil,rayon,mince; uniform ivec4 quantite;";
    sbx::gpu::Session session;
    Champ entree, sortie;
    GLuint shader=0;
    if (gpu) {
        shader=compilerPasse(declarations,texte,"couple");
        entree.creer(2,1); sortie.creer(6,1);
        verifier(shader && entree.creerGpu() && sortie.creerGpu(),"compilation de la passe hydrostatique");
        glUseProgram(shader); glUniform1i(glGetUniformLocation(shader,"talus"),160);
        glUniform2i(glGetUniformLocation(shader,"taille"),2,1);
    }
    auto gravite=[](ivec4 c) { return Entier(c.w)*c.x+Entier(c.y)*(2LL*c.x+c.y); };
    for (auto eaux : {ivec2(0,10000),ivec2(0,1000),ivec2(1000,0),ivec2(10000,10000),
                      ivec2(40000000,40001000),ivec2(0,100000000)}) {
        const ivec4 a(1000,eaux.x,250,250),b(0,eaux.y,0,0);
        Tuyaux k; auto r=k.glissementPore(a,b);
        if (gpu) {
            entree.lu={a,b}; entree.versGpu(); sbx::gpu::lier(shader,"T",0,entree.texture());
            sbx::gpu::dessiner(sortie.cibles[0]); sortie.versCpu();
            verifier(sortie.lu[0]==r.source && sortie.lu[1]==r.cible &&
                     sortie.lu[2]==ivec4(r.variationEau,r.travailSolide,0,0),"colonnes divergentes sur GPU");
            std::swap(entree.lu[0],entree.lu[1]); entree.versGpu();
            sbx::gpu::lier(shader,"T",0,entree.texture()); sbx::gpu::dessiner(sortie.cibles[0]); sortie.versCpu();
            verifier(sortie.lu[5]==ivec4(r.variationEau,0,r.travailSolide-r.variationEau,r.travailSolide),
                     "portage hydraulique issu de la passe réelle GPU");
        }
        const Entier delta=gravite(r.source)+gravite(r.cible)-gravite(a)-gravite(b);
        const double sec=2.5*(double(a.x)*a.x+double(b.x)*b.x-
                              double(r.source.x)*r.source.x-double(r.cible.x)*r.cible.x);
        verifier(delta==r.variationEau && std::max<Entier>(0,delta)==r.travailSolide && r.travailSolide<=sec,
                 "travail hydrostatique sur l'eau liée et la couche libre");
        verifier(((eaux.y-eaux.x)>=10000) == (r.source.x==a.x),"glissement admissible ou interdit");
    }
    for (int libre : {40000000,100000000}) {
        const ivec4 a(1024,libre,0,0),b(0,0,1,0);
        const ivec4 colonnes[2]={a,b};
        Tuyaux k; k.taille=ivec2(2,1); k.T={colonnes,2};
        const auto resultat=k.effetPores(ivec2(0));
        if (gpu) {
            entree.lu={a,b}; entree.versGpu(); sbx::gpu::lier(shader,"T",0,entree.texture());
            sbx::gpu::dessiner(sortie.cibles[0]); sortie.versCpu();
            verifier(sortie.lu[3]==resultat.matiere && sortie.lu[4]==resultat.energie,"sorption sous forte charge, GPU");
        }
        const auto c=resultat.matiere;
        const Entier dp=gravite(c)-gravite(a);
        verifier(c.w>0 && c.y+c.w==libre && resultat.energie.x==dp &&
                 resultat.energie.z==surface(c.w,256) && Entier(resultat.energie.w)==-dp-resultat.energie.z,
                 "premier moment et chaleur sous forte charge");
    }
    if (gpu) { entree.detruireGpu(); sortie.detruireGpu(); glDeleteProgram(shader); }
}

// Une seule goutte charge le grain au premier pas. Sa cavité le sépare ensuite
// du donneur pendant toute sa trajectoire. Les matériaux visibles et la masse
// retenue mesurée déterminent indépendamment m·g·Δy et le contact avec la roche.
void chuteIsolee(const sbx_engine& moteur, bool pbf, bool gpu) {
    using Monde=std::unique_ptr<sbx_world,decltype(moteur.world_destroy)>;
    for (bool humide : {false,true}) {
        std::array<uint8_t,w*h> initial{}, carte{};
        for (int y=0;y<h;++y) for (int x=0;x<w;++x)
            if (x==0 || y==0 || x==w-1 || y==h-1 || (!pbf && ((x==3 && y==3)||(x==4 && y==2))))
                initial[y*w+x]=SBX_ROCK;
        initial[2*w+2]=SBX_SAND;
        if (humide) initial[pbf ? w+2 : 2*w+3]=SBX_WATER;
        std::vector<int> cfg(moteur.presets[0].values,moteur.presets[0].values+moteur.setting_count);
        int gi=-1;
        for (int i=0;i<moteur.setting_count;++i) if(std::string(moteur.settings[i].id)=="gpu") gi=i;
        verifier(gi>=0,"réglage GPU absent pour la chute"); cfg[gi]=gpu;
        sbx_scene sc{w,h,initial.data(),nullptr,nullptr,1,SBX_SAND_ABSORPTION};
        Monde monde(moteur.world_create(&sc,cfg.data()),moteur.world_destroy);
        verifier(monde && moteur.setting(monde.get(),gi,-1)==int(gpu),"exécution de la chute sur le backend demandé");
        Entier masse=0; sbx_wetting_energy premiere{};
        bool enVol=false, impact=false;
        for (int t=1;t<=9;++t) {
            moteur.step(monde.get(),1); moteur.read_materials(monde.get(),carte.data());
            auto grain=std::find(carte.begin(),carte.end(),SBX_SAND);
            verifier(grain!=carte.end() && std::count(carte.begin(),carte.end(),SBX_SAND)==1,"grain isolé perdu");
            const int i=int(grain-carte.begin());
            sbx_retained_transport_energy natif{}; sbx_water_storage eau{}; sbx_wetting_energy echange{};
            verifier(moteur.water_storage(monde.get(),&eau) && moteur.wetting_energy(monde.get(),&echange) &&
                     moteur.retained_transport_energy(monde.get(),&natif),"lecture des stocks pendant la chute");
            if (t==1) {
                masse=eau.retained_water; premiere=echange;
                verifier((masse>0)==humide,"premier chargement du grain");
            }
            verifier(masse==eau.retained_water && premiere.surface==echange.surface && premiere.thermal==echange.thermal &&
                     premiere.potential==echange.potential && premiere.kinetic==echange.kinetic,"nouvel échange pendant la chute isolée");
            const bool pose=carte[i+w]==SBX_ROCK;
            const auto perte=256LL*masse*(i/w-2);
            verifier(natif.potential==-perte && natif.carrier_work==0 && natif.external_work==0,"altitude de la masse retenue");
            verifier(natif.kinetic==(pose ? 0 : perte) && natif.thermal==(pose ? perte : 0),"chute libre et chaleur au contact");
            enVol|=!pose && i/w>2; impact|=pose && i/w==h-2;
        }
        verifier(enVol && impact,"trajectoire et contact du grain");
    }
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
            sbx_retained_transport_energy tc{},tg{};
            verifier(moteur.retained_transport_energy(cpu.get(),&tc) && moteur.retained_transport_energy(gpu.get(),&tg),
                     "lecture énergie du transport");
            verifier(tc.potential==tg.potential && tc.kinetic==tg.kinetic && tc.thermal==tg.thermal &&
                     tc.carrier_work==tg.carrier_work && tc.external_work==tg.external_work &&
                     tc.potential+tc.kinetic+tc.thermal==tc.carrier_work+tc.external_work,"transport CPU/GPU");
            derniere=ec.thermal;
        }
        verifier((derniere>0)==(mode!=0),"témoin ou chaleur absente");
    }
}
}
int main(int argc, char** argv) {
    try {
        const bool gpu=argc==2 && std::string(argv[1])=="--exiger-gpu";
        hydrostatique(gpu);
        for (int backend=0;backend<=int(gpu);++backend) {
            chuteIsolee(*sbx_grid_engine(),false,backend!=0);
            chuteIsolee(*sbx_pbf_engine(),true,backend!=0);
        }
        if (gpu) {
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
