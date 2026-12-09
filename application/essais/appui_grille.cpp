// Grille and PBF keep actual thermal stocks on sand. A known load moves one
// grain up one cell; releasing its supporting platform then advects its heat.
#include <sandboxer/grid.h>
#include <sandboxer/pbf.h>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <memory>
#include <stdexcept>
#include <string>
#include <vector>

namespace {
void require(bool ok, const char* message) { if (!ok) throw std::runtime_error(message); }
using World = std::unique_ptr<sbx_world, void (*)(sbx_world*)>;
struct Snapshot {
    std::vector<uint8_t> materials, saturation;
    std::vector<int16_t> temperature;
    sbx_sand_load_energy work{};
    sbx_water_storage water{};
};

Snapshot read(const sbx_engine& e, sbx_world* world, int w, int h) {
    Snapshot s;
    s.materials.resize(std::size_t(w)*h);
    s.saturation.resize(s.materials.size());
    s.temperature.resize(s.materials.size());
    e.read_materials(world,s.materials.data());
    e.read_sand_saturation(world,s.saturation.data());
    require(e.sand_load_energy(world,&s.work) && e.water_storage(world,&s.water),"energy or water inventory");
    for (int i=0; i<w*h; ++i) {
        sbx_pixel p{};
        require(e.inspect(world,i%w,i/w,&p) && p.material==s.materials[i] && p.sand_saturation==s.saturation[i],"inconsistent inspection");
        if (p.material==SBX_SAND) require(p.has_state,"missing sand temperature");
        s.temperature[i]=p.temperature;
    }
    return s;
}

void compare(const Snapshot& a,const Snapshot& b) {
    require(a.materials==b.materials && a.temperature==b.temperature && a.saturation==b.saturation,"CPU/GPU material or transported heat");
    require(a.water.free_water==b.water.free_water && a.water.retained_water==b.water.retained_water &&
            a.work.external_work==b.work.external_work && a.work.thermal==b.work.thermal &&
            a.work.potential==b.work.potential,"CPU/GPU energy or water");
}

void platform(const sbx_engine& e,int w,int h,int setting,bool gpu) {
    const int x=w/2,y=h/3,mass=e.setting_count==1 ? 2560 : 640;
    const int weight=256*mass;
    std::vector<uint8_t> grid(w*h,SBX_AIR);
    for (int i=x-2;i<=x+2;++i) grid[y*w+i]=SBX_SAND;
    std::vector<int16_t> t(grid.size(),-7);
    t[y*w+x+1]=12;  // A second grain starts at a different temperature.
    const sbx_scene sc{w,h,grid.data(),t.data(),nullptr,17,SBX_SAND_FOOTPRINTS};
    const int settings[]{int(gpu),setting};
    World world(e.world_create(&sc,settings),e.world_destroy);
    require(world && e.setting(world.get(),0,-1)==int(gpu),"requested backend unavailable");
    const sbx_sand_load load{x,x+1,y,.5f,1};
    require(!e.apply_sand_loads(world.get(),&load,1),"free-falling sand accepted a load");
    const sbx_span platform{y+1,x-3,x+4,SBX_SPAN_FIXED};
    const sbx_span foot{y-1,x,x+1,SBX_SPAN_MOVING};
    const sbx_span supports[]{platform,foot};
    require(e.occupy(world.get(),supports,2),"platform and foot");
    const auto initial=read(e,world.get(),w,h);
    require(e.apply_sand_loads(world.get(),&load,1)==1,"host foot on sand supported by a platform");
    const auto loaded=read(e,world.get(),w,h);
    long heat=0,altitude=0;
    for (int i=0;i<w*h;++i) {
        if (loaded.materials[i]==SBX_SAND) {heat+=loaded.temperature[i]; altitude-=i/w;}
        if (initial.materials[i]==SBX_SAND) {heat-=initial.temperature[i]; altitude+=i/w;}
    }
    require(altitude==1 && loaded.work.potential==altitude*double(weight) && loaded.work.external_work==.5*h*weight,"weighted grain height or applied work");
    require(loaded.work.thermal==heat*double(weight) && loaded.work.thermal+loaded.work.potential==loaded.work.external_work,"stored heat differs from work less lift");
    require(loaded.materials[y*w+x]==SBX_AIR && loaded.temperature[(y-1)*w+x+1]==12,"wrong berm or misplaced original hot grain");
    require(e.occupy(world.get(),nullptr,0),"platform release");
    if (gpu) {
        e.step(world.get(),2);
        require(e.setting(world.get(),0,0)==0 && e.setting(world.get(),0,1)==1,"hot backend change");
    }
    e.step(world.get(),2*h+3-int(gpu)*2);
    const auto fallen=read(e,world.get(),w,h);
    long after=0;
    for (int i=0;i<w*h;++i)
        if (fallen.materials[i]==SBX_SAND) {
            require(i/w>=h-2,"hot sand left aloft after platform removal");
            after+=fallen.temperature[i];
        }
    require(std::count(fallen.materials.begin(),fallen.materials.end(),SBX_SAND)==5 && after==heat+12-4*7,"thermal or sand mass lost in free fall");
}

void wetPair(const sbx_engine& e,int w,int h,int setting,bool withGpu) {
    const int x=w/2;
    const int spacing=e.setting_count==1 ? 1 : (w+(setting?640:320)-1)/(setting?640:320);
    // The last full liquid particle is sampled immediately above the bed,
    // also in the coarse spacing used at 644 pixels in PBF.
    const int y=(h/2)/spacing*spacing+spacing/2+1;
    std::vector<uint8_t> cells(w*h,SBX_ROCK);
    for (int j=1;j<h-1;++j)
        for (int i=x-7;i<=x+7;++i) cells[j*w+i]=j>=y ? SBX_SAND : j>=y-3 ? SBX_WATER : SBX_AIR;
    const sbx_scene sc{w,h,cells.data(),nullptr,nullptr,1,SBX_SAND_FOOTPRINTS|SBX_SAND_ABSORPTION};
    const int cpu[]{0,setting}, other[]{int(withGpu),setting};
    World a(e.world_create(&sc,cpu),e.world_destroy),b(e.world_create(&sc,other),e.world_destroy);
    require(a && b && e.setting(b.get(),0,-1)==other[0],"wet backend unavailable");
    e.step(a.get(),12);e.step(b.get(),12);
    auto previous=read(e,a.get(),w,h); compare(previous,read(e,b.get(),w,h));
    require(previous.water.retained_water>0,"dry wet-control bed");
    const auto total=previous.water.free_water+previous.water.retained_water;
    for(int count=0;count<10;++count) {
        int surface=0;
        while(surface<h && previous.materials[surface*w+x]!=SBX_SAND) ++surface;
        require(surface<h,"no supporting grain");
        const sbx_sand_load l{x,x+1,surface,.75f,1};
        require(e.apply_sand_loads(a.get(),&l,1)==1 && e.apply_sand_loads(b.get(),&l,1)==1,"wet contact rejected");
        auto loaded=read(e,a.get(),w,h);compare(loaded,read(e,b.get(),w,h));
        require(loaded.water.free_water==previous.water.free_water && loaded.water.retained_water==previous.water.retained_water,"load changed water mass");
        require(loaded.work.external_work==loaded.work.thermal+loaded.work.potential,"unbalanced work on wet sand");
        if (!count) require(loaded.work.external_work>0 && loaded.materials[surface*w+x]!=SBX_SAND &&
                            loaded.saturation[surface*w+x+1]==previous.saturation[surface*w+x],"wet grain did not carry its water");
        if (count>=6) require(loaded.work.external_work==previous.work.external_work,"stationary load kept adding energy");
        previous=std::move(loaded);
    }
    e.step(a.get(),5);e.step(b.get(),5);
    const auto last=read(e,a.get(),w,h);compare(last,read(e,b.get(),w,h));
    require(last.water.free_water+last.water.retained_water==total,"water drift after release");
}
}

int main(int argc,char** argv) {
    sbx_set_thread_count(1);
    const bool gpu=argc==2 && std::string(argv[1])=="--exiger-gpu";
    for (const auto* e : {sbx_grid_engine(),sbx_pbf_engine()})
        for (int s=0;s<(e->setting_count==1 ? 1 : 2);++s)
            for (auto size : {std::array<int,2>{20,16},{322,18},{644,20}}) {
                try {
                    platform(*e,size[0],size[1],s,gpu);
                    wetPair(*e,size[0],size[1],s,gpu);
                } catch(const std::exception& ex) {
                    std::fprintf(stderr,"%s %dx%d setting %d gpu %d: %s\n",e->id,size[0],size[1],s,gpu,ex.what());
                    return 1;
                }
            }
    return 0;
}
