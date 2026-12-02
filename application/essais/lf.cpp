#include "../../implementations/liquidfun/world.hpp"
#include "../../implementations/multiphase/verify.hpp"
namespace {
using multi::require;
void advance(liquid::World &world, int count) {
    for (int i = 0; i < count; ++i)
        world.step();
}
void conserved(const liquid::World &world, multi::Budget before) {
    const auto after = world.budget();
    require(after.water == before.water && after.sand == before.sand, "volume exact de chaque matériau");
    require(std::isfinite(after.energy) && std::abs(after.energy - before.energy) < 1e-8 * before.energy,
            "bilan d’énergie du mélange");
}
std::vector<int> surface(const liquid::World &world, int material) {
    const int w = world.domain.width, h = world.domain.height;
    std::vector<int> result(w, h);
    for (int x = 0; x < w; ++x)
        for (int y = 0; y < h; ++y)
            if (world.pixel(x, y).materiau == material) {
                result[x] = y;
                break;
            }
    return result;
}
void singlePixelBrush() {
    const int w = 1920, h = 1080;
    std::vector<uint8_t> air(w * h, SBX_AIR);
    SbxScene scene{w, h, air.data(), nullptr, nullptr, 1};
    liquid::World world(scene, nullptr);
    world.add(137, 93, 0, SBX_SABLE);
    int visible = 0;
    for (int y = 73; y <= 113; ++y)
        for (int x = 117; x <= 157; ++x)
            visible += world.pixel(x, y).materiau == SBX_SABLE;
    require(world.budget().sand == multi::quantum && world.grainCount() == 1 &&
                world.waterParticleCount() == 0 && world.pixel(137, 93).materiau == SBX_SABLE && visible <= 3,
            "un grain d’un pixel doit garder sa taille dans une grande scène");
}
void dryPile() {
    const int w = 360, h = 180;
    std::vector<uint8_t> grid(w * h, SBX_AIR);
    for (int x = 0; x < w; ++x)
        for (int y = 165 - (x / 5 % 3 == 0 ? 5 : 0); y < h; ++y)
            grid[y * w + x] = SBX_ROCHE;
    SbxScene scene{w, h, grid.data(), nullptr, nullptr, 1};
    liquid::World world(scene, nullptr);
    for (int drop = 0; drop < 300; ++drop) {
        world.add(177, 52, 2, SBX_SABLE);
        advance(world, 14);
    }
    const auto poured = world.budget();
    require(world.waterParticleCount() == 0 && world.grainCount() > 200 &&
                poured.sand > 1500 * multi::quantum,
            "le pinceau de sable crée des grains solides");
    advance(world, 1800);
    conserved(world, poured);
    const auto profile = surface(world, SBX_SABLE);
    // Compare the heights of two bands on each flank, away from tip and toe.
    double rise = 0;
    for (int d = 12; d < 23; ++d)
        rise += profile[w / 2 + d + 20] + profile[w / 2 - 1 - d - 20] - profile[w / 2 + d] -
                profile[w / 2 - 1 - d];
    const double slope = rise / (2 * 11 * 20);
    require(slope > .36 && slope < 1.6, "le sable versé doit former un talus, puis le tenir au repos");
}

double singleGrainAfterDamBreak(bool withWater) {
    const int w = 288, h = 160;
    std::vector<uint8_t> grid(w * h, SBX_AIR);
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x) {
            if (withWater && x < 96 && y >= 32)
                grid[y * w + x] = SBX_EAU;
            if (x >= 120 && x < 124 && y >= 156)
                grid[y * w + x] = SBX_SABLE;
        }
    SbxScene scene{w, h, grid.data(), nullptr, nullptr, 1};
    liquid::World world(scene, nullptr);
    require(world.grainCount() == 1, "un grain avant la rupture");
    const auto initial = world.budget();
    advance(world, 200);
    conserved(world, initial);
    std::vector<uint8_t> image(w * h);
    world.draw(image.data());
    int count = 0, xsum = 0;
    for (int i = 0; i < w * h; ++i)
        if (image[i] == SBX_SABLE) {
            ++count;
            xsum += i % w;
        }
    require(count > 0, "grain visible après la rupture");
    return double(xsum) / count;
}
int settledBath(bool withSand) {
    const int w = 288, h = 160;
    std::vector<uint8_t> grid(w * h, SBX_AIR);
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x) {
            if (y >= 84)
                grid[y * w + x] = SBX_EAU;
            if (withSand && x >= 112 && x < 176 && y >= 8 && y < 56)
                grid[y * w + x] = SBX_SABLE;
        }
    SbxScene scene{w, h, grid.data(), nullptr, nullptr, 1};
    liquid::World world(scene, nullptr);
    const auto initial = world.budget();
    require(initial.water == 21888 * multi::quantum && initial.sand == (withSand ? 3072 : 0) * multi::quantum,
            "volumes initiaux du bain");
    advance(world, 1200);
    conserved(world, initial);
    if (withSand) {
        const auto top = surface(world, SBX_SABLE);
        const int highestGrain = *std::min_element(top.begin(), top.end());
        require(highestGrain > 84 && highestGrain < h,
                "les grains doivent traverser la surface et se déposer sous l’eau");
    }
    auto top = surface(world, SBX_EAU);
    auto middle = top.begin() + w / 2;
    std::nth_element(top.begin(), middle, top.end());
    return *middle;
}

// A partially filled water parcel hits a free, off-centre grain in zero gravity.
// Compare reported contact work to measured kinetic energy, including spin.
void weightedImpact() {
    struct Ledger {
        double water = 0, grain = 0;
    } ledger;
    constexpr float mass = .08f;
    b2World sim({0, 0});
    b2ParticleSystemDef def;
    def.radius = .22f;
    def.parcelInvMass = [](void *, int32) { return 1.f / mass; };
    def.pairContext = &ledger;
    def.bodyContactWork = [](void *data, int32, b2Body *, float fluid, float solid, bool) {
        auto &l = *static_cast<Ledger *>(data);
        l.water += fluid;
        l.grain += solid;
    };
    auto *water = sim.CreateParticleSystem(&def);
    b2BodyDef bd;
    bd.type = b2_dynamicBody;
    bd.allowSleep = false;
    auto *body = sim.CreateBody(&bd);
    b2PolygonShape shape;
    shape.SetAsBox(.45f, .45f);
    body->CreateFixture(&shape, 2.65f);
    b2ParticleDef parcel;
    parcel.position.Set(-1.6f, .28f);
    parcel.velocity.Set(2.f, 0);
    water->CreateParticle(parcel);
    for (int i = 0; i < 180; ++i)
        sim.Step(1.f / 120, 6, 3, 2);
    const auto u = water->GetVelocityBuffer()[0], v = body->GetLinearVelocity();
    const float spin = body->GetAngularVelocity();
    require(v.x > .01f && std::abs(spin) > .01f, "translation et rotation du grain frappé par l’eau");
    const b2Vec2 momentum = mass * u + body->GetMass() * v;
    require((momentum - mass * parcel.velocity).Length() < 1e-5, "impulsions eau-grain opposées");
    require(
        std::abs(ledger.water - .5 * mass * (u.LengthSquared() - parcel.velocity.LengthSquared())) < 1e-5 &&
            std::abs(ledger.grain -
                     .5 * (body->GetMass() * v.LengthSquared() + body->GetInertia() * spin * spin)) < 1e-5,
        "travail des contacts égal aux variations d’énergie cinétique");
}
} // namespace

int main() {
    multi::verify<liquid::World>();
    weightedImpact();
    singlePixelBrush();
    dryPile();
    require(singleGrainAfterDamBreak(true) > singleGrainAfterDamBreak(false) + 40,
            "le courant doit entraîner le grain");
    const int waterLevel = settledBath(false), withSand = settledBath(true);
    require(withSand + 4 < waterLevel && withSand + 24 > waterLevel, "le sable immergé doit déplacer l’eau");
    constexpr int w = 32, h = 32;
    std::vector<uint8_t> grid(w * h, SBX_AIR);
    for (int y = 16; y < h; ++y)
        for (int x = 0; x < w; ++x)
            grid[y * w + x] = SBX_EAU;
    for (int y = 2; y < 6; ++y)
        for (int x = 12; x < 16; ++x)
            grid[y * w + x] = SBX_SABLE;
    SbxScene scene{w, h, grid.data(), nullptr, nullptr, 1};
    liquid::World world(scene, nullptr);
    const double energy = world.budget().energy;
    for (int i = 0; i < 300; ++i)
        world.step();
    multi::require(world.dampingHeat() > 0 && std::isfinite(world.dampingHeat()),
                   "dissipation des contacts natifs");
    multi::require(std::abs(world.budget().energy - energy) < 1e-8 * energy, "travail local des contacts");
}
