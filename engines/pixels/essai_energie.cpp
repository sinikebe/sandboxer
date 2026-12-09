#include "cpp-sdl2/world.hpp"
#include <algorithm>
#include <cmath>
#include <cstdio>

namespace {
using namespace sandboxer;
struct Stocks { double mass{}, potential{}, kinetic{}, surface{}, thermal{}, px{}, py{}; };

// Read independent stocks from the actual parcels and solid matrices.
Stocks stocks(const World& world) {
    Stocks s;
    for (int y = 0; y < world.height(); ++y) for (int x = 0; x < world.width(); ++x) {
        const auto m = world.at(x, y);
        if (m != Material::Sand && m != Material::Water) continue;
        const auto st = world.state(x, y);
        const auto& w = st.water;
        const double dry = m == Material::Sand ? 2 * World::waterUnit : 0;
        const double mass = dry + w.amount;
        s.mass += w.amount;
        s.potential -= y * mass;  // unit gravity, origin at the ceiling
        s.kinetic += .5 * mass * (w.velocity.x * w.velocity.x + w.velocity.y * w.velocity.y);
        s.px += mass * w.velocity.x; s.py += mass * w.velocity.y;
        if (dry) {
            double fractionEmpty = 1. - double(w.amount) / World::poreCapacity;
            s.surface += .5 * 64. * World::poreCapacity * fractionEmpty * fractionEmpty;
        }
        s.thermal += dry * st.temperature + w.heat + w.grainHeat;
    }
    return s;
}
bool equal(double a, double b) { return std::abs(a-b) <= 1e-9 * std::max({1., std::abs(a), std::abs(b)}); }

bool chamber(int dy, bool moving, double& firstHeat) {
    World world(5, 6, true);
    for (int y = 0; y < world.height(); ++y) for (int x = 0; x < world.width(); ++x) world.set(x,y,Material::Rock);
    const int x = 2, y = 2, destX = x + (dy == 0), destY = y + dy;
    // For the climbing case both grains are rock-supported, so gravity cannot
    // interchange sand and water independently of the interaction under test.
    State donor{}, receiver{};
    donor.water.amount = dy < 0 ? World::poreCapacity : World::waterUnit;
    if (moving) {
        donor.water.velocity = {.4, -.16, 0, 1};
        receiver.water.velocity = {-.12, .07, 0, 1};
    }
    world.set(x, y, dy < 0 ? Material::Sand : Material::Water, donor);
    world.set(destX, destY, Material::Sand, receiver);
    const auto start = stocks(world);
    for (int t = 0; t < 140; ++t) {
        world.step();
        const auto v = stocks(world);
        const auto& e = world.wettingEnergy();
        if (!equal(v.mass,start.mass) || !equal(v.px,start.px) || !equal(v.py,start.py) ||
            !equal(v.kinetic - start.kinetic, e.kinetic) || !equal(v.surface-start.surface,e.surface) ||
            !equal(v.potential-start.potential,e.potential) || !equal(v.thermal-start.thermal,e.thermal) ||
            !equal(start.potential+start.surface+start.thermal+start.kinetic, v.potential+v.surface+v.thermal+v.kinetic) ||
            !(v.thermal > 0) || !(v.surface < start.surface) || (moving && !(e.kinetic < 0))) return false;
        if (dy && !(dy * (v.potential - start.potential) < 0)) return false;
        if (t == 0) firstHeat = v.thermal;
    }
    const auto finalAmount = world.state(destX,destY).water.amount;
    return dy < 0 ? finalAmount > 0 && finalAmount < World::poreCapacity / 2 : finalAmount == World::poreCapacity;
}
}
int main() {
    double down = 0, across = 0, moving = 0, uphill = 0;
    if (!chamber(1,false,down) || !chamber(0,false,across) || !chamber(1,true,moving) ||
        !chamber(-1,true,uphill) || !equal(down - across, World::waterUnit / 32.) || !(moving > down)) {
        std::fputs("Pixels: divergence du bilan local de mouillage en enceinte fermee\n", stderr);
        return 1;
    }
    return 0;
}
