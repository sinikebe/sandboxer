#pragma once
#include "grains.hpp"
#include <new>

namespace liquid {
using multi::Vec;
inline Vec vec(b2Vec2 v) { return {v.x, v.y}; }
struct Parcel {
    int64_t pixels;
    double mass, energy;
};
class World {
    static constexpr double gravity = .55, dt = .085;

  public:
    multi::Domain domain;

  private:
    b2World simulation;
    Grains sand;
    b2ParticleSystem *system;
    std::vector<Parcel> parcels;
    double dissipated = 0;
    size_t refused = 0;
    mutable std::vector<multi::Sample> field;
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
    void walls() {
        b2BodyDef def;
        b2Body *body = simulation.CreateBody(&def);
        auto box = [&](double x, double y, double hx, double hy) {
            b2PolygonShape shape;
            shape.SetAsBox(float(hx), float(hy), {float(x), float(y)}, 0);
            b2FixtureDef fixture;
            fixture.shape = &shape;
            fixture.friction = Grains::friction;
            body->CreateFixture(&fixture);
        };
        const double w = domain.nx, h = domain.ny;
        box(-.5, h / 2, .5, h / 2 + 1);
        box(w + .5, h / 2, .5, h / 2 + 1);
        box(w / 2, -.5, w / 2, .5);
        box(w / 2, h + .5, w / 2, .5);
        for (int y = 0; y < domain.ny; ++y)
            for (int x = 0; x < domain.nx;) {
                if (domain.rockFill(y * domain.nx + x) < .2) {
                    ++x;
                    continue;
                }
                const int begin = x;
                while (x < domain.nx && domain.rockFill(y * domain.nx + x) >= .2)
                    ++x;
                box((begin + x) * .5, y + .5, (x - begin) * .5, .5);
            }
    }
    void addWater(const multi::Point &p) {
        b2ParticleDef def;
        def.position.Set(float(p.pos.x), float(p.pos.y));
        def.flags = b2_waterParticle;
        if (system->CreateParticle(def) == b2_invalidParticleIndex)
            throw std::bad_alloc();
        parcels.push_back({p.pixels, p.mass, p.energy});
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
        std::fill(field.begin(), field.end(), multi::Sample{});
        for (auto &b : dilute)
            b.clear();
        const b2Vec2 *positions = system->GetPositionBuffer();
        for (int i = 0; i < system->GetParticleCount(); ++i) {
            const auto &parcel = parcels[i];
            const double volume = parcel.pixels / domain.area, temperature = sensible(i);
            multi::cic(domain, vec(positions[i]), [&](int k, double w, Vec) {
                field[k].volume += w * volume;
                field[k].thermal += w * volume * temperature;
            });
        }
        for (int i = 0; i < system->GetParticleCount(); ++i) {
            const auto &parcel = parcels[i];
            const auto pos = vec(positions[i]);
            if (field[domain.index(pos)].volume < .65) {
                const double r = std::sqrt(parcel.pixels / (domain.area * multi::pi));
                domain.cellsNear(pos, r, [&](int k) { dilute[k].push_back(i); });
            }
        }
        dirty = false;
    }

    static constexpr double waterSurface = .43;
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
            auto at = [&](int x) { return (1 - fy) * field[top + x].volume + fy * field[bottom + x].volume; };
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
                    std::fill(row + begin, row + end, SBX_EAU);
                }
                a = b;
            }
        }
        // Sparse parcels use the same physical disc as the inspector.
        const b2Vec2 *positions = system->GetPositionBuffer();
        for (int i = 0; i < system->GetParticleCount(); ++i) {
            const auto p = vec(positions[i]);
            if (field[domain.index(p)].volume >= .65)
                continue;
            const double r2 = parcels[i].pixels / (domain.area * multi::pi), r = std::sqrt(r2);
            const int y0 = std::max(0, int(std::ceil((p.y - r) * domain.dy - .5)));
            const int y1 = std::min(domain.height - 1, int(std::floor((p.y + r) * domain.dy - .5)));
            for (int y = y0; y <= y1; ++y) {
                const double dy = (y + .5) / domain.dy - p.y;
                const double span = std::sqrt(std::max(0., r2 - dy * dy));
                const int x0 = std::max(0, int(std::ceil((p.x - span) * domain.dx - .5)));
                const int x1 = std::min(domain.width - 1, int(std::floor((p.x + span) * domain.dx - .5)));
                if (x0 <= x1)
                    std::fill_n(out + size_t(y) * domain.width + x0, x1 - x0 + 1, SBX_EAU);
            }
        }
    }

  public:
    World(const SbxScene &s, const int *)
        : domain(s, 72, 42), simulation({0, float(gravity)}), sand(domain, simulation, s.graine),
          field(domain.nx * domain.ny), dilute(field.size()) {
        walls();
        b2ParticleSystemDef def;
        // At small canvas sizes each stratum can contain less than one source
        // pixel. Match the interaction radius to the actual sampling density.
        const double samples = std::min(2., domain.dx) * std::min(2., domain.dy);
        def.radius = float(2. / (3. * std::sqrt(samples)));
        def.destroyByAge = false;
        def.maxCount = int(8 * domain.initial.size());
        parcels.reserve(def.maxCount);
        def.dampingStrength = .8f;
        def.parcelInvMass = invWaterMass;
        def.bodyContactWork = waterGrainWork;
        def.pairContext = this;
        def.pairImpulse = contact;
        system = simulation.CreateParticleSystem(&def);
        for (const auto &p : multi::stratified(domain, s, SBX_EAU, 1., gravity))
            addWater(p);
        sand.load(s, gravity);
    }
    void step() {
        simulation.Step(float(dt), 6, 3, 2);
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
                    0};
        const b2Vec2 *positions = system->GetPositionBuffer();
        for (int i : dilute[domain.index(p)]) {
            const auto &parcel = parcels[i];
            const Vec offset = p - vec(positions[i]);
            if (multi::dot(offset, offset) <= parcel.pixels / (domain.area * multi::pi))
                return {SBX_EAU, 1, int16_t(std::clamp(sensible(i), -32768., 32767.)), 0};
        }
        multi::Sample sample{};
        multi::cic(domain, p, [&](int k, double w, Vec) {
            sample.volume += w * field[k].volume;
            sample.thermal += w * field[k].thermal;
        });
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
        struct Batch {
            int k, count;
            Vec pos;
        };
        std::vector<Batch> batches;
        domain.pixelsInDisc(x, y, r, [&](int i, int j, Vec p) {
            if (pixel(i, j).materiau != SBX_AIR)
                return;
            const int k = m == SBX_SABLE ? domain.index(p) : int(p.x * 2) + 2 * domain.nx * int(p.y * 2);
            auto it = std::lower_bound(batches.begin(), batches.end(), k,
                                       [](const Batch &b, int key) { return b.k < key; });
            if (it == batches.end() || it->k != k)
                it = batches.insert(it, {k, 0, {}});
            ++it->count;
            it->pos += p;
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
        for (const auto &b : batches) {
            const auto pos = b.pos / b.count;
            if (m == SBX_SABLE)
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
    size_t grainCount() const { return sand.size(); }
    double dampingHeat() const { return dissipated; }
    multi::Budget budget() const {
        multi::Budget b;
        sand.tally(b);
        for (const auto &p : parcels) {
            b.water += p.pixels * multi::quantum;
            b.energy += p.energy;
        }
        return b;
    }
};
} // namespace liquid
