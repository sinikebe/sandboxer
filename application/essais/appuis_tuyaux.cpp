#include <sandboxer/pipes.h>
#include "../../engines/pipes/sol_charge.hpp"
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <memory>
#include <stdexcept>
#include <string>
#include <vector>

namespace {
void exiger(bool ok,const char* diagnostic) { if (!ok) throw std::runtime_error(diagnostic); }
void horizons() {
    SolCharge sol;
    sol.tasser(6144,5);
    exiger(sol.durete(6144)==5 && sol.durete(7000)==0,"un dépôt doit couvrir le sable tassé");
    sol.tasser(9000,2);
    sol.eroder(5900);
    exiger(sol.durete(5900)==5 && sol.durete(9000)==0,"l'érosion doit découvrir le premier horizon");
    sol.eroder(4700);
    exiger(sol.durete(5900)==0,"un comblement ne doit pas recréer une couche emportée");
}
void piedImmobile(const sbx_engine& m,const int* cfg,bool gpu) {
    constexpr int w=96,h=64,y=33;
    std::vector<uint8_t> mat(w*h,SBX_SAND);
    sbx_scene sc{w,h,mat.data(),nullptr,nullptr,1,SBX_SAND_FOOTPRINTS};
    std::unique_ptr<sbx_world,decltype(m.world_destroy)> monde(m.world_create(&sc,cfg),m.world_destroy);
    auto* a=monde.get(); exiger(a && m.setting(a,0,-1)==int(gpu),"backend du pied immobile");
    const sbx_sand_load pieds[]={{21,22,y,.5f,-1},{46,47,y,.5f,0},{71,72,y,.5f,1}};
    double travail=0, chaleur=0;
    for (int t=1;t<=3000;++t) {
        exiger(m.apply_sand_loads(a,pieds,3)==3,"pied stationnaire sans appui");
        m.step(a,1);
        if(t%500!=0) continue;
        sbx_sand_load_energy e{}; m.sand_load_energy(a,&e);
        if (t==500) {
            exiger(e.external_work>0,"la première empreinte doit se former");
            travail=e.external_work; chaleur=e.thermal;
        } else exiger(e.external_work==travail && e.thermal==chaleur,
                      "la semelle immobile travaille encore sur son propre bourrelet");
    }
    for (int i=0;i<18;++i)m.deposit(a,46,y,0,SBX_SAND);
    m.apply_sand_loads(a,pieds,3);
    sbx_sand_load_energy avecDepot{}; m.sand_load_energy(a,&avecDepot);
    exiger(avecDepot.external_work>travail,"la vraie couche neuve doit pouvoir s'enfoncer");
}
std::vector<double> essai(bool gpu) {
    constexpr int w=64,h=64,x=32,y=32;
    const auto& m=*sbx_pipes_engine();
    std::vector<std::uint8_t> mat(w*h,SBX_SAND),ombre(w*h);
    mat[y*w+3]=SBX_ROCK;
    const sbx_scene sc{w,h,mat.data(),nullptr,nullptr,1,SBX_SAND_FOOTPRINTS};
    std::vector<int> cfg(m.presets[0].values,m.presets[0].values+m.setting_count);
    int index=0;
    while (index<m.setting_count && std::string(m.settings[index].id)!="gpu") ++index;
    exiger(index<m.setting_count,"réglage GPU absent");
    cfg[index]=gpu;
    piedImmobile(m,cfg.data(),gpu);
    std::unique_ptr<sbx_world,decltype(m.world_destroy)> monde(m.world_create(&sc,cfg.data()),m.world_destroy);
    exiger(monde && m.setting(monde.get(),index,-1)==int(gpu),"backend demandé indisponible");
    auto* a=monde.get();
    const auto masse=m.sand_mass(a);
    std::vector<double> trace;
    auto presser=[&](int colonne,float p) {
        const sbx_sand_load semelle{colonne,colonne+1,y,p,1};
        sbx_sand_load_energy av{},ap{};
        exiger(m.sand_load_energy(a,&av),"énergie avant contact");
        const int accepte=m.apply_sand_loads(a,&semelle,1);
        exiger(m.sand_load_energy(a,&ap),"énergie après contact");
        const double travail=ap.external_work-av.external_work;
        exiger(travail==(ap.potential-av.potential)+(ap.thermal-av.thermal) && ap.thermal>=av.thermal,
               "travail, gravité et chaleur conduite dans le substrat");
        trace.insert(trace.end(),{double(accepte),travail,ap.potential,ap.thermal});
        return travail;
    };
    exiger(presser(3,.5f)==0,"appui sur roche");
    // Les deux nuances sur le plateau uniforme bornent indépendamment
    // le volume chassé. Leur intersection donne ici exactement 1024.
    m.read_shades(a,ombre.data());
    int initial=ombre[y*w+x];
    const double travail=presser(x,.5f);
    m.read_shades(a,ombre.data());
    const int q=(initial-ombre[y*w+x])*64;
    exiger(q>0 && q==(ombre[y*w+x+1]-initial)*64,"volume local déplacé");
    sbx_sand_load_energy ext{}; m.sand_load_energy(a,&ext);
    exiger(travail==2.*q*.5*h*640 && ext.potential==5.*q*q && m.sand_mass(a)==masse,
           "variation mesurée du premier moment du sable sec");
    // La semelle finit immobile. Une nouvelle couche sableuse à cette
    // coordonnée doit s'enfoncer même si le sol qui la porte est durci.
    for (int i=0;i<8;++i) presser(x,.5f);
    exiger(presser(x,.5f)==0,"le support durci au repos travaille encore");
    for (int i=0;i<18;++i) m.deposit(a,x,y,0,SBX_SAND);
    exiger(m.sand_mass(a)==masse+18*512 && presser(x,.5f)>0,"le sable fraîchement versé ne cède plus");
    for (int i=0;i<8;++i) presser(x,.5f);
    exiger(presser(x,.5f)==0,"seconde couche non consolidée");
    for (int i=0;i<40;++i) m.deposit(a,x-1,y,0,SBX_SAND);
    m.step(a,12);
    exiger(presser(x,.5f)>0,"les grains arrivés par le glissement doivent renouveler la surface");
    // Deux couches d'eau de hauteurs connues reposent sur le sable. Déplacer
    // le substrat change la hauteur des deux liquides pendant le contact.
    const sbx_scene avecEau{w,h,mat.data(),nullptr,nullptr,1,SBX_SAND_FOOTPRINTS|SBX_SAND_ABSORPTION};
    std::unique_ptr<sbx_world,decltype(m.world_destroy)> bassin(m.world_create(&avecEau,cfg.data()),m.world_destroy);
    a=bassin.get();
    exiger(a && m.setting(a,index,-1)==int(gpu),"backend du bassin");
    for (int i=0;i<6;++i) m.deposit(a,x,y,0,SBX_WATER);
    m.deposit(a,x+1,y,0,SBX_WATER);
    const double sousEau=presser(x,.5f);
    m.sand_load_energy(a,&ext);
    sbx_retained_transport_energy porte{};
    exiger(m.retained_transport_energy(a,&porte) && porte.external_work==2.*q*(512-6*512) &&
           porte.potential==porte.external_work && porte.carrier_work==0 && porte.thermal==0 && porte.kinetic==0,
           "travail hydrostatique externe lu dans le sous-système aqueux");
    exiger(sousEau==travail && ext.potential==5.*q*q+2.*q*(512-6*512),
           "centre de masse des liquides sur le support déplacé");
    m.step(a,24);
    sbx_water_storage eau1{},eau2{};
    exiger(m.water_storage(a,&eau1) && eau1.retained_water>0,"aucune rétention avant appui humide");
    sbx_retained_transport_energy avantPied{},apresPied{};
    m.retained_transport_energy(a,&avantPied);
    for (int i=0;i<8;++i) presser(x+(i%3),.15f);
    m.retained_transport_energy(a,&apresPied);
    exiger(apresPied.external_work-avantPied.external_work==apresPied.potential-avantPied.potential &&
           apresPied.carrier_work==avantPied.carrier_work && apresPied.thermal==avantPied.thermal,
           "travail du pied sur le liquide dissocié du glissement natif");
    exiger(m.water_storage(a,&eau2) && eau1.free_water==eau2.free_water &&
           eau1.retained_water==eau2.retained_water && m.sand_mass(a)==masse,
           "masse et pores lors du refoulement humide");
    m.read_shades(a,ombre.data());
    for (int i=x-3;i<=x+4;++i) trace.push_back(ombre[y*w+i]);
    return trace;
}
}
int main(int argc,char** argv) {
    try {
        sbx_set_thread_count(1);
        horizons(); const auto cpu=essai(false);
        if (argc==2 && std::string(argv[1])=="--exiger-gpu") exiger(cpu==essai(true),"divergence CPU/GPU");
    } catch (const std::exception& e) {std::fprintf(stderr,"%s\n",e.what());return 1;}
    return 0;
}
