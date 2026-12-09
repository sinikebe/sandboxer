#include "../../engines/liquidfun/world.hpp"
#include "../../engines/multiphase/verify.hpp"
#include "../../engines/multiphase/bridge.hpp"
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
void thinLayers() {
    // At this non-integer display scale both orientations cross coarse and fine cell boundaries.
    constexpr int w = 287, h = 159;
    std::vector<uint8_t> source(w * h, SBX_AIR), image(w * h);
    std::vector<int16_t> temperature(w * h, 200);
    for (int y = 10; y < 130; ++y)
        for (int x = 71; x < 82; ++x) source[y * w + x] = SBX_SABLE;
    for (int y = 60; y < 69; ++y)
        for (int x = 121; x < 240; ++x) source[y * w + x] = SBX_SABLE;
    SbxScene scene{w, h, source.data(), temperature.data(), nullptr, 1};
    liquid::World world(scene, nullptr);
    const auto initial = world.budget();
    require(initial.sand == (120 * 11 + 9 * 119) * multi::quantum, "masse initiale des deux couches fines");
    world.draw(image.data());
    require(image == source, "les couches fines horizontales et verticales gardent leur silhouette initiale");
    advance(world, 300);
    conserved(world, initial);
}

void absorbedParticlesAndBrush() {
    constexpr int w = 96, h = 64;
    std::vector<uint8_t> grid(w * h, SBX_AIR);
    for (int y = 0; y < h; ++y) {
        grid[y * w + 62] = SBX_ROCHE;
        if (y >= 42)
            std::fill_n(grid.begin() + y * w, 62, SBX_SABLE);
    }
    SbxScene scene{w, h, grid.data(), nullptr, nullptr, 1, nullptr, 0, SBX_ABSORPTION};
    liquid::World world(scene, nullptr);
    // The first native particle disappears into the bed while the rest stay
    // behind the wall. Their payloads must follow LiquidFun's new indices.
    world.add(43, 41, 0, SBX_EAU);
    world.add(76, 20, 1, SBX_EAU);
    const int isolatedParticles = world.waterParticleCount() - 1;
    require(isolatedParticles > 0 && world.budget().water == 6 * multi::quantum, "gouttes initiales");
    for (int drops = 1; drops <= 2; ++drops) {
        if (drops == 2)
            world.add(36, 34, 0, SBX_EAU);
        const auto initial = world.budget();
        for (int i = 0; i < 160; ++i) {
            world.step();
            conserved(world, initial);
        }
        const auto inventory = world.waterStorage();
        require(inventory.libre == 5 * multi::quantum && inventory.retenue == drops * multi::quantum &&
                    world.waterParticleCount() == isolatedParticles,
                "chaque goutte versée dans le sable disparaît du solveur liquide après absorption");
        double isolatedVolume = 0;
        world.visitWater([&](int, multi::Vec p, double pixels) {
            require(p.x * world.domain.dx > 62 && pixels > 0, "chaque paquet survivant garde son volume et son côté");
            isolatedVolume += pixels;
        });
        require(isolatedVolume == 5, "volume libre derrière la cloison après chaque redépôt");
    }
}

// Exercise the uptake used by all three rigid-grain solvers without stepping
// gravity, drag or conductive contacts. Compare the public changes against the
// native positions, masses, velocities, spin and sensible temperatures.
void energyOfWetting() {
    constexpr int w = 32, h = 32;
    constexpr double gravity = 2., dose = .125, waterTemperature = 70.;
    std::vector<uint8_t> grid(w * h, SBX_AIR);
    SbxScene scene{w, h, grid.data(), nullptr, nullptr, 1};
    multi::Domain domain(scene, w, h);
    b2World simulation({0, 0});
    multi::Grains grains(domain, simulation, 1, 0, true);
    grains.add(multi::point(domain, {10., 10.}, 16, multi::Grains::density, 25., gravity));
    auto kinetic = [](const b2Body &body) {
        const double inertia = body.GetInertia() - body.GetMass() * body.GetLocalCenter().LengthSquared();
        return .5 * (body.GetMass() * double(body.GetLinearVelocity().LengthSquared()) +
                     inertia * body.GetAngularVelocity() * body.GetAngularVelocity());
    };
    auto close = [](double a, double b) { return std::abs(a - b) < 3e-5; };
    grains.beginWetting(gravity, [](multi::Vec, multi::Vec) { return true; });
    grains.forEach([&](multi::Grain &grain) {
        auto &body = *grain.body;
        body.SetLinearVelocity({-1.f, .2f});
        body.SetAngularVelocity(.8f);
        grain.energy += kinetic(body);
        const multi::Vec v{3., -.5};
        const double y = body.GetWorldCenter().y;
        auto parcel = [&](double sourceY) {
            return liquid::Parcel{dose, dose, dose * (waterTemperature + gravity * (h - sourceY) +
                                                       .5 * multi::dot(v, v))};
        };
        auto highLift = parcel(y + 2.);
        require(!grains.absorbParcel(grain, highLift, v, {10., y + 2.}, gravity) &&
                    highLift.mass == dose && grain.retained == 0,
                "la chaleur et la vitesse de la goutte ne paient pas une remontée hors portée");
        const double sourceY = y + .6;
        auto water = parcel(sourceY);
        const double beforeK = kinetic(body) + .5 * dose * multi::dot(v, v);
        const double beforeMass = body.GetMass();
        const double beforeU = dose * gravity * (y - sourceY); // zero potential at the initial grain centre
        const double beforeHeat = grain.mass * grain.temperature(gravity, h) + dose * waterTemperature;
        require(grains.absorbParcel(grain, water, v, {10., sourceY}, gravity) && water.mass == 0,
                "la réserve interfaciale paie la remontée accessible");
        const double dK = kinetic(body) - beforeK;
        const double dU = body.GetMass() * gravity * (y - body.GetWorldCenter().y) - beforeU;
        const double dHeat = grain.mass * grain.temperature(gravity, h) - beforeHeat;
        const double dSurface = -1.5 * gravity * dose * (1. - .5 * dose / 4.);
        const auto e = grains.wettingEnergy();
        require(close(body.GetMass() - beforeMass, dose) && dU > 0 && dK < 0 && dHeat > 0 &&
                    close(dSurface, grain.surfaceEnergy) &&
                    close(e.kinetic, dK) && close(e.potential, dU) && close(e.thermal, dHeat) &&
                    close(e.surface, dSurface) && close(dK + dU + dHeat + dSurface, 0),
                "remontée, mélange en translation et rotation, énergie de surface et chaleur du sable");
    });
}

// Isolate a loaded clod from gravity and neighbours. Measure its real fixture
// area, kinetic energy and sensible heat. A second clod sees twice the width.
void energyOfFootload() {
    constexpr int w = 32, h = 32;
    constexpr double dt = .1;
    std::vector<uint8_t> grid(w * h, SBX_AIR);
    SbxScene scene{w, h, grid.data(), nullptr, nullptr, 1};
    multi::Domain domain(scene, w, h);
    auto measure = [&](int halfWidth) {
        b2World simulation({0, 0});
        multi::Grains grains(domain, simulation, 1, 0, true, true);
        const auto *g = grains.paint({{8, 12, 16, 16}}, 0, 30.);
        const auto area = [&] {
            double result = 0;
            for (auto *f = g->body->GetFixtureList(); f; f = f->GetNext()) {
                b2MassData data;
                f->GetShape()->ComputeMass(&data, 1);
                result += data.mass;
            }
            return result;
        };
        const double startArea = area(), startMass = g->body->GetMass();
        const auto startHeat = g->mass * g->temperature(0, h);
        const SbxAppuiSable contact{12 - halfWidth, 12 + halfWidth, 12, .15f, 0};
        const SbxAppuiSable air{contact.x0, contact.x1, 10, contact.pression, 0};
        require(grains.loadSand(&air, 1, 1, dt) == 0 && grains.loadSand(&contact, 1, 1, dt) == 1,
                "seule la charge au contact de l'agrégat agit");
        require(grains.prepareLoads(1, dt), "la pression ferme des vides dans la géométrie native");
        simulation.Step(float(dt), 8, 3);
        grains.finishLoads(dt);
        const auto u = g->body->GetLinearVelocity();
        const double kinetic = .5 * g->body->GetMass() * b2Dot(u, u);
        const double heat = g->mass * g->temperature(0, h) - startHeat;
        const auto e = grains.sandLoadEnergy();
        require(area() < startArea && g->body->GetMass() == startMass && u.y > 0 && heat > 0 &&
                    std::abs(e.kinetic - kinetic) < 1e-5 && std::abs(e.thermal - heat) < 1e-5 &&
                    std::abs(e.external_work - kinetic - heat) < 1e-5,
                "le travail paie le mouvement et le tassement irréversible à masse constante");
        const double compactArea = area();
        grains.prepareLoads(1, dt);
        simulation.Step(float(dt), 8, 3);
        grains.finishLoads(dt);
        require(area() == compactArea && grains.sandLoadEnergy().external_work == e.external_work,
                "l'empreinte reste après retrait et la charge cesse de fournir du travail");
        return double(u.y);
    };
    const double narrow = measure(2), wide = measure(4);
    require(std::abs(wide - 2 * narrow) < 1e-6,
            "doubler la largeur portante à pression égale double l'impulsion reçue");
}

void exposedFootload() {
    constexpr int w = 96, h = 64, surface = 34, left = 43, end = 51, middle = (left + end) / 2;
    enum Cover { rock, buried, halfRock, water, foot };
    for (Cover cover : {rock, buried, halfRock, water, foot}) {
        std::vector<uint8_t> grid(w * h, SBX_AIR);
        std::fill(grid.begin() + surface * w, grid.end(), SBX_SABLE);
        if (cover == rock || cover == halfRock || cover == water)
            std::fill(grid.begin() + (surface - 1) * w + left,
                      grid.begin() + (surface - 1) * w + (cover == halfRock ? middle : end),
                      cover == water ? SBX_EAU : SBX_ROCHE);
        SbxScene scene{w, h, grid.data(), nullptr, nullptr, 1, nullptr, 0, SBX_EMPREINTES};
        liquid::World loaded(scene, nullptr), control(scene, nullptr);
        if (cover == foot) {
            const SbxBande sole{surface - 1, left, end, SBX_BANDE_MOBILE};
            for (auto *world : {&loaded, &control})
                require(multi::Bridge<liquid::World>::occupy(world, &sole, 1) &&
                            world->domain.body((surface - 1) * w + middle),
                        "le pied hôte occupe le pixel juste au-dessus du lit");
        }
        const SbxAppuiSable load{left, end, surface + (cover == buried ? 8 : 0), .18f, 0};
        const bool accessible = cover != rock && cover != buried;
        require(loaded.loadSand(&load, 1) == int(accessible),
                "la roche et le lit enfoui interceptent l'appui, l'eau et le pied laissent le sable accessible");
        if (cover == halfRock) {
            const SbxAppuiSable exposed{middle, end, surface, load.pression, 0};
            require(control.loadSand(&exposed, 1) == 1, "la moitié découverte reçoit l'appui");
        }
        advance(loaded, 8);
        advance(control, 8);
        const double work = loaded.sandLoadEnergy().external_work;
        if (!accessible || cover == halfRock) {
            std::vector<uint8_t> image(grid.size()), reference(grid.size());
            loaded.draw(image.data());
            control.draw(reference.data());
            require(work == control.sandLoadEnergy().external_work && loaded.budget().energy == control.budget().energy &&
                        image == reference, "une portion masquée ne produit ni travail ni variation du substrat");
        }
        if (accessible) require(work > 0, "une surface accessible reçoit du travail");
    }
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

void flatBed(int w, int h, int top, int bed) {
    std::vector<uint8_t> grid(size_t(w) * h);
    for (int y = top; y < h; ++y)
        std::fill_n(grid.begin() + size_t(y) * w, w, y < bed ? SBX_EAU : SBX_SABLE);
    SbxScene scene{w, h, grid.data(), nullptr, nullptr, 1};
    liquid::World world(scene, nullptr);
    const auto initial = world.budget();
    int previous = 0;
    for (int step : {0, 500, 2000, 6000}) {
        advance(world, step - previous);
        previous = step;
        conserved(world, initial);
        world.temperatures([&](double t) {
            require(std::isfinite(t) && std::abs(t - 200.) <= 6.,
                    "température de chaque paquet et grain dans le bassin au repos");
        });
        world.draw(grid.data());
        for (int m : {SBX_SABLE, SBX_EAU}) {
            const auto first = std::find(grid.begin(), grid.end(), m);
            const int y = int((first - grid.begin()) / w);
            const int expected = m == SBX_SABLE ? bed : top;
            require(std::abs(y - expected) <= std::ceil(.5 * world.domain.dy),
                    "la surface au repos doit rester à moins d’une demi-maille de son niveau initial");
            const auto visible = std::count(grid.begin(), grid.end(), m);
            const auto volume = (m == SBX_SABLE ? initial.sand : initial.water) / multi::quantum;
            require(std::abs(double(visible) / volume - 1.) <= (m == SBX_SABLE ? .015 : .08),
                    "l’eau et le sable au repos doivent rester visibles à leur volume");
        }
    }
}

void allocationFailure() {
    struct FailingWorld {
        FailingWorld(const SbxScene &, const int *) { throw std::bad_alloc(); }
        FailingWorld() = default;
        void add(int, int, int, int) { throw std::bad_alloc(); }
    } failed;
    uint8_t air = SBX_AIR;
    SbxScene scene{1, 1, &air, nullptr, nullptr, 1};
    using Api = multi::Bridge<FailingWorld>;
    require(!Api::create(&scene, nullptr), "la création doit signaler une allocation impossible");
    Api::add(&failed, 0, 0, 0, SBX_SABLE);
}

void brushCapacity() {
    // At this aspect ratio the physical grid is 72 by 1. Single-pixel deposits
    // can reach the limit while there is still empty space in the scene.
    const int w = 1152, h = 8;
    std::vector<uint8_t> grid(w * h, SBX_AIR);
    SbxScene scene{w, h, grid.data(), nullptr, nullptr, 1};
    liquid::World world(scene, nullptr);
    for (int x = 1; x < w - 80; x += 3)
        world.add(x, 3, 0, SBX_SABLE);
    require(world.refusedBrushes() > 0 && world.grainCount() == 4 * world.domain.initial.size(),
            "les dépôts de sable sont bornés et le refus est signalé");
    const auto before = world.budget();
    world.add(w - 40, 4, 3, SBX_SABLE);
    conserved(world, before);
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
    absorbedParticlesAndBrush();
    energyOfWetting();
    energyOfFootload();
    exposedFootload();
    flatBed(96, 64, 32, 42);
    flatBed(1920, 1080, 540, 720);
    flatBed(144, 80, 60, 74); // Only three physical cells of sand, resting on the floor.
    brushCapacity();
    allocationFailure();
    thinLayers();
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
