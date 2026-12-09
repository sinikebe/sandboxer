#include "cpp-sdl2/world.hpp"
#include <algorithm>
#include <cmath>
#include <cstdio>

namespace {
using namespace sandboxer;
constexpr int W=38, H=28, Y=12, X=16;
struct Stocks { double potential{}, thermal{}, kinetic{}; int sand{}, free{}, bound{}; };
Stocks stocks(const World& world) {
    Stocks s;
    for (int y=0;y<H;++y) for (int x=0;x<W;++x) {
        const auto m=world.at(x,y); const auto st=world.state(x,y);
        if (m!=Material::Water && m!=Material::Sand) continue;
        int mass=st.water.amount;
        if (m==Material::Sand) { ++s.sand; s.bound+=mass; mass+=2*World::waterUnit; }
        else s.free+=mass;
        s.potential-=y*mass;
        s.thermal+=st.water.grainHeat;
        auto v=st.water.velocity; s.kinetic+=.5*mass*(v.x*v.x+v.y*v.y);
    }
    return s;
}
int firstSand(const World& world,int x) {
    for (int y=0;y<H;++y) if (world.at(x,y)==Material::Sand) return y;
    return H;
}
bool close(double a,double b) { return std::abs(a-b)<1e-8*std::max({1.,std::abs(a),std::abs(b)}); }
bool caseBed(bool wet, float pressure, int width, double& work, int& cut) {
    World world(W,H,wet,true);
    for (int y=0;y<H;++y) for (int x=0;x<W;++x) {
        if (x==0 || x==W-1 || y==H-1) world.set(x,y,Material::Rock);
        else if (y>=Y) {
            State st{}; if (wet) st.water.amount=World::poreCapacity;
            st.water.velocity={.002*x,-.003*y,0,1};
            world.set(x,y,Material::Sand,st);
        } else if (wet && y>=Y-2) world.set(x,y,Material::Water);
    }
    const SbxAppuiSable buried{X,X+1,Y+1,1.f,0};
    world.set(X-2,Y-1,Material::Rock);
    const SbxAppuiSable underRock{X-2,X-1,Y,1.f,0};
    if (world.applySandLoads(&buried,1) || world.applySandLoads(&underRock,1)) return false;
    auto before=stocks(world);
    double oldWork=0.; int last=0;
    for (int t=0;t<32;++t) {
        SbxAppuiSable contact{X,X+width,firstSand(world,X),pressure,1};
        if (!world.applySandLoads(&contact,1)) return false;
        const auto e=world.loadEnergy(); const auto now=stocks(world);
        if (!close(now.potential-before.potential,e.potential) || !close(now.kinetic-before.kinetic,e.kinetic) ||
            !close(now.thermal-before.thermal,e.thermal) || !close(e.external_work,e.thermal+e.potential) ||
            now.sand!=before.sand || now.free!=before.free || now.bound!=before.bound) return false;
        // Each yielded pixel travels a unit vertical stroke under its own force.
        double strokes=e.external_work / (pressure*double(H)*2.*World::waterUnit);
        if (!close(strokes,std::round(strokes))) return false;
        if (e.external_work>oldWork) last=t;
        oldWork=e.external_work;
        if (t==0) { cut=0; for(int x=X;x<X+width;++x) cut+=firstSand(world,x)-Y; }
    }
    work=oldWork;
    return last<15 && firstSand(world,X)<=Y+4;
}
}
int main() {
    double weak,dry,wet,high,wide; int a,b,c,d,e;
    if (!caseBed(false,.02f,1,weak,a) || !caseBed(false,3.f/H,1,dry,b) || !caseBed(true,3.f/H,1,wet,c) ||
        !caseBed(true,.8f,1,high,d) || !caseBed(false,.8f,5,wide,e) ||
        weak!=0. || dry<=0. || wet!=0. || high<=0. || e<=b) {
        std::fputs("Pixels: profil, masse, travail ou durcissement des appuis incorrect\n",stderr); return 1;
    }
    return 0;
}
