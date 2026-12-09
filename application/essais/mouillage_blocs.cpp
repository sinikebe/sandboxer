// Fixed lattice faces isolate wetting from the native density permutation.
// The expected energies are reconstructed from positions and stored parcels.
#include "blocks/wet_sand.hpp"
#include <sandboxer/margolus.h>
#include <sandboxer/principal.h>

#include <algorithm>
#include <array>
#include <cstdio>
#include <memory>

namespace {
constexpr int width = 4, height = 4, stride = LARGEUR_LIGNE(width);
constexpr int index(int x, int y) { return (y + 1) * stride + x + 1; }

bool fixedFace(int dx, int dy, int temperature, bool wall) {
    std::array<std::uint8_t, TAILLE_GRILLE(width, height)> cells{};
    cells.fill(ROCHE);
    grille g{width, height, stride, height + 2, cells.data()};
    const int grain = index(1, 1 + std::max(0, dy)) + dx;
    const int water = index(1, 1 - std::min(0, dy));
    cells[water] = EAU;
    if (!wall) cells[grain] = SABLE;
    std::array<std::int16_t, width * height> temperatures{};
    temperatures.fill(std::int16_t(temperature));
    SbxScene scene{};
    scene.temperature = temperatures.data();
    scene.interactions = SBX_ABSORPTION;
    sbx::blocks::WetSand pores;
    pores.initialize(g, scene, 1);
    // Repeated visits keep the grains fixed even when sand is above water.
    // In a mobile column the native density rule makes the sand fall.
    for (int step = 0; step < 48; ++step) {
        pores.exchange(cells.data(), nullptr, index(1, 1), stride, 0);
        const auto stocks = pores.water(g);
        const int retained = int(stocks.retenue);
        const int rise = water / stride - grain / stride;
        const int finalAmount = wall ? 0 : (rise > 0 ? 14 : 16);
        const int expectedAmount = std::min(finalAmount, 2 * (step + 1));
        const int potential = 4 * retained * rise;
        const int surface = (16 - retained) * (16 - retained) - 16 * 16;
        const auto grainHeat = pores.sensibleHeat(grain);
        const auto freeHeat = pores.sensibleHeat(water);
        const auto heating = grainHeat + freeHeat - 64 * temperature;
        const auto e = pores.energy();
        if (retained != expectedAmount || stocks.libre != 64 - retained ||
            grainHeat != retained * temperature - potential - surface ||
            freeHeat != stocks.libre * temperature || potential + surface + heating != 0 ||
            e.potential != potential || e.surface != surface || e.thermal != heating || e.kinetic != 0)
            return false;
    }
    return true;
}

bool capillaryColumn() {
    // All water starts at the foot of a ten-grain wick. Independently sum
    // gravity over the actual elevations and interface energy over each pore.
    constexpr int h = 12, line = LARGEUR_LIGNE(1);
    std::array<std::uint8_t, TAILLE_GRILLE(1, h)> cells{};
    cells.fill(ROCHE);
    grille g{1, h, line, h + 2, cells.data()};
    for (int y = 0; y < 10; ++y) *cellule(&g, 0, y) = SABLE;
    *cellule(&g, 0, 10) = EAU;
    SbxScene scene{};
    scene.interactions = SBX_ABSORPTION;
    sbx::blocks::WetSand pores;
    pores.initialize(g, scene, 1);
    for (int step = 0; step < 300; ++step) {
        const int phase = step % 2;
        for (int y = phase; y + 1 < g.hp; y += 2)
            pores.exchange(cells.data(), nullptr, y * line, line, 0);
        long bound = 0, potential = 0, surface = 0, heat = 0;
        for (int y = 0; y <= 10; ++y) {
            const int k = (y + 1) * line + 1;
            const int n = (pores.saturation(cells[k], k) * 16 + 127) / 255;
            bound += n;
            potential += 4 * (10 - y) * n;
            surface += (16 - n) * (16 - n) - 256;
            heat += pores.sensibleHeat(k);
        }
        const auto water = pores.water(g);
        const auto e = pores.energy();
        if (bound != water.retenue || bound + water.libre != 64 ||
            potential != e.potential || e.surface != surface || e.thermal != heat ||
            potential + surface + heat != 0 || pores.saturation(SABLE, line + 1) != 0)
            return false;
    }
    return pores.saturation(SABLE, 9 * line + 1) > 0;
}

bool partialWaterColumn(int column) {
    std::array<std::uint8_t, TAILLE_GRILLE(width, height)> cells{};
    cells.fill(ROCHE);
    grille g{width, height, stride, height + 2, cells.data()};
    const int top = index(1, 1), bottom = top + stride;
    const int grain = bottom + (column ? 1 : -1);
    cells[top] = cells[bottom] = EAU;
    cells[grain] = SABLE;
    std::array<std::int16_t, width * height> temperatures{};
    temperatures.fill(-3);
    temperatures[width + 1] = 17;
    SbxScene scene{};
    scene.temperature = temperatures.data();
    scene.interactions = SBX_ABSORPTION;
    sbx::blocks::WetSand water;
    water.initialize(g, scene, 1);

    // The lower pixel gives two quanta to a grain outside the next block.
    water.exchange(cells.data(), nullptr, std::min(grain, bottom), stride, 0);
    if (water.quantityAt(EAU, bottom) != 62 || water.quantityAt(SABLE, grain) != 2) return false;
    // With only rock and free water in that block, it must still refill.
    if (water.exchange(cells.data(), nullptr, top - column, stride, 0) != sbx::blocks::WetSand::Transferred ||
        water.exchange(cells.data(), nullptr, top - column, stride, 0) != 0) return false;
    const auto energy = water.energy();
    return water.quantityAt(EAU, top) == 62 && water.quantityAt(EAU, bottom) == 64 &&
           water.sensibleHeat(top) == 62 * 17 && water.sensibleHeat(bottom) == 62 * -3 + 2 * 17 + 8 &&
           energy.potential == -8 && energy.surface == -60 && energy.thermal == 68;
}

bool imposedTransport() {
    constexpr int W=4, H=8, L=LARGEUR_LIGNE(W);
    std::array<std::uint8_t,TAILLE_GRILLE(W,H)> cells{};
    cells.fill(ROCHE);
    grille g{W,H,L,H+2,cells.data()};
    const int grain=4*L+2;
    cells[grain]=SABLE; cells[grain+1]=EAU;
    SbxScene scene{}; scene.interactions=SBX_ABSORPTION;
    sbx::blocks::WetSand water;
    water.initialize(g,scene,1);
    for(int i=0;i<16;++i) water.exchange(cells.data(),nullptr,grain,L,0);
    const auto initial=water.water(g);
    if(initial.retenue!=16) return false;
    const auto sensible=water.sensibleHeat(grain);
    const auto lift=[&](int from,int to) {
        cells[to]=AIR;
        water.imposedSwap(from,to,cells[from],cells[to],L);
        std::swap(cells[from],cells[to]);
        const auto e=water.transportEnergy();
        const int expected=4*16*(grain/L-to/L);
        return e.external_work==expected && e.potential==expected && !e.kinetic && !e.thermal &&
               !e.carrier_work && water.kineticEnergy(to)==0 && water.sensibleHeat(to)==sensible &&
               water.water(g).retenue==initial.retenue;
    };
    // Two rows raised, one horizontal move, then a controlled lowering.
    if(!lift(grain,grain-2*L) || !lift(grain-2*L,grain-2*L+1) || !lift(grain-2*L+1,grain-1)) return false;
    // The native surface replacement drops the sand column by one row.
    const int k=grain-1;
    cells[k+L]=EAU;
    water.depositWater(k+L,0);
    cells[k+L+1]=AIR;
    water.lowerJet(k+L,k+L+1,k,L);
    cells[k]=AIR; cells[k+L]=SABLE; cells[k+L+1]=EAU;
    auto e=water.transportEnergy();
    if(e.potential!=-64 || e.kinetic!=64 || e.thermal || e.external_work ||
       water.kineticEnergy(k+L)!=64 || water.sensibleHeat(k+L)!=sensible) return false;
    water.resolveImpacts(g);
    e=water.transportEnergy();
    return e.potential==-64 && !e.kinetic && e.thermal==64 &&
           water.sensibleHeat(k+L)==sensible+64 && !water.kineticEnergy(k+L);
}

bool fallingGrain(const sbx_engine& e,const int* settings,bool wet,int threads) {
    // At equilibrium a sideways water pocket has completely wetted the
    // isolated grain. The rest of the shaft is air up to its rock floor.
    constexpr int W=260,H=26,x=126,start=4,floor=21;
    std::vector<std::uint8_t> cells(W*H,SBX_ROCK);
    for(int y=1;y<floor;++y) cells[y*W+x]=SBX_AIR;
    cells[start*W+x]=SBX_SAND;
    cells[start*W+x-1]=wet ? SBX_WATER : SBX_ROCK;
    const sbx_scene sc{W,H,cells.data(),nullptr,nullptr,11,SBX_SAND_ABSORPTION};
    sbx_set_thread_count(threads);
    const auto world=std::unique_ptr<sbx_world,decltype(e.world_destroy)>(e.world_create(&sc,settings),e.world_destroy);
    const sbx_span platform{start+1,x,x+1,SBX_SPAN_FIXED};
    if(!world || !e.retained_transport_energy || !e.occupy(world.get(),&platform,1)) return false;
    e.step(world.get(),64);
    sbx_wetting_energy initial{};
    sbx_water_storage storage{};
    if(!e.wetting_energy(world.get(),&initial) || !e.water_storage(world.get(),&storage) ||
       storage.retained_water!=(wet ? 16 : 0) || initial.thermal!=(wet ? 256 : 0)) return false;
    if(!e.occupy(world.get(),nullptr,0)) return false;
    bool seenFalling=false,seenLanded=false;
    for(int t=0;t<50;++t) {
        e.step(world.get(),1);
        e.read_materials(world.get(),cells.data());
        const auto grain=std::find(cells.begin(),cells.end(),uint8_t(SBX_SAND));
        if(grain==cells.end()) return false;
        const int y=int(grain-cells.begin())/W;
        if(int(grain-cells.begin())%W!=x || y<start || y>=floor) return false;
        const bool landed=y==floor-1;
        sbx_retained_transport_energy move{};
        sbx_wetting_energy pore{};sbx_water_storage current{};sbx_pixel pixel{};
        if(!e.retained_transport_energy(world.get(),&move) || !e.wetting_energy(world.get(),&pore) ||
           !e.water_storage(world.get(),&current) || !e.inspect(world.get(),x,y,&pixel)) return false;
        const auto loss=4*storage.retained_water*(y-start);
        if(current.free_water!=storage.free_water || current.retained_water!=storage.retained_water ||
           pore.thermal!=initial.thermal || pore.surface!=initial.surface || pore.potential!=initial.potential ||
           move.potential!=-loss || move.kinetic!=(landed ? 0 : loss) || move.thermal!=(landed ? loss : 0) ||
           move.carrier_work || move.external_work || pixel.sand_saturation!=(wet ? 255 : 0) ||
           (pixel.has_state && pixel.temperature!=int((initial.thermal+move.thermal)/(64+storage.retained_water))))
            return false;
        seenFalling |= y>start && !landed;
        seenLanded |= landed;
    }
    return seenFalling && seenLanded;
}

bool native(const sbx_engine& engine, const int* settings, bool enabled) {
    std::array<std::uint8_t, width * height> materials{};
    materials.fill(SBX_ROCK);
    materials[width + 1] = SBX_WATER;
    materials[width * 2 + 1] = SBX_SAND;
    sbx_scene scene{width, height, materials.data(), nullptr, nullptr, 1,
                    enabled ? unsigned(SBX_SAND_ABSORPTION) : 0u};
    const auto world = std::unique_ptr<sbx_world, decltype(engine.world_destroy)>(
        engine.world_create(&scene, settings), engine.world_destroy);
    if (!world || !engine.wetting_energy) return false;
    for (int step = 0; step <= 64; ++step) {
        if (step) engine.step(world.get(), 1);
        sbx_wetting_energy e{};
        sbx_water_storage s{};
        sbx_pixel grain{};
        if (!engine.water_storage(world.get(), &s) || !engine.wetting_energy(world.get(), &e) ||
            !engine.inspect(world.get(), 1, 2, &grain)) return false;
        const int n = (grain.sand_saturation * 16 + 127) / 255;
        const int heat = 4 * n + 256 - (16 - n) * (16 - n);
        if (grain.material != SBX_SAND || s.retained_water != n || s.free_water + n != 64 ||
            !((step && enabled) == (n > 0)) || (step == 64 && enabled && n != 16) ||
            (grain.has_state && grain.temperature != heat / (64 + n)) ||
            e.potential != -4 * n || e.thermal != heat || e.kinetic != 0 ||
            e.potential + e.surface + e.thermal != 0)
            return false;
    }
    return true;
}
}

int main() {
    for (int temperature : {0, -117, 180})
        for (auto v : {std::array<int, 2>{0, 1}, {0, -1}, {1, 0}})
            for (bool wall : {false, true})
                if (!fixedFace(v[0], v[1], temperature, wall)) {
                    std::fprintf(stderr, "face (%d,%d), T=%d, wall=%d\n", v[0], v[1], temperature, wall);
                    return 1;
                }
    if (!capillaryColumn()) {
        std::fputs("capillary head or energy in the vertical sand column\n", stderr);
        return 1;
    }
    for (int column : {0, 1}) if (!partialWaterColumn(column)) {
        std::fputs("partial free water did not refill in a block without sand\n", stderr);
        return 1;
    }
    if (!imposedTransport()) { std::fputs("imposed transport or jet work\n",stderr); return 1; }
    for (int threads : {1,4}) for (bool wet : {false,true}) {
        if (!fallingGrain(*sbx_principal_engine(),nullptr,wet,threads)) {
            std::fprintf(stderr,"principal: falling grain, wet %d, threads %d\n",wet,threads); return 1;
        }
        for (int state : {0,1}) for (int tiles : {0,1}) {
            const int v[]{state,tiles,1,2};
            if (!fallingGrain(*sbx_margolus_engine(),v,wet,threads)) {
                std::fprintf(stderr,"margolus: falling grain, state %d tiles %d wet %d threads %d\n",state,tiles,wet,threads); return 1;
            }
        }
    }
    sbx_set_thread_count(1);
    for (bool enabled : {false, true}) {
        if (!native(*sbx_principal_engine(), nullptr, enabled)) return 1;
        for (int state : {0, 1}) for (int tiles : {0, 1})
            for (int surface : {0, 1}) for (int level : {0, 1, 2}) {
                const int settings[]{state, tiles, surface, level};
                if (!native(*sbx_margolus_engine(), settings, enabled)) return 1;
            }
    }
    return 0;
}
