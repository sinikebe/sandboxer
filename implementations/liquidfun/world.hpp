#pragma once
#include "../multiphase/points.hpp"
#include <Box2D/Box2D.h>
#include <array>

namespace liquid {
using multi::Vec;
inline Vec vec(b2Vec2 v) { return {v.x, v.y}; }
struct Parcel {
    int material;
    int64_t pixels;
    double mass, energy;
};
class World {
    static constexpr double gravity = .55, dt = .085;

  public:
    multi::Domain domain;

  private:
    b2World simulation;
    b2ParticleSystem *system;
    std::vector<Parcel> parcels;
    double dissipated = 0;
    mutable std::array<std::vector<multi::Sample>, 2> field;
    mutable std::vector<std::vector<int>> dilute;
    mutable bool dirty = true;

    // The stock pressure, powder and damping routines request an equal-mass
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
    void walls() {
        b2BodyDef def;
        b2Body *body = simulation.CreateBody(&def);
        auto box = [&](double x, double y, double hx, double hy) {
            b2PolygonShape shape;
            shape.SetAsBox(float(hx), float(hy), {float(x), float(y)}, 0);
            body->CreateFixture(&shape, 0.f);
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
    void create(int m, const multi::Point &p) {
        b2ParticleDef def;
        def.position.Set(float(p.pos.x), float(p.pos.y));
        def.flags = m == SBX_SABLE ? b2_powderParticle : b2_waterParticle;
        const int index = system->CreateParticle(def);
        if (index != int(parcels.size()))
            throw std::bad_alloc();
        parcels.push_back({m, p.pixels, p.mass, p.energy});
    }
    double sensible(int i) const {
        const auto &parcel = parcels[i];
        const auto p = system->GetPositionBuffer()[i], u = system->GetVelocityBuffer()[i];
        return parcel.energy / parcel.mass - gravity * (domain.ny - p.y) - .5 * b2Dot(u, u);
    }
    void refresh() const {
        if (!dirty)
            return;
        for (auto &f : field)
            std::fill(f.begin(), f.end(), multi::Sample{});
        for (auto &b : dilute)
            b.clear();
        const b2Vec2 *positions = system->GetPositionBuffer();
        for (int i = 0; i < system->GetParticleCount(); ++i) {
            const auto &parcel = parcels[i];
            const int phase = parcel.material == SBX_SABLE;
            const double volume = parcel.pixels / domain.area, temperature = sensible(i);
            multi::cic(domain, vec(positions[i]), [&](int k, double w, Vec) {
                field[phase][k].volume += w * volume;
                field[phase][k].thermal += w * volume * temperature;
            });
        }
        for (int i = 0; i < system->GetParticleCount(); ++i) {
            const auto &parcel = parcels[i];
            const auto pos = vec(positions[i]);
            const int phase = parcel.material == SBX_SABLE;
            if (field[phase][domain.index(pos)].volume < .65) {
                const double r = std::sqrt(parcel.pixels / (domain.area * multi::pi));
                domain.cellsNear(pos, r, [&](int k) { dilute[k].push_back(i); });
            }
        }
        dirty = false;
    }

  public:
    World(const SbxScene &s, const int *)
        : domain(s, 72, 42), simulation({0, float(gravity)}), dilute(domain.nx * domain.ny) {
        walls();
        b2ParticleSystemDef def;
        def.radius = 1.f / 3;
        def.destroyByAge = false;
        def.dampingStrength = .8f;
        def.powderStrength = .45f;
        def.pairContext = this;
        def.pairImpulse = contact;
        system = simulation.CreateParticleSystem(&def);
        for (int phase = 0; phase < 2; ++phase) {
            field[phase].resize(dilute.size());
            const int mat = phase ? SBX_SABLE : SBX_EAU;
            for (const auto &p : multi::stratified(domain, s, mat, phase ? 2.65 : 1., gravity))
                create(mat, p);
        }
    }
    void step() {
        simulation.Step(float(dt), 6, 3, 2);
        dirty = true;
    }
    SbxPixel pixel(int x, int y) const {
        if (domain.rock[size_t(y) * domain.width + x])
            return {SBX_ROCHE, 0, 0, 0};
        refresh();
        const Vec p = domain.position(x, y);
        const b2Vec2 *positions = system->GetPositionBuffer();
        for (int i : dilute[domain.index(p)]) {
            const auto &parcel = parcels[i];
            const Vec offset = p - vec(positions[i]);
            if (multi::dot(offset, offset) <= parcel.pixels / (domain.area * multi::pi))
                return {uint8_t(parcel.material), 1, int16_t(std::clamp(sensible(i), -32768., 32767.)), 0};
        }
        multi::Sample samples[2]{};
        multi::cic(domain, p, [&](int k, double w, Vec) {
            for (int f = 0; f < 2; ++f) {
                samples[f].volume += w * field[f][k].volume;
                samples[f].thermal += w * field[f][k].thermal;
            }
        });
        const int f = samples[1].volume >= samples[0].volume;
        if (samples[f].volume < .43)
            return {SBX_AIR, 0, 0, 0};
        return {uint8_t(f ? SBX_SABLE : SBX_EAU), 1,
                int16_t(std::clamp(samples[f].thermal / samples[f].volume, -32768., 32767.)), 0};
    }
    void draw(uint8_t *out) const {
        refresh();
        for (int y = 0; y < domain.height; ++y)
            for (int x = 0; x < domain.width; ++x)
                out[size_t(y) * domain.width + x] = pixel(x, y).materiau;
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
            const int k = int(p.x * 2) + 2 * domain.nx * int(p.y * 2);
            auto it = std::lower_bound(batches.begin(), batches.end(), k,
                                       [](const Batch &b, int key) { return b.k < key; });
            if (it == batches.end() || it->k != k)
                it = batches.insert(it, {k, 0, {}});
            ++it->count;
            it->pos += p;
        });
        for (const auto &b : batches)
            create(m, multi::point(domain, b.pos / b.count, b.count, m == SBX_SABLE ? 2.65 : 1.,
                                   m == SBX_SABLE ? 220 : 180, gravity));
        dirty = true;
    }
    double dampingHeat() const { return dissipated; }
    multi::Budget budget() const {
        multi::Budget b;
        for (int i = 0; i < system->GetParticleCount(); ++i) {
            const auto &p = parcels[i];
            (p.material == SBX_EAU ? b.water : b.sand) += p.pixels * multi::quantum;
            b.energy += p.energy;
        }
        return b;
    }
};
} // namespace liquid
