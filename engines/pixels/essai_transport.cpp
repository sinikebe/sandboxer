#include "cpp-sdl2/world.hpp"
#include <sandboxer/lbm.h>
#include <sandboxer/pixels.h>
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <memory>
#include <vector>

namespace {
using namespace sandboxer;
bool proche(double a, double b) { return std::abs(a-b) < 1e-8 * std::max({1.,std::abs(a),std::abs(b)}); }

bool chute() {
    constexpr int w=7, h=20, x=3, depart=2, sol=h-2, q=World::poreCapacity/2;
    World humide(w,h,true), sec(w,h,true);
    for (auto* monde : {&humide,&sec}) {
        for (int y=0;y<h;++y) for (int col=0;col<w;++col)
            if (col!=x || y>sol) monde->set(col,y,Material::Rock);
        State grain{}; grain.water.amount=monde==&humide ? q : 0;
        monde->set(x,depart,Material::Sand,grain);
    }
    int poses=0;
    for (int t=0;t<45;++t) {
        humide.step(); sec.step();
        int y=0; while(y<h && humide.at(x,y)!=Material::Sand) ++y;
        if(y==h || sec.at(x,y)!=Material::Sand) return false;
        const auto grain=humide.state(x,y).water;
        const auto v=grain.velocity;
        const double potentiel=grain.amount*(depart-y), cinetique=.5*grain.amount*(v.x*v.x+v.y*v.y);
        const auto e=humide.transportEnergy();
        const auto temoin=sec.transportEnergy();
        std::int64_t libre, retenue; humide.waterStorage(libre,retenue);
        if (libre || retenue!=q || grain.amount!=q || !proche(potentiel,e.potential) || !proche(cinetique,e.kinetic) ||
            !proche(grain.grainHeat,e.thermal) || !proche(potentiel+cinetique+grain.grainHeat,0.) ||
            e.carrier_work || e.external_work || temoin.potential || temoin.kinetic || temoin.thermal ||
            sec.state(x,y).water.grainHeat || humide.wettingEnergy().thermal) return false;
        if(y<sol && (grain.grainHeat || !(cinetique>0.))) return false;
        if (y==sol) {
            ++poses;
            if (poses>1 && (cinetique || !proche(grain.grainHeat,q*(sol-depart)))) return false;
        }
    }
    return poses>=2;
}

bool train(int n, bool mixed, int parity) {
    constexpr int w=7,h=30,x=3,start=2,floor=h-2;
    World world(w,h,true);
    for (int y=0;y<h;++y) for (int col=0;col<w;++col)
        if(col!=x || y>floor) world.set(col,y,Material::Rock);
    if (parity) world.step();
    int mass=0;
    for (int y=start;y<start+n;++y) {
        State grain{}; grain.water.amount=!mixed || (y-start)%2==0 ? World::poreCapacity : 0;
        grain.water.velocity={0.,.125,0,1}; grain.water.inFlight=1;
        mass+=grain.water.amount; world.set(x,y,Material::Sand,grain);
    }
    double settled=-1.;
    for (int t=0;t<3*h;++t) {
        world.step();
        const auto balance=world.transportEnergy();
        int count=0,last=-1; double heat=0.;
        for (int y=0;y<h;++y) if(world.at(x,y)==Material::Sand) {
            auto grain=world.state(x,y).water; ++count; last=y; heat+=grain.grainHeat;
        }
        std::int64_t free,retained; world.waterStorage(free,retained);
        if(count!=n || free || retained!=mass || (last<floor && balance.thermal!=0.) ||
           !proche(heat,balance.thermal+world.wettingEnergy().thermal)) return false;
        if(t>=2*h) {
            if (settled<0.) settled=balance.thermal;
            if (settled<=0. || !proche(settled,balance.thermal)) return false;
        }
    }
    return true;
}

// The host first wets the sole grain by real sorption, then inserts a body
// on it. The sealed chamber offers one actual empty neighbour: either one
// row higher, or on the same row. No simulation step separates the two
// snapshots. The grain's full load and position are read through the SDK.
bool pousser(const sbx_engine& e,bool lever,double g) {
    constexpr int w=7,h=12,x=3,y=8,source=y*w+x;
    std::vector<uint8_t> image(w*h,SBX_ROCK);
    image[source]=SBX_SAND; image[source-1]=SBX_WATER;
    const int place=source+(lever?-w:1); image[place]=SBX_AIR;
    sbx_scene sc{w,h,image.data(),nullptr,nullptr,1,SBX_SAND_ABSORPTION};
    std::unique_ptr<sbx_world,decltype(e.world_destroy)> monde(e.world_create(&sc,nullptr),e.world_destroy);
    if (!monde) return false;
    e.step(monde.get(),16);
    sbx_water_storage eau{}; sbx_retained_transport_energy avant{},apres{};
    e.read_materials(monde.get(),image.data());
    if (image[source]!=SBX_SAND || image[place]!=SBX_AIR || !e.water_storage(monde.get(),&eau) ||
        !eau.retained_water || !e.retained_transport_energy(monde.get(),&avant)) return false;
    const sbx_span corps{y,x,x+1,SBX_SPAN_MOVING};
    if (!e.occupy(monde.get(),&corps,1)) return false;
    e.read_materials(monde.get(),image.data());
    const auto grain=std::find(image.begin(),image.end(),SBX_SAND);
    if (grain==image.end() || grain-image.begin()!=place || image[source]!=SBX_BODY ||
        !e.retained_transport_energy(monde.get(),&apres)) return false;
    const double travail=eau.retained_water*g*(y-(grain-image.begin())/w);
    sbx_water_storage fin{};
    return e.water_storage(monde.get(),&fin) && fin.free_water==eau.free_water && fin.retained_water==eau.retained_water &&
        proche(apres.external_work-avant.external_work,travail) && proche(apres.potential-avant.potential,travail) &&
        proche(apres.kinetic,avant.kinetic) && proche(apres.thermal,avant.thermal);
}
}
int main() {
    sbx_set_thread_count(1);
    bool trains=true;
    for (int n : {2,8}) for (bool mixed : {false,true}) for (int parity : {0,1}) trains &= train(n,mixed,parity);
    if (trains && chute() && pousser(*sbx_pixels_engine(),false,1.) && pousser(*sbx_pixels_engine(),true,1.) &&
        pousser(*sbx_lbm_engine(),false,.054f/12) && pousser(*sbx_lbm_engine(),true,.054f/12)) return 0;
    std::fputs("Pixels: transport du grain humide, chute, choc ou levage incorrect\n",stderr);
    return 1;
}
