#pragma once
#include "../multiphase/wake.hpp"
#include "../multiphase/fluid_grid.hpp"
#include "../multiphase/rigid_grains.hpp"
#include "water_field.hpp"
#include <map>
#include <new>

namespace liquid {
using multi::Grain;
using multi::Grains;
using multi::Vec;
inline Vec vec(b2Vec2 v) { return {v.x, v.y}; }
struct Parcel {
    double pixels; // source pixels, including 1/quantum pieces transferred into pores
    double mass, energy;
};
class World {
    static constexpr double gravity = .55, dt = .085;

  public:
    multi::Domain domain;

  private:
    RockLayout rock;
    b2World simulation;
    Grains sand;
    b2ParticleSystem *system;
    std::vector<Parcel> parcels;
    double dissipated = 0;
    size_t refused = 0;
    mutable WaterField field;
    mutable std::vector<std::vector<int>> dilute;
    mutable bool dirty = true;

    // The water pressure and damping routines request an equal-mass
    // velocity change. Use its relative velocity change with the reduced mass
    // of this pair. The contact work is shared at the centre-of-mass velocity.
    static void contact(void *context, int32 a, int32 b, const b2Vec2 &delta, b2Vec2 &va, b2Vec2 &vb,
                        bool damping) {
        auto &w = *static_cast<World *>(context);
        auto &left = w.parcels[a];
        auto &right = w.parcels[b];
        const double ma = left.mass, mb = right.mass;
        const Vec impulse = vec(delta) * (2 * ma * mb / (ma + mb));
        const Vec u = vec(va), v = vec(vb);
        const double transferred = multi::dot(impulse, (u * ma + v * mb) / (ma + mb));
        left.energy += transferred;
        right.energy -= transferred;
        if (damping) {
            const double dk =
                multi::dot(impulse, u - v) + .5 * multi::dot(impulse, impulse) * (1 / ma + 1 / mb);
            w.dissipated += std::max(0., -dk);
        }
        va.Set(float(u.x + impulse.x / ma), float(u.y + impulse.y / ma));
        vb.Set(float(v.x - impulse.x / mb), float(v.y - impulse.y / mb));
    }
    static float32 invWaterMass(void *context, int32 index) {
        return float(1. / static_cast<World *>(context)->parcels[index].mass);
    }
    static void waterGrainWork(void *context, int32 i, b2Body *body, float32 waterWork, float32 grainWork,
                               bool damping) {
        auto &w = *static_cast<World *>(context);
        auto &grain = *static_cast<Grain *>(body->GetUserData());
        auto &water = w.parcels[i];
        // Add the measured kinetic work to each partner and share the residual
        // mechanical loss by heat capacity (specific heat = 1 for both materials).
        const double pairWork = double(waterWork) + grainWork;
        const double change = waterWork - pairWork * water.mass / (water.mass + grain.mass);
        water.energy += change;
        grain.energy -= change;
        if (damping)
            w.dissipated += std::max(0., -double(grainWork) - waterWork);
    }
    static double particleDiameter(const multi::Domain &d) {
        const double samples = std::min(2., d.dx) * std::min(2., d.dy);
        return 4. / (3. * std::sqrt(samples));
    }
    void addWater(const multi::Point &p) {
        b2ParticleDef def;
        def.position.Set(float(p.pos.x), float(p.pos.y));
        def.flags = b2_waterParticle;
        if (system->CreateParticle(def) == b2_invalidParticleIndex)
            throw std::bad_alloc();
        parcels.push_back({double(p.pixels), p.mass, p.energy});
    }
    void absorb() {
        auto visible = [&](Vec a, Vec b) { return multi::visibleSegment(domain, a, b); };
        sand.beginWetting(gravity, visible);
        const auto *positions = system->GetPositionBuffer();
        const auto *velocities = system->GetVelocityBuffer();
        bool empty = false;
        // LiquidFun uses its particle diameter as the pressure contact radius.
        const double reach = 2. * system->GetRadius();
        for (int i = 0; i < system->GetParticleCount(); ++i) {
            const auto p = vec(positions[i]);
            auto *grain = sand.touching(p, reach, visible);
            if (grain && sand.absorbParcel(*grain, parcels[i], vec(velocities[i]), p, gravity)) {
                system->DestroyParticle(i);
                empty = true;
            }
        }
        // LiquidFun stably compacts the marked particles at the start of the
        // immediately following Step, before invoking our mass/work callbacks.
        if (empty)
            parcels.erase(std::remove_if(parcels.begin(), parcels.end(),
                                         [](const Parcel &p) { return !p.pixels; }), parcels.end());
    }
    double sensible(int i) const {
        const auto &parcel = parcels[i];
        const auto p = system->GetPositionBuffer()[i], u = system->GetVelocityBuffer()[i];
        return parcel.energy / parcel.mass - gravity * (domain.ny - p.y) - .5 * b2Dot(u, u);
    }
    void conductHeat() {
        // Contact conductance transfers sensible heat down its local gradient.
        // An exchange cannot reverse a pair's temperature difference.
        auto exchange = [](auto &a, auto &b, double ta, double tb, double weight) {
            const double heat = .35 * weight * (tb - ta) * a.mass * b.mass / (a.mass + b.mass);
            a.energy += heat;
            b.energy -= heat;
        };
        for (int i = 0; i < system->GetContactCount(); ++i) {
            const auto &c = system->GetContacts()[i];
            const int a = c.GetIndexA(), b = c.GetIndexB();
            exchange(parcels[a], parcels[b], sensible(a), sensible(b), c.GetWeight());
        }
        for (int i = 0; i < system->GetBodyContactCount(); ++i) {
            const auto &c = system->GetBodyContacts()[i];
            auto *grain = static_cast<Grain *>(c.body->GetUserData());
            if (grain)
                exchange(parcels[c.index], *grain, sensible(c.index), grain->temperature(gravity, domain.ny),
                         c.weight);
        }
        for (auto *c = simulation.GetContactList(); c; c = c->GetNext()) {
            if (!c->IsTouching())
                continue;
            auto *a = static_cast<Grain *>(c->GetFixtureA()->GetBody()->GetUserData());
            auto *b = static_cast<Grain *>(c->GetFixtureB()->GetBody()->GetUserData());
            if (a && b)
                exchange(*a, *b, a->temperature(gravity, domain.ny), b->temperature(gravity, domain.ny), 1.);
        }
    }
    void refresh() const {
        if (!dirty)
            return;
        sand.reindex();
        field.clear();
        for (auto &b : dilute)
            b.clear();
        const b2Vec2 *positions = system->GetPositionBuffer();
        for (int i = 0; i < system->GetParticleCount(); ++i) {
            const auto &parcel = parcels[i];
            const double volume = parcel.pixels / domain.area, temperature = sensible(i);
            const auto p = vec(positions[i]);
            multi::cic(domain, p, [&](int k, double w, Vec) {
                field.deposit(k, int(p.x * domain.dx), int(p.y * domain.dy), w * volume, temperature);
            });
        }
        for (int i = 0; i < system->GetParticleCount(); ++i) {
            const auto &parcel = parcels[i];
            const auto pos = vec(positions[i]);
            if (sparse(pos)) {
                const double r = std::sqrt(parcel.pixels / (domain.area * multi::pi));
                domain.cellsNear(pos, r, [&](int k) { dilute[k].push_back(i); });
            }
        }
        dirty = false;
    }

    static constexpr double waterSurface = .43;
    bool sparse(Vec pos) const {
        return field.at(domain.index(pos), int(pos.x * domain.dx), int(pos.y * domain.dy)).volume < .65;
    }
    multi::Sample density(int x, int y) const {
        multi::Sample result{};
        multi::cic(domain, domain.position(x, y), [&](int k, double w, Vec) {
            if (!w)
                return;
            const auto s = field.at(k, x, y);
            result.volume += w * s.volume;
            result.thermal += w * s.thermal;
        });
        return result;
    }
    void drawWater(uint8_t *out) const {
        // The CIC field is linear between adjacent grid centres on a scanline.
        // Solve its threshold once per interval and fill whole spans of water.
        for (int y = 0; y < domain.height; ++y) {
            auto *row = out + size_t(y) * domain.width;
            const double gy = (y + .5) / domain.dy - .5;
            const int j = int(std::floor(gy));
            const double fy = gy - j;
            const int top = std::clamp(j, 0, domain.ny - 1) * domain.nx;
            const int bottom = std::clamp(j + 1, 0, domain.ny - 1) * domain.nx;
            auto at = [&](int x) {
                return (1 - fy) * field.total[top + x].volume + fy * field.total[bottom + x].volume;
            };
            auto column = [&](double gridX) {
                return std::clamp(int(std::ceil(gridX * domain.dx - .5)), 0, domain.width);
            };
            double a = at(0);
            for (int i = -1; i < domain.nx; ++i) {
                const double b = at(std::min(i + 1, domain.nx - 1));
                if (a >= waterSurface || b >= waterSurface) {
                    int begin = column(i + .5), end = column(i + 1.5);
                    if (a < waterSurface)
                        begin = column(i + .5 + (waterSurface - a) / (b - a));
                    if (b < waterSurface)
                        end = std::clamp(
                            int(std::floor((i + .5 + (waterSurface - a) / (b - a)) * domain.dx - .5)) + 1,
                            begin, domain.width);
                    const int left = std::max(0, i), right = std::min(domain.nx - 1, i + 1);
                    if (field.separated(top + left) || field.separated(top + right) ||
                        field.separated(bottom + left) || field.separated(bottom + right)) {
                        for (int x = begin; x < end; ++x)
                            if (density(x, y).volume >= waterSurface)
                                row[x] = SBX_EAU;
                    } else {
                        std::fill(row + begin, row + end, SBX_EAU);
                    }
                }
                a = b;
            }
        }
        // Sparse parcels use the same physical disc as the inspector.
        const b2Vec2 *positions = system->GetPositionBuffer();
        for (int i = 0; i < system->GetParticleCount(); ++i) {
            const auto p = vec(positions[i]);
            if (!sparse(p))
                continue;
            const double r2 = parcels[i].pixels / (domain.area * multi::pi), r = std::sqrt(r2);
            const int y0 = std::max(0, int(std::ceil((p.y - r) * domain.dy - .5)));
            const int y1 = std::min(domain.height - 1, int(std::floor((p.y + r) * domain.dy - .5)));
            for (int y = y0; y <= y1; ++y) {
                const double dy = (y + .5) / domain.dy - p.y;
                const double span = std::sqrt(std::max(0., r2 - dy * dy));
                const int x0 = std::max(0, int(std::ceil((p.x - span) * domain.dx - .5)));
                const int x1 = std::min(domain.width - 1, int(std::floor((p.x + span) * domain.dx - .5)));
                if (field.near(p)) {
                    auto *row = out + size_t(y) * domain.width;
                    for (int x = x0; x <= x1; ++x)
                        if (field.clearTo(p, x, y))
                            row[x] = SBX_EAU;
                } else if (x0 <= x1)
                    std::fill_n(out + size_t(y) * domain.width + x0, x1 - x0 + 1, SBX_EAU);
            }
        }
    }

  public:
    World(const SbxScene &s, const int *)
        : domain(s, 72, 42), rock(domain), simulation({0, float(gravity)}),
          sand(domain, simulation, s.graine, particleDiameter(domain), (s.interactions & SBX_ABSORPTION) != 0,
                (s.interactions & SBX_EMPREINTES) != 0), field(domain),
          dilute(domain.initial.size()) {
        sand.addWalls(rock);
        std::vector<multi::Point> water;
        if (rock.solid.empty()) {
            water = multi::stratified(domain, s, SBX_EAU, 1., gravity);
        } else {
            for (auto r : rock.open)
                sampleWater(domain, s, r, [&](Vec pos, int count, double temperature) {
                    water.push_back(multi::point(domain, pos, count, 1., temperature, gravity));
                });
        }
        b2ParticleSystemDef def;
        // At small canvas sizes each stratum can contain less than one source
        // pixel. Match the interaction radius to the actual sampling density.
        def.radius = float(.5 * particleDiameter(domain));
        def.destroyByAge = false;
        def.maxCount = int(std::max(8 * domain.initial.size(), water.size()));
        parcels.reserve(def.maxCount);
        def.dampingStrength = .8f;
        def.parcelInvMass = invWaterMass;
        def.bodyContactWork = waterGrainWork;
        def.bodyContactWeight = [](b2Body *body) {
            return static_cast<const Grain *>(body->GetUserData())->fluidContactWeight;
        };
        def.pairContext = this;
        def.pairImpulse = contact;
        system = simulation.CreateParticleSystem(&def);
        for (const auto &p : water)
            addWater(p);
        sand.load(s, rock, gravity);
    }
    void updateBodies() {
        sand.updateBodies(domain, gravity);
        field.updateGeometry();
        auto *positions = system->GetPositionBuffer();
        for (int i = 0; i < system->GetParticleCount(); ++i) {
            const Vec old = vec(positions[i]);
            Vec pos = old;
            domain.projectOutside(pos);
            positions[i].Set(float(pos.x), float(pos.y));
            parcels[i].energy += parcels[i].mass * gravity * (old.y - pos.y);
        }
        dirty = true;
    }
    void wake(SbxContactEau c) {
        const multi::Wake wake(domain, c);
        const auto *positions = system->GetPositionBuffer();
        auto *velocities = system->GetVelocityBuffer();
        for (int i = 0; i < system->GetParticleCount(); ++i) {
            const Vec u = vec(velocities[i]), du = wake.delta(vec(positions[i]), u);
            velocities[i] += b2Vec2(float(du.x), float(du.y));
            parcels[i].energy += wake.work(u, vec(velocities[i]) - u, parcels[i].mass);
        }
    }
    void step() {
        sand.prepareLoads(gravity, dt);
        if (sand.absorbs()) absorb();
        // Three fluid iterations keep hydrostatic compression bounded in a deep bed.
        simulation.Step(float(dt), 6, 3, 3);
        sand.finishLoads(dt);
        conductHeat();
        dirty = true;
    }
    SbxPixel pixel(int x, int y) const {
        if (domain.rock[size_t(y) * domain.width + x])
            return {SBX_ROCHE, 0, 0, 0};
        refresh();
        const Vec p = domain.position(x, y);
        if (const auto *g = sand.at(p))
            return {SBX_SABLE, 1, int16_t(std::clamp(g->temperature(gravity, domain.ny), -32768., 32767.)),
                    0, g->saturation()};
        const b2Vec2 *positions = system->GetPositionBuffer();
        for (int i : dilute[domain.index(p)]) {
            const auto &parcel = parcels[i];
            const Vec offset = p - vec(positions[i]);
            if (multi::dot(offset, offset) <= parcel.pixels / (domain.area * multi::pi) &&
                field.clearTo(vec(positions[i]), x, y))
                return {SBX_EAU, 1, int16_t(std::clamp(sensible(i), -32768., 32767.)), 0};
        }
        const auto sample = density(x, y);
        if (sample.volume < waterSurface)
            return {SBX_AIR, 0, 0, 0};
        return {SBX_EAU, 1, int16_t(std::clamp(sample.thermal / sample.volume, -32768., 32767.)), 0};
    }
    void draw(uint8_t *out) const {
        refresh();
        std::fill_n(out, domain.rock.size(), SBX_AIR);
        drawWater(out);
        sand.draw(out);
        for (size_t i = 0; i < domain.rock.size(); ++i)
            if (domain.rock[i])
                out[i] = SBX_ROCHE;
    }
    void add(int x, int y, int r, int m) {
        if (m != SBX_EAU && m != SBX_SABLE)
            return;
        std::map<std::pair<int, int>, SourceBatch> batches;
        domain.pixelsInDisc(x, y, r, [&](int i, int j, Vec p) {
            if (pixel(i, j).materiau != SBX_AIR)
                return;
            const int k = m == SBX_SABLE ? domain.index(p) : int(p.x * 2) + 2 * domain.nx * int(p.y * 2);
            batches[{rock.region(i, j), k}].add(i, j, p, m == SBX_SABLE ? 220 : 180);
        });
        const size_t remaining = m == SBX_SABLE ? sand.limit() - sand.size()
                                                : size_t(system->GetMaxParticleCount()) - parcels.size();
        if (batches.size() > remaining) {
            ++refused;
            return;
        }
        if (batches.empty())
            return;
        dirty = true;
        for (const auto &[key, b] : batches) {
            const auto pos = b.sum / b.count;
            if (m == SBX_SABLE && field.near(pos))
                sand.fitted(b, gravity);
            else if (m == SBX_SABLE)
                sand.add(multi::point(domain, pos, b.count, Grains::density, 220, gravity));
            else
                addWater(multi::point(domain, pos, b.count, 1., 180, gravity));
        }
    }
    size_t refusedBrushes() const { return refused; }
    template <class F> void temperatures(F sample) const {
        for (int i = 0; i < system->GetParticleCount(); ++i)
            sample(sensible(i));
        sand.temperatures(gravity, sample);
    }
    int waterParticleCount() const { return system->GetParticleCount(); }
    // Positions and source-pixel volumes, independent of the reconstructed image.
    template <class F> void visitWater(F sample) const {
        const auto *positions = system->GetPositionBuffer();
        for (int i = 0; i < system->GetParticleCount(); ++i)
            sample(i, vec(positions[i]), parcels[i].pixels);
    }
    size_t grainCount() const { return sand.size(); }
    template <class F> void visitSand(F sample) const { sand.visit(sample); }
    double dampingHeat() const { return dissipated; }
    SbxEauSable waterStorage() const {
        SbxEauSable storage{0, sand.boundWater()};
        for (const auto &p : parcels)
            storage.libre += int64_t(std::llround(p.pixels * multi::quantum));
        return storage;
    }
    void readSaturation(uint8_t *out) const { sand.readSaturation(out); }
    SbxEnergieMouillage wettingEnergy() const { return sand.wettingEnergy(); }
    int loadSand(const SbxAppuiSable *loads, int count) { return sand.loadSand(loads, count, gravity, dt); }
    SbxEnergieAppui sandLoadEnergy() const { return sand.sandLoadEnergy(); }
    multi::Budget budget() const {
        multi::Budget b;
        sand.tally(b);
        for (const auto &p : parcels) {
            b.water += int64_t(std::llround(p.pixels * multi::quantum));
            b.energy += p.energy;
        }
        return b;
    }
};
} // namespace liquid
