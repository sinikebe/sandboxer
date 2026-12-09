#pragma once
#include "../multiphase/wake.hpp"
#include "../multiphase/fluid_grid.hpp"
#include "../multiphase/grain_brush.hpp"
#include "../multiphase/particle_raster.hpp"

namespace gic {
using multi::Vec;

struct Node {
    double water = 0, solidVolume = 0, porosity = 1, pressure = 0, rhs = 0, diagonal = 0, work = 0;
    Vec fluid{}, solid{}, mixed{}, gradient{};
};

// Native PIC markers can surrender a fraction of their original source
// pixels to pores. Volumes stay on the integer 1/quantum lattice.
struct WaterMarker {
    Vec pos, velocity;
    double pixels, mass, energy;
    explicit WaterMarker(const multi::Point &p)
        : pos(p.pos), velocity(p.velocity), pixels(double(p.pixels)), mass(p.mass), energy(p.energy) {}
};

class World {
    static constexpr double gravity = .035, dt = .22;

  public:
    multi::Domain domain;

  private:
    multi::FluidGrid mesh;
    std::vector<uint8_t> nearRock;
    b2World contacts;
    multi::Grains grains;
    multi::Emitter emitter;
    std::vector<WaterMarker> liquid;
    std::vector<Node> nodes;
    std::vector<double> scratch, coefficient;
    mutable multi::ParticleRaster raster;
    mutable bool dirty = false, needsIndex = true;
    bool started = false;

    void absorb() {
        auto visible = [&](Vec a, Vec b) { return mesh.visible(a, b); };
        grains.beginWetting(gravity, visible);
        bool empty = false;
        for (auto &water : liquid) {
            const double radius = std::sqrt(water.pixels / (domain.area * multi::pi));
            auto *grain = grains.touching(water.pos, radius, visible);
            if (grain && grains.absorbParcel(*grain, water, water.velocity, water.pos, gravity)) empty = true;
        }
        if (empty)
            liquid.erase(std::remove_if(liquid.begin(), liquid.end(),
                                         [](const WaterMarker &water) { return !water.pixels; }), liquid.end());
    }

    // Restrict each CIC basis function to the open pieces of its cell visible
    // from the marker. Renormalise both the weights and their derivatives.
    template <class F> void stencil(Vec p, F visit) const {
        if (!domain.boundaries()) {
            multi::cic(domain, p, visit);
            return;
        }
        if (!nearRock[domain.index(p)]) {
            multi::cic(domain, p, [&](int base, double w, Vec grad) { visit(mesh.begin(base), w, grad); });
            return;
        }
        auto pieces = [&](auto apply) {
            multi::cic(domain, p, [&](int base, double w, Vec grad) {
                mesh.nearbyPatches(base, p, [&](int k, double area) { apply(k, w * area, grad * area); });
            });
        };
        double total = 0;
        Vec gradient{};
        pieces([&](int, double w, Vec grad) {
            total += w;
            gradient += grad;
        });
        if (total > 0)
            pieces([&](int k, double w, Vec grad) {
                const double fraction = w / total;
                visit(k, fraction, (grad - gradient * fraction) / total);
            });
    }
    template <class F> void grainSamples(F sample) {
        grains.forEach([&](multi::Grain &g) {
            for (auto *f = g.body->GetFixtureList(); f; f = f->GetNext()) {
                b2MassData data;
                f->GetMassData(&data);
                const auto p = g.body->GetWorldPoint(data.center);
                sample(g, Vec{p.x, p.y}, data.mass / f->GetDensity());
            }
        });
    }
    static Vec velocityAt(const multi::Grain &grain, Vec pos) {
        const auto u = grain.body->GetLinearVelocityFromWorldPoint({float(pos.x), float(pos.y)});
        return {u.x, u.y};
    }
    void scatter() {
        std::fill(nodes.begin(), nodes.end(), Node{});
        for (const auto &p : liquid)
            stencil(p.pos, [&](int k, double w, Vec) {
                nodes[k].water += w * p.mass;
                nodes[k].fluid += p.velocity * (w * p.mass);
            });
        grainSamples([&](multi::Grain &g, Vec pos, double volume) {
            const Vec u = velocityAt(g, pos);
            stencil(pos, [&](int k, double w, Vec) {
                nodes[k].solidVolume += w * volume;
                nodes[k].solid += u * (w * volume);
            });
        });
        for (size_t k = 0; k < nodes.size(); ++k) {
            auto &n = nodes[k];
            n.porosity = std::clamp(1. - n.solidVolume / mesh.patches[k].area, .12, 1.);
            if (n.water > 1e-10) {
                n.fluid = n.fluid / n.water;
                n.fluid.y += gravity * dt;
            }
            if (n.solidVolume > 0)
                n.solid = n.solid / n.solidVolume;
            n.mixed = n.fluid * n.porosity + n.solid * (1 - n.porosity);
        }
    }
    void project() {
        // Only open pixel faces carry discharge, pressure, or work. Two pools
        // inside the same coarse cell on opposite sides of rock stay independent.
        for (size_t i = 0; i < mesh.faces.size(); ++i) {
            const auto &f = mesh.faces[i];
            auto &a = nodes[f.a], &b = nodes[f.b];
            const double flow = .5 * multi::dot(a.mixed + b.mixed, f.normal) * f.length / dt;
            a.rhs -= flow;
            b.rhs += flow;
            const double c = std::min(a.porosity, b.porosity) * f.length * f.invDistance;
            coefficient[i] = c;
            a.diagonal += c;
            b.diagonal += c;
        }
        for (size_t k = 0; k < nodes.size(); ++k) {
            auto &n = nodes[k];
            const double pore = mesh.patches[k].area * n.porosity;
            n.rhs += .16 * std::max(0., n.water - pore) / (dt * dt);
            n.diagonal = n.water >= pore * .55 && n.diagonal > 0 ? 1. / n.diagonal : 0.;
        }
        for (int it = 0; it < 14; ++it) {
            for (size_t k = 0; k < nodes.size(); ++k)
                scratch[k] = nodes[k].rhs;
            for (size_t i = 0; i < mesh.faces.size(); ++i) {
                const auto &f = mesh.faces[i];
                scratch[f.a] += coefficient[i] * nodes[f.b].pressure;
                scratch[f.b] += coefficient[i] * nodes[f.a].pressure;
            }
            for (size_t k = 0; k < nodes.size(); ++k)
                nodes[k].pressure = std::max(0., scratch[k] * nodes[k].diagonal);
        }
        for (const auto &f : mesh.faces) {
            auto &a = nodes[f.a], &b = nodes[f.b];
            const Vec grad = f.normal * (.5 * (b.pressure - a.pressure) * f.invDistance);
            a.gradient += grad * f.shareA;
            b.gradient += grad * f.shareB;
            if (a.water > 1e-8 && b.water > 1e-8) {
                const double work = .25 * dt * (a.pressure + b.pressure) *
                                    multi::dot(a.mixed + b.mixed, f.normal) * f.length *
                                    std::min(a.porosity, b.porosity);
                a.work -= work;
                b.work += work;
            }
        }
        for (auto &n : nodes)
            n.fluid -= n.gradient * dt;
    }
    void exchange() {
        grainSamples([&](multi::Grain &g, Vec pos, double volume) {
            stencil(pos, [&](int k, double w, Vec) {
                auto &n = nodes[k];
                if (n.water < 1e-8 || w <= 0)
                    return;
                const double wet = multi::unit(n.water / (n.porosity * mesh.patches[k].area));
                const Vec velocity = velocityAt(g, pos);
                const Vec slip = n.fluid - velocity;
                const double radius = std::sqrt((1. - g.compaction) * g.pixels / (domain.area * multi::pi));
                const double drag =
                    wet * w * volume * (.18 + multi::norm(slip)) / (std::max(.08, radius) * n.porosity);
                const Vec impulse = (slip * (dt * drag) - n.gradient * (dt * w * volume * wet)) /
                                    (1 + dt * drag * (1 / g.mass + 1 / n.water));
                const double work = multi::dot(impulse, (n.fluid + velocity) * .5);
                g.body->ApplyLinearImpulse({float(impulse.x), float(impulse.y)}, {float(pos.x), float(pos.y)},
                                           true);
                n.fluid -= impulse / n.water;
                g.energy += work;
                n.work -= work;
            });
        });
    }
    void regularise() {
        for (int iteration = 0; iteration < 2; ++iteration) {
            std::fill(scratch.begin(), scratch.end(), 0.);
            for (const auto &p : liquid)
                stencil(p.pos, [&](int k, double w, Vec) { scratch[k] += w * p.mass; });
            for (size_t k = 0; k < scratch.size(); ++k)
                scratch[k] = std::max(0., scratch[k] / (mesh.patches[k].area * nodes[k].porosity) - 1.);
            for (auto &p : liquid) {
                Vec shift{};
                stencil(p.pos, [&](int k, double, Vec grad) { shift -= grad * (.22 * scratch[k]); });
                const double len = multi::norm(shift);
                if (len > .16)
                    shift = shift * (.16 / len);
                multi::advect(domain, p.pos, shift, 1.);
            }
        }
    }
    void refresh() const {
        if (!dirty)
            return;
        raster.beginFrame(domain);
        grains.draw(raster.material.data());
        if (domain.hasRock)
            for (size_t i = 0; i < domain.rock.size(); ++i)
                if (domain.rock[i])
                    raster.material[i] = SBX_ROCHE;
        raster.reconstructPhase(domain, 0, liquid, [&](const auto &p) {
            return p.energy -
                   p.mass * (gravity * (domain.ny - p.pos.y) + .5 * multi::dot(p.velocity, p.velocity));
        });
        dirty = false;
    }

  public:
    World(const SbxScene &s, const int *)
        : domain(s, 72, 42), mesh(domain, 0.), contacts({0, float(gravity)}),
          grains(domain, contacts, s.graine, 0, (s.interactions & SBX_ABSORPTION) != 0,
                (s.interactions & SBX_EMPREINTES) != 0),
          nodes(mesh.size()), scratch(nodes.size()), coefficient(mesh.faces.size()), raster(domain, s) {
        const auto initialWater = multi::stratified(domain, s, SBX_EAU, 1., gravity);
        liquid.reserve(initialWater.size());
        for (const auto &p : initialWater) liquid.emplace_back(p);
        if (domain.hasRock) {
            nearRock.resize(domain.initial.size());
            for (int k = 0; k < int(nearRock.size()); ++k)
                if (domain.initial[k].count[SBX_ROCHE])
                    domain.cellsNear(domain.centre(k), 1., [&](int j) { nearRock[j] = 1; });
        }
        multi::RockLayout rock(domain);
        grains.addWalls(rock);
        // The bulk bed uses coarse grains. Thin unsupported layers need smaller
        // grains to collapse and slide past each other under the water load.
        grains.load(s, rock, gravity, 2, 5);
    }
    void updateBodies() {
        grains.updateBodies(domain, gravity);
        for (auto &p : liquid) {
            const double y = p.pos.y;
            domain.projectOutside(p.pos);
            p.energy += p.mass * gravity * (y - p.pos.y);
        }
        mesh.replace(multi::FluidGrid(domain, 0.));
        nodes.resize(mesh.size());
        scratch.resize(mesh.size());
        coefficient.resize(mesh.faces.size());
        nearRock.assign(domain.initial.size(), 0);
        for (int k = 0; k < int(nearRock.size()); ++k)
            if (domain.initial[k].count[SBX_ROCHE] || domain.occupiedFraction(k) > 1e-8)
                domain.cellsNear(domain.centre(k), 1., [&](int j) { nearRock[j] = 1; });
        raster.updateGeometry(domain);
        dirty = needsIndex = true;
    }
    void wake(SbxContactEau c) {
        const multi::Wake wake(domain, c);
        for (auto &p : liquid) {
            const Vec du = wake.delta(p.pos, p.velocity);
            p.energy += wake.work(p.velocity, du, p.mass);
            p.velocity += du;
        }
    }
    void step() {
        grains.prepareLoads(gravity, dt);
        if (grains.absorbs()) absorb();
        if (!liquid.empty()) {
            scatter();
            project();
            exchange();
            for (auto &p : liquid) {
                Vec u{};
                stencil(p.pos, [&](int k, double w, Vec) {
                    const auto &n = nodes[k];
                    u += n.fluid * w;
                    if (n.water > 1e-8)
                        p.energy += n.work * (w * p.mass / n.water);
                });
                const double speed = multi::norm(u);
                p.velocity = speed > 2. ? u * (2. / speed) : u;
                multi::advect(domain, p.pos, p.velocity, dt);
            }
            regularise();
        }
        contacts.Step(float(dt), 8, 3);
        grains.finishLoads(dt);
        dirty = true;
        needsIndex = true;
        started = true;
    }
    SbxPixel pixel(int x, int y) const {
        refresh();
        auto p = raster.inspect(domain, x, y);
        if (p.materiau == SBX_SABLE && started) {
            if (needsIndex) {
                grains.reindex();
                needsIndex = false;
            }
            if (const auto *a = grains.at(domain.position(x, y))) {
                p.temperature = int16_t(std::clamp(a->temperature(gravity, domain.ny), -32768., 32767.));
                p.saturation = a->saturation();
            }
        }
        return p;
    }
    void draw(uint8_t *out) const {
        refresh();
        std::copy(raster.material.begin(), raster.material.end(), out);
    }
    void add(int x, int y, int r, int mat) {
        if (mat != SBX_EAU && mat != SBX_SABLE)
            return;
        refresh();
        if (mat == SBX_EAU) {
            raster.deposit(domain, x, y, r, mat, [&](Vec pos, int count) {
                liquid.emplace_back(multi::point(domain, pos, count, 1., 180, gravity));
            });
            return;
        }
        multi::Brush brush;
        emitter.prepare(x, y, r, domain);
        domain.pixelsInDisc(x, y, r, [&](int i, int j, Vec) {
            if (emitter.available(i, j) && raster.material[size_t(j) * domain.width + i] == SBX_AIR)
                brush.accept(i, j);
        });
        brush.grains([&](const auto &rects) {
            emitter.emitted(grains.paint(rects, gravity, 220), rects);
            needsIndex = true;
            for (const auto &b : rects)
                for (int j = b.y0; j < b.y1; ++j)
                    for (int i = b.x0; i < b.x1; ++i)
                        raster.paint(j * domain.width + i, mat);
        });
    }
    template <class F> void visitWater(F sample) const {
        for (const auto &p : liquid)
            sample(p.pos, p.pixels);
    }
    template <class F> void visitSand(F sample) const { grains.visit(sample); }
    SbxEauSable waterStorage() const {
        SbxEauSable storage{0, grains.boundWater()};
        for (const auto &p : liquid)
            storage.libre += int64_t(std::llround(p.pixels * multi::quantum));
        return storage;
    }
    void readSaturation(uint8_t *out) const { grains.readSaturation(out); }
    SbxEnergieMouillage wettingEnergy() const { return grains.wettingEnergy(); }
    int loadSand(const SbxAppuiSable *loads, int count) { return grains.loadSand(loads, count, gravity, dt); }
    SbxEnergieAppui sandLoadEnergy() const { return grains.sandLoadEnergy(); }
    multi::Budget budget() const {
        multi::Budget b;
        for (const auto &p : liquid) {
            b.water += int64_t(std::llround(p.pixels * multi::quantum));
            b.energy += p.energy;
        }
        grains.tally(b);
        return b;
    }
};
} // namespace gic
