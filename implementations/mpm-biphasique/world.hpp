#pragma once
#include "../multiphase/wake.hpp"
#include "../multiphase/points.hpp"
#include <array>
#include "../multiphase/particle_raster.hpp"

namespace mpm {
using multi::Vec;
struct Matrix {
    double xx = 0, xy = 0, yx = 0, yy = 0;
    Vec apply(Vec r) const { return {xx * r.x + xy * r.y, yx * r.x + yy * r.y}; }
    void outer(Vec a, Vec b) {
        xx += a.x * b.x;
        xy += a.x * b.y;
        yx += a.y * b.x;
        yy += a.y * b.y;
    }
};
struct Marker {
    Vec pos{}, velocity{};
    int64_t pixels = 0;
    bool stirredWater = false;
    double mass = 0, thermal = 0;
    Matrix affine{}, stress{};
    double restVolume = 0, logVolume = 0, deviator = 0, shear = 0;
};
struct PhaseNode {
    double mass = 0, volume = 0, heat = 0;
    Vec velocity{}, force{};
};
struct Node {
    std::array<PhaseNode, 2> phase{};
    double porePressure = 0, rhs = 0, nextPressure = 0, packing = 0;
    std::array<double, 4> coefficient{};
    Vec mixture{};
};
class World {
    static constexpr double gravity = .035, dt = .11, bulkWater = 12., bulkSand = 24., shearModulus = 7.;

    // Dynamic shear viscosity in grid units (water density = 1).
    static constexpr double waterViscosity = .015;
    // Kelvin-Voigt contact damping of the packed granular skeleton, in grid units.
    static constexpr double sandBulkDamping = 12., sandShearDamping = 3., sandFriction = .58;

  public:
    multi::Domain domain;

  private:
    std::array<std::vector<Marker>, 2> points, previous;
    std::vector<Node> nodes;
    std::vector<double> previousPressure;
    std::vector<std::array<int, 4>> neighbors;
    std::vector<uint8_t> solidNode, settlingRegions;
    mutable multi::ParticleRaster raster;
    mutable bool dirty = false;
    static double rho(int phase) { return phase ? 2.65 : 1.; }
    static double volume(const Marker &p) { return p.restVolume * std::exp(p.logVolume); }
    void addPoint(int phase, multi::Point base) {
        Marker p{};
        p.pos = base.pos;
        p.mass = base.mass;
        p.pixels = base.pixels;
        p.restVolume = p.mass / rho(phase);
        // The seed includes gravitational potential; the marker stores sensible heat separately.
        p.thermal = base.energy - p.mass * gravity * (domain.ny - p.pos.y);
        points[phase].push_back(p);
    }
    void preloadBed(const SbxScene &s) {
        if (points[1].empty())
            return;
        std::vector<std::vector<Marker *>> columns(domain.width);
        for (auto &p : points[1])
            columns[std::clamp(int(p.pos.x * domain.dx), 0, domain.width - 1)].push_back(&p);
        std::vector<int> surface(domain.height);
        for (int x = 0; x < domain.width; ++x) {
            if (columns[x].empty())
                continue;
            auto material = [&](int y) {
                return s.materiaux[size_t(y) * domain.width + x];
            };
            for (int y = 0; y < domain.height;) {
                if (material(y) != SBX_SABLE) {
                    surface[y++] = -1;
                    continue;
                }
                const int top = y;
                while (y < domain.height && material(y) == SBX_SABLE)
                    ++y;
                const bool supported = y == domain.height || material(y) == SBX_ROCHE;
                std::fill(surface.begin() + top, surface.begin() + y, supported ? top : -1);
            }
            for (auto *p : columns[x]) {
                const double y = p->pos.y * domain.dy;
                const int top = surface[std::clamp(int(y), 0, domain.height - 1)];
                if (top < 0)
                    continue;
                // A supported deposit already bears its own weight at load time.
                // Approximate at-rest lateral pressure by half the vertical pressure.
                const double vertical = rho(1) * gravity * (y - top) / domain.dy;
                const double horizontal = .5 * vertical;
                p->logVolume = -.5 * (vertical + horizontal) / bulkSand;
                p->deviator = .5 * (vertical - horizontal);
                // Preserve both the supplied occupied volume and the initial temperature.
                p->restVolume *= std::exp(-p->logVolume);
            }
        }
    }
    // Quadratic B-splines are C1 across element boundaries. This avoids
    // discontinuous stress forces when material points cross a grid line.
    template <class F> void basis(Vec p, F apply) const {
        const int baseX = int(std::floor(p.x - 1.)), baseY = int(std::floor(p.y - 1.));
        const double fx = p.x - (baseX + .5), fy = p.y - (baseY + .5);
        auto factors = [](double f, double *w, double *g) {
            w[0] = .5 * (1.5 - f) * (1.5 - f);
            w[1] = .75 - (f - 1) * (f - 1);
            w[2] = .5 * (f - .5) * (f - .5);
            g[0] = f - 1.5;
            g[1] = 2 * (1 - f);
            g[2] = f - .5;
        };
        double wx[3], wy[3], gx[3], gy[3];
        factors(fx, wx, gx);
        factors(fy, wy, gy);
        for (int j = 0; j < 3; ++j)
            for (int i = 0; i < 3; ++i) {
                const int k = std::clamp(baseX + i, 0, domain.nx - 1) +
                              domain.nx * std::clamp(baseY + j, 0, domain.ny - 1);
                apply(k, wx[i] * wy[j], Vec{gx[i] * wy[j], wx[i] * gy[j]});
            }
    }
    static Vec frictionLimited(Vec shear, double pressure) {
        const double magnitude = std::hypot(shear.x, shear.y), limit = sandFriction * pressure;
        return magnitude > limit ? shear * (limit / magnitude) : shear;
    }
    void constitutive(Marker &p, int phase) {
        const auto &a = p.affine;
        if (!phase) {
            const double shear = waterViscosity * (a.xy + a.yx);
            p.thermal += dt * volume(p) * waterViscosity *
                         (2 * a.xx * a.xx + 2 * a.yy * a.yy + (a.xy + a.yx) * (a.xy + a.yx));
            p.stress = {2 * waterViscosity * a.xx, shear, shear, 2 * waterViscosity * a.yy};
            return;
        }
        const double dilation = a.xx + a.yy;
        const Vec strainRate{a.xx - a.yy, a.xy + a.yx};
        const double previousElastic = elastic(p, 1);
        p.logVolume = std::clamp(p.logVolume + dt * dilation, -.55, .16);
        const double pressure = std::max(0., -p.logVolume) * bulkSand;
        const double turn = (a.yx - a.xy) * dt;
        const Vec rotated{p.deviator * std::cos(turn) - p.shear * std::sin(turn),
                          p.deviator * std::sin(turn) + p.shear * std::cos(turn)};
        const Vec stored = frictionLimited(rotated + strainRate * (shearModulus * dt), pressure);
        p.deviator = stored.x;
        p.shear = stored.y;
        // Only deformation dissipates energy. Contacts cannot pull grains together
        // or transmit shear above the friction cone, even during unloading.
        const double contactPressure = std::max(0., pressure - sandBulkDamping * dilation);
        const Vec contact = frictionLimited(stored + strainRate * sandShearDamping, contactPressure);
        p.stress = {contact.x - contactPressure, contact.y, contact.y, -contact.x - contactPressure};
        // Irreversible stress work (plastic yield and viscous contact). Elastic
        // strain energy is accounted for separately in the mechanical budget.
        const double work =
            volume(p) * dt * (p.stress.xx * a.xx + contact.y * strainRate.y + p.stress.yy * a.yy);
        p.thermal += std::max(0., work - (elastic(p, 1) - previousElastic));
    }
    void scatter() {
        std::fill(nodes.begin(), nodes.end(), Node{});
        for (const auto &p : points[1])
            basis(p.pos, [&](int k, double w, Vec) { nodes[k].packing += w * p.mass / rho(1); });
        for (int phase = 0; phase < 2; ++phase)
            for (auto &p : points[phase]) {
                double packing = 0.;
                if (phase)
                    basis(p.pos, [&](int k, double w, Vec) { packing += w * nodes[k].packing; });
                // Below the granular contact threshold the sand is in free flight;
                // it must not carry an elastic arch across a dilute falling stream.
                if (phase && packing < .5) {
                    p.thermal += elastic(p, phase);
                    p.restVolume = p.mass / rho(1);
                    p.logVolume = 0.;
                    p.deviator = 0.;
                    p.shear = 0.;
                    p.stress = {};
                } else
                    constitutive(p, phase);
                const double v = volume(p);
                basis(p.pos, [&](int k, double w, Vec grad) {
                    auto &n = nodes[k].phase[phase];
                    const double m = w * p.mass;
                    n.mass += m;
                    n.volume += w * v;
                    // Transfer the full local velocity gradient in both phases. Discarding
                    // the affine part damps liquid motion on every grid round trip.
                    n.velocity += (p.velocity + p.affine.apply(domain.centre(k) - p.pos)) * m;
                    n.force -= p.stress.apply(grad) * v;
                });
            }
        for (auto &n : nodes) {

            for (auto &f : n.phase)
                if (f.mass > 1e-10) {
                    f.velocity = (f.velocity + f.force * dt) / f.mass;
                    f.velocity.y += gravity * dt;
                }
        }
    }
    double liquidCapacity(int k) const {
        // Retain the porous-sand regularisation only in the open fraction of a cell.
        const double open = std::max(0., 1. - domain.occupiedFraction(k));
        return std::max(.12 * open, open - nodes[k].phase[1].volume);
    }
    void projectLiquid() {
        // Mixed velocity-pressure MPM: pressure is a grid unknown and water
        // points retain their reference volume. The surface is at ambient pressure.
        for (int k = 0; k < int(nodes.size()); ++k) {
            auto &n = nodes[k];
            const double porosity = std::clamp(liquidCapacity(k), .12, 1.);
            const double saturation = multi::unit(n.phase[0].mass / porosity);
            n.mixture = (n.phase[0].velocity * porosity + n.phase[1].velocity * (1 - porosity)) * saturation;
            n.porePressure = previousPressure[k];
        }
        for (int k = 0; k < int(nodes.size()); ++k) {
            auto &n = nodes[k];
            const double voidVolume = std::max(.12, liquidCapacity(k));
            double div = 0;
            for (int d = 0; d < 4; ++d) {
                const int j = neighbors[k][d];
                if (j == k)
                    continue;
                const Vec v = (n.mixture + nodes[j].mixture) * .5;
                div += (d % 2 ? 1. : -1.) * (d < 2 ? v.x : v.y);
            }
            n.rhs = -div / dt + .15 * std::max(0., n.phase[0].mass - voidVolume) / (dt * dt);
            double sum = 0;
            if (n.phase[0].mass >= .55 * voidVolume && !solidNode[k])
                for (int d = 0; d < 4; ++d) {
                    const int j = neighbors[k][d];
                    if (j != k) {
                        n.coefficient[d] = std::min(voidVolume, std::max(.12, liquidCapacity(j)));
                        sum += n.coefficient[d];
                    }
                }
            if (sum) {
                n.rhs /= sum;
                for (auto &a : n.coefficient)
                    a /= sum;
            } else
                n.rhs = 0;
        }
        for (int it = 0; it < 16; ++it) {
            for (size_t k = 0; k < nodes.size(); ++k) {
                auto &n = nodes[k];
                double pressure = n.rhs;
                for (int d = 0; d < 4; ++d)
                    pressure += n.coefficient[d] * nodes[neighbors[k][d]].porePressure;
                n.nextPressure = std::max(0., pressure);
            }
            for (auto &n : nodes)
                n.porePressure = n.nextPressure;
        }
        for (size_t k = 0; k < nodes.size(); ++k)
            previousPressure[k] = nodes[k].porePressure;
    }
    void gridUpdate() {
        for (int k = 0; k < int(nodes.size()); ++k) {
            auto &n = nodes[k];
            auto &water = n.phase[0];
            auto &sand = n.phase[1];
            const auto &adj = neighbors[k];
            const Vec grad{.5 * (nodes[adj[1]].porePressure - nodes[adj[0]].porePressure),
                           .5 * (nodes[adj[3]].porePressure - nodes[adj[2]].porePressure)};
            if (water.mass > 1e-10) {
                const double before = multi::dot(water.velocity, water.velocity);
                water.velocity -= grad * dt;
                water.heat +=
                    .5 * water.mass * std::max(0., before - multi::dot(water.velocity, water.velocity));
            }
            if (water.mass > 1e-10 && sand.mass > 1e-10) {
                const double reduced = water.mass * sand.mass / (water.mass + sand.mass);
                const double rate = 2.5 * multi::unit(water.volume + sand.volume);
                const Vec slip = water.velocity - sand.velocity;
                const double damping = -std::expm1(-rate * dt);
                const double heat = .5 * reduced * multi::dot(slip, slip) * damping * (2 - damping);
                water.heat += heat * sand.mass / (water.mass + sand.mass);
                sand.heat += heat * water.mass / (water.mass + sand.mass);
                const Vec impulse = slip * (reduced * damping) -
                                    grad * (dt * multi::unit(sand.volume) * multi::unit(water.volume));
                water.velocity -= impulse / water.mass;
                sand.velocity += impulse / sand.mass;
            }
            for (int phase = 0; phase < 2; ++phase) {
                auto &f = n.phase[phase];
                if (f.mass <= 1e-10)
                    continue;
                // Walls impose no penetration. A granular wall supports Coulomb friction.
                const double kineticBefore = .5 * f.mass * multi::dot(f.velocity, f.velocity);
                if (solidNode[k])
                    f.velocity = {};
                else if (!phase) {
                    // Partial slip along wetted faces dissipates wall shear locally.
                    constexpr double wallSlip = .8;
                    if ((adj[0] == k) != (adj[1] == k))
                        f.velocity.y *= wallSlip;
                    if ((adj[2] == k) != (adj[3] == k))
                        f.velocity.x *= wallSlip;
                }
                if ((k % domain.nx == 0 && f.velocity.x < 0) ||
                    (k % domain.nx + 1 == domain.nx && f.velocity.x > 0))
                    f.velocity.x = 0;
                if ((k < domain.nx && f.velocity.y < 0) ||
                    (k / domain.nx + 1 == domain.ny && f.velocity.y > 0)) {
                    if (phase)
                        f.velocity.x =
                            std::copysign(std::max(0., std::abs(f.velocity.x) - .55 * std::abs(f.velocity.y)),
                                          f.velocity.x);
                    f.velocity.y = 0;
                }
                const double speed = multi::norm(f.velocity);
                if (speed > 2.5)
                    f.velocity = f.velocity * (2.5 / speed);
                f.heat += kineticBefore - .5 * f.mass * multi::dot(f.velocity, f.velocity);
            }
        }
    }
    void gather() {
        for (int phase = 0; phase < 2; ++phase)
            for (auto &p : points[phase]) {
                Vec u{};
                Matrix gradient{};
                double nodalSpeed2 = 0;
                basis(p.pos, [&](int k, double w, Vec grad) {
                    const auto &n = nodes[k].phase[phase];
                    if (n.mass <= 1e-10)
                        return;
                    u += n.velocity * w;
                    gradient.outer(n.velocity, grad);
                    nodalSpeed2 += w * multi::dot(n.velocity, n.velocity);
                    p.thermal += n.heat * (w * p.mass / n.mass);
                });
                // Kinetic energy lost when different nodal velocities mix at this point.
                p.thermal += .5 * p.mass * std::max(0., nodalSpeed2 - multi::dot(u, u));
                p.affine = gradient;
                p.velocity = u;
                multi::advect(domain, p.pos, p.velocity, dt);
                p.thermal += .5 * p.mass * (multi::dot(u, u) - multi::dot(p.velocity, p.velocity));
            }
    }
    void relaxLiquid() {
        // Correct quadrature clustering in the weakly compressible liquid.
        // Advect markers down the gradient of excess water volume. Mass,
        // sensible plus mechanical energy, and solid stress stay on their points.
        for (int iter = 0; iter < 2; ++iter) {
            for (auto &n : nodes)
                n.porePressure = 0;
            for (const auto &p : points[0])
                basis(p.pos, [&](int k, double w, Vec) { nodes[k].porePressure += w * p.mass; });
            for (int k = 0; k < int(nodes.size()); ++k)
                nodes[k].porePressure -= liquidCapacity(k);
            for (auto &p : points[0]) {
                Vec shift{};
                basis(p.pos, [&](int k, double, Vec grad) {
                    shift -= grad * (.32 * std::max(0., nodes[k].porePressure));
                });
                // Gravity fills under-sampled liquid below a marker. A one-sided
                // repulsion alone leaves persistent voids after an immersed grain
                // pushes markers apart. The receiving cell limits the shift.
                if (settlingRegions[raster.compartment(domain, p.pos)]) {
                    const Vec below{p.pos.x, std::min(p.pos.y + 1., domain.ny - .025)};
                    double vacancy = 0;
                    basis(below, [&](int k, double w, Vec) {
                        if (nodes[k].phase[0].mass > .1 * liquidCapacity(k))
                            vacancy += w * std::clamp(-nodes[k].porePressure, 0., 1.);
                    });
                    shift.y += .025 * vacancy;
                }
                const double r = multi::norm(shift);
                if (r > .12)
                    shift = shift * (.12 / r);
                multi::advect(domain, p.pos, shift, 1.);
            }
        }
    }
    double elastic(const Marker &p, int phase) const {
        const double compression = std::min(0., p.logVolume);
        return p.restVolume * (.5 * (phase ? bulkSand : bulkWater) * compression * compression +
                               (p.deviator * p.deviator + p.shear * p.shear) / (2 * shearModulus));
    }
    struct EnergyStep {
        double before = 0, stored = 0, kinetic = 0, proposedHeat = 0, uphill = 0, limit = 0;
        double heatFraction = 0, speedFactor = 1;
        bool reject = false;
    };
    void balanceStep() {
        // Discrete energy projection in each sealed region. Pressure, APIC transfers
        // and marker redistribution are approximate. Correct the mechanical state
        // when they add energy; never finance a correction by cooling the material.
        std::vector<EnergyStep> sums(raster.compartmentCount());
        auto visit = [&](auto operation) {
            for (int f = 0; f < 2; ++f)
                for (size_t i = 0; i < points[f].size(); ++i) {
                    const auto &old = previous[f][i];
                    operation(points[f][i], old, f, sums[raster.compartment(domain, old.pos)]);
                }
        };
        auto potential = [&](const Marker &p) {
            return p.mass * gravity * (domain.ny - p.pos.y);
        };
        auto kinetic = [](const Marker &p) {
            return .5 * p.mass * multi::dot(p.velocity, p.velocity);
        };
        visit([&](Marker &p, const Marker &old, int f, EnergyStep &s) {
            const double e0 = elastic(old, f), e1 = elastic(p, f), u0 = potential(old), u1 = potential(p);
            s.before += kinetic(old) + u0 + e0;
            s.stored += u1 + e1;
            s.uphill += std::max(0., u1 - u0) + std::max(0., e1 - e0);
            s.kinetic += kinetic(p);
            s.proposedHeat += p.thermal - old.thermal;
        });
        bool limit = false;
        for (auto &s : sums) {
            if (s.stored > s.before && s.uphill > 0) {
                s.limit = std::min(1., (s.stored - s.before) / s.uphill);
                limit = true;
            }
        }
        if (limit)
            visit([&](Marker &p, const Marker &old, int f, EnergyStep &s) {
                if (!s.limit)
                    return;
                const double was = potential(p) + elastic(p, f);
                if (p.pos.y < old.pos.y) {
                    Vec correction{0, s.limit * (old.pos.y - p.pos.y)};
                    multi::advect(domain, p.pos, correction, 1.);
                }
                const double e = elastic(p, f), e0 = elastic(old, f);
                if (e > e0) {
                    const double factor = std::sqrt(std::max(0., 1. - s.limit * (1. - e0 / e)));
                    if (p.logVolume < 0)
                        p.logVolume *= factor;
                    p.deviator *= factor;
                    p.shear *= factor;
                }
                s.stored += potential(p) + elastic(p, f) - was;
            });
        for (auto &s : sums) {
            // Contact, drag, viscosity and the inelastic grid projection propose
            // positive heat. Only mechanical work actually lost can become heat.
            const double available = std::max(0., s.before - s.stored);
            const double loss = std::max(0., available - s.kinetic);
            const double heat = std::min(loss, std::max(0., s.proposedHeat));
            s.heatFraction = s.proposedHeat > 0 ? heat / s.proposedHeat : 0.;
            const double tolerance = 1e-12 * std::max(1., s.before);
            // A wall can prevent the uphill correction. Reject an infeasible
            // mechanical update instead of inventing heat or velocity.
            s.reject =
                s.stored > s.before + tolerance || (s.kinetic <= 1e-22 && available - heat > tolerance);
            if (s.kinetic > 1e-22)
                s.speedFactor = std::sqrt(std::max(0., available - heat) / s.kinetic);
        }
        visit([&](Marker &p, const Marker &old, int, EnergyStep &s) {
            if (s.reject) {
                p = old;
                return;
            }
            p.thermal = old.thermal + s.heatFraction * (p.thermal - old.thermal);
            p.velocity = p.velocity * s.speedFactor;
            p.affine.xx *= s.speedFactor;
            p.affine.xy *= s.speedFactor;
            p.affine.yx *= s.speedFactor;
            p.affine.yy *= s.speedFactor;
        });
    }

    void refresh() const {
        if (!dirty)
            return;
        raster.reconstruct(domain, points);
        dirty = false;
    }

    void updateWalls() {
        for (int k = 0; k < int(nodes.size()); ++k)
            solidNode[k] = domain.rockFill(k) + domain.occupiedFraction(k) >= 1. - 1e-8;
        for (int k = 0; k < int(nodes.size()); ++k) {
            const Vec pos = domain.centre(k);
            constexpr Vec offsets[] = {{-1, 0}, {1, 0}, {0, -1}, {0, 1}};
            for (int d = 0; d < 4; ++d) {
                const int j = domain.index(pos + offsets[d]);
                bool clear = !solidNode[k] && !solidNode[j];
                if (clear && domain.boundaries() && j != k) {
                    const Vec other = domain.centre(j);
                    clear = !domain.solid(domain.pixelX(pos.x), domain.pixelY(pos.y)) &&
                            !domain.solid(domain.pixelX(other.x), domain.pixelY(other.y));
                    Vec trial = pos, velocity = offsets[d];
                    multi::advect(domain, trial, velocity, 1.);
                    clear = clear && multi::dot(velocity, velocity) > 0;
                }
                neighbors[k][d] = clear ? j : k;
            }
        }
    }

  public:
    World(const SbxScene &s, const int *)
        : domain(s, 72, 42), nodes(domain.nx * domain.ny), previousPressure(nodes.size()),
          neighbors(nodes.size()), solidNode(nodes.size()), raster(domain, s) {
        updateWalls();
        for (int phase = 0; phase < 2; ++phase)
            for (const auto &p :
                 multi::stratified(domain, s, phase ? SBX_SABLE : SBX_EAU, rho(phase), gravity))
                addPoint(phase, p);
        preloadBed(s);
    }
    void updateBodies() {
        for (auto &phase : points)
            for (auto &p : phase)
                domain.projectOutside(p.pos);
        updateWalls();
        raster.updateGeometry(domain);
        dirty = true;
    }
    void wake(SbxContactEau c) {
        const multi::Wake wake(domain, c);
        for (auto &p : points[0])
            p.velocity += wake.delta(p.pos, p.velocity);
        // Marker thermal energy is independent of externally supplied kinetic work.
    }
    void step() {
        // A settling grain opens gaps in the water quadrature. Leave an
        // undisturbed hydrostatic bed and other sealed compartments at rest.
        settlingRegions.assign(raster.compartmentCount(), 0);
        for (auto &grain : points[1]) {
            if (!grain.stirredWater && grain.velocity.y <= .05) continue;  // speed in grid units
            const int chamber = raster.compartment(domain, grain.pos);
            if (settlingRegions[chamber]) continue;
            basis(grain.pos, [&](int k, double w, Vec) {
                if (w > .01 && nodes[k].phase[0].mass > .1) {
                    grain.stirredWater = true;
                    settlingRegions[chamber] = 1;
                }
            });
        }
        previous = points;
        for (int sub = 0; sub < 4; ++sub) {
            scatter();
            projectLiquid();
            gridUpdate();
            gather();
            relaxLiquid();
        }
        balanceStep();
        dirty = true;
    }
    SbxPixel pixel(int x, int y) const {
        refresh();
        return raster.inspect(domain, x, y);
    }
    void draw(uint8_t *out) const {
        refresh();
        std::copy(raster.material.begin(), raster.material.end(), out);
    }
    void add(int x, int y, int r, int mat) {
        if (mat != SBX_EAU && mat != SBX_SABLE)
            return;
        refresh();
        raster.deposit(domain, x, y, r, mat, [&](Vec pos, int count) {
            const int phase = mat == SBX_SABLE;
            addPoint(phase, multi::point(domain, pos, count, rho(phase), phase ? 220 : 180, gravity));
        });
    }
    // Sample physical markers independently of the rendered pixels.
    template <class F> void visitMaterial(int material, F sample) const {
        for (const auto &p : points[material == SBX_SABLE])
            sample(p);
    }
    multi::Budget budget() const {
        multi::Budget b;
        for (int f = 0; f < 2; ++f)
            for (const auto &p : points[f]) {
                (f ? b.sand : b.water) += std::llround(p.mass * domain.area / rho(f) * multi::quantum);
                b.kinetic += .5 * p.mass * multi::dot(p.velocity, p.velocity);
                b.potential += p.mass * gravity * (domain.ny - p.pos.y);
                b.elastic += elastic(p, f);
                b.thermal += p.thermal;
            }
        b.energy = b.thermal + b.kinetic + b.potential + b.elastic;
        return b;
    }
};
} // namespace mpm
