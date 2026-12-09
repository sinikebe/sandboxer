#pragma once
#include "../multiphase/wake.hpp"
#include "../multiphase/points.hpp"
#include "../multiphase/fluid_grid.hpp"
#include "../multiphase/sand_contact.hpp"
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
    double pixels = 0; // free liquid or dry solid, in source-pixel volumes
    int64_t retained = 0; // pore water of a solid marker, in multi::quantum per pixel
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
    friend struct CapillaryTrial;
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
    bool wetting, footprints;
    SbxEnergieMouillage exchanges{};
    std::vector<double> compaction;
    SbxEnergieAppui loadEnergy{};
    struct SandCell { int head = -1; int64_t capacity = 0, retained = 0; };
    mutable std::vector<SandCell> sandCells;
    mutable std::vector<int> nextGrain;
    mutable bool sandIndexDirty = true;
    std::vector<int64_t> absorbed;
    static constexpr double suction = 1.5 * gravity; // capillary head in grid units
    static int64_t poreCapacity(const Marker &p) {
        return std::llround(p.pixels * (multi::quantum / 4));
    }
    static double saturation(const Marker &p) {
        return p.retained ? double(p.retained) / poreCapacity(p) : 0.;
    }
    double wettingEnergy(int64_t held, int64_t capacity) const {
        // The marginal attraction decreases linearly as the pores fill.
        return -suction * (held / (double(multi::quantum) * domain.area)) *
               (1. - .5 * double(held) / capacity);
    }
    void indexSand() const {
        if (!sandIndexDirty) return;
        sandCells.assign(nodes.size(), {});
        nextGrain.resize(points[1].size());
        for (size_t i = 0; i < points[1].size(); ++i) {
            const Marker &p = points[1][i];
            auto &cell = sandCells[domain.index(p.pos)];
            nextGrain[i] = cell.head;
            cell.head = int(i);
            cell.capacity += poreCapacity(p);
            cell.retained += p.retained;
        }
        sandIndexDirty = false;
    }
    template<class F> void nearbyGrains(Vec pos, F visit) const {
        const int base = domain.index(pos), x = base % domain.nx, y = base / domain.nx;
        for (int j = std::max(0, y - 1); j <= std::min(domain.ny - 1, y + 1); ++j)
            for (int i = std::max(0, x - 1); i <= std::min(domain.nx - 1, x + 1); ++i)
                for (int g = sandCells[j * domain.nx + i].head; g >= 0; g = nextGrain[g])
                    visit(g);
    }
    bool contact(const Marker &a, const Marker &b) const {
        // The pair of quadrature samples represents two finite patches.
        const double radius = .60 * (std::min(1., std::sqrt(a.pixels / domain.area)) +
                                     std::min(1., std::sqrt(b.pixels / domain.area)));
        const Vec gap = b.pos - a.pos;
        return multi::dot(gap, gap) <= radius * radius && multi::visibleSegment(domain, a.pos, b.pos);
    }
    void transfer(Marker &from, bool poreSource, int destIndex, int64_t request) {
        auto &to = points[1][destIndex];
        const int64_t cap = poreCapacity(to);
        const int64_t available = poreSource ? from.retained : std::llround(from.pixels * multi::quantum);
        const int64_t units = std::min({request, available, cap - to.retained,
                                       std::max<int64_t>(1, cap / 16) - absorbed[destIndex]});
        if (units <= 0) return;
        const double dm = units / (double(multi::quantum) * domain.area);
        // Binding exchanges surface energy, gravitational work and the kinetic
        // energy lost when the two velocities mix. Momentum transfers with water.
        const double potential = dm * gravity * (from.pos.y - to.pos.y);
        double surface = wettingEnergy(to.retained + units, cap) - wettingEnergy(to.retained, cap);
        if (poreSource) {
            const auto sourceCap = poreCapacity(from);
            surface += wettingEnergy(from.retained - units, sourceCap) - wettingEnergy(from.retained, sourceCap);
        }
        const double released = -potential - surface;
        if (released < -1e-14 * dm) return; // the capillary head cannot lift this water
        const double share = poreSource ? dm / from.mass : double(units) / available;
        const double heat = from.thermal * share;
        const Vec slip = from.velocity - to.velocity;
        const double dissipation = .5 * dm * to.mass / (to.mass + dm) * multi::dot(slip, slip);
        to.velocity += slip * (dm / (to.mass + dm));
        to.thermal += heat + released + dissipation;
        to.mass += dm;
        to.retained += units;
        from.thermal -= heat;
        from.mass -= dm;
        if (poreSource)
            from.retained -= units;
        else {
            from.pixels = double(available - units) / multi::quantum;
            from.restVolume *= 1. - share;
        }
        exchanges.potential += potential;
        exchanges.surface += surface;
        exchanges.kinetic -= dissipation;
        exchanges.thermal += released + dissipation;
        absorbed[destIndex] += units;
    }
    void soak() {
        sandIndexDirty = true;
        if (points[1].empty()) return;
        indexSand();
        absorbed.assign(points[1].size(), 0);
        for (auto &water : points[0])
            nearbyGrains(water.pos, [&](int i) {
                const auto &grain = points[1][i];
                if (water.pixels > 0 && grain.retained < poreCapacity(grain) && contact(water, grain))
                    transfer(water, false, i, poreCapacity(grain));
            });
        points[0].erase(std::remove_if(points[0].begin(), points[0].end(),
                                       [](const Marker &p) { return p.pixels == 0; }), points[0].end());
        // A newly absorbed dose can leave its host on a later tick; this bounds
        // the propagation speed independently of the order of the markers.
        for (size_t i = 0; i < points[1].size(); ++i) {
            auto &grain = points[1][i];
            const int64_t mobile = grain.retained - absorbed[i];
            if (mobile <= 0) continue;
            const int64_t keep = grain.retained - std::min(mobile, std::max<int64_t>(1, poreCapacity(grain) / 16));
            nearbyGrains(grain.pos, [&](int j) {
                if (grain.retained <= keep || size_t(j) == i) return;
                const auto &other = points[1][j];
                const double gradient = saturation(grain) - saturation(other);
                if (gradient <= 0. || !contact(grain, other)) return;
                const int64_t equalize = int64_t(gradient /
                            (1. / poreCapacity(grain) + 1. / poreCapacity(other)));
                transfer(grain, true, j, std::min(equalize, grain.retained - keep));
            });
        }
        sandIndexDirty = true;
    }
    uint8_t sandShade(int x, int y) const {
        const Vec pos = domain.position(x, y);
        const int k = domain.index(pos);
        const auto &cell = sandCells[k];
        if (cell.capacity && domain.rockFill(k) == 0 && domain.occupiedFraction(k) == 0)
            return uint8_t(std::lround(255. * cell.retained / cell.capacity));
        // A coarse cell can straddle a one-pixel wall. Only a visible sample may
        // supply a wetness there, including around the edge of a rasterized grain.
        double best = 2., local = 0.;
        nearbyGrains(pos, [&](int i) {
            const Marker &p = points[1][i];
            const Vec gap = p.pos - pos;
            const double rr = multi::dot(gap, gap);
            if (rr < best && multi::visibleSegment(domain, pos, p.pos)) {
                best = rr;
                local = saturation(p);
            }
        });
        return uint8_t(std::lround(255 * local));
    }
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
    static Vec frictionLimited(Vec shear, double pressure, double cohesion) {
        const double magnitude = std::hypot(shear.x, shear.y), limit = sandFriction * pressure + cohesion;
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
        const double sat = saturation(p);
        const double cohesion = .8 * sat * (1.25 - sat);
        const Vec stored = frictionLimited(rotated + strainRate * (shearModulus * dt), pressure, cohesion);
        p.deviator = stored.x;
        p.shear = stored.y;
        // Contact is compressive. Liquid bridges add bounded shear strength to
        // the friction cone, including while external pressure is unloading.
        const double contactPressure = std::max(0., pressure - sandBulkDamping * dilation);
        const Vec contact = frictionLimited(stored + strainRate * sandShearDamping, contactPressure, cohesion);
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
            basis(p.pos, [&](int k, double w, Vec) { nodes[k].packing += w * (p.retained ? p.pixels / domain.area : p.mass / rho(1)); });
        for (int phase = 0; phase < 2; ++phase)
            for (auto &p : points[phase]) {
                double packing = 0.;
                if (phase)
                    basis(p.pos, [&](int k, double w, Vec) { packing += w * nodes[k].packing; });
                // Below the granular contact threshold the sand is in free flight;
                // it must not carry an elastic arch across a dilute falling stream.
                if (phase && packing < .5) {
                    p.thermal += elastic(p, phase);
                    p.restVolume = p.retained ? p.pixels / domain.area : p.mass / rho(1);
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
    // Quasistatic plane-strain indentation of the upper granular layer.
    // The settlement profile (1-2u²) exp(-u²) integrates to zero across the
    // sole and shoulders: material spreads outwards to form lateral ridges.
    void indent(int first, int end, int y, double pressure, int direction) {
        const double centre = (first + .5 * (end - first)) / domain.dx;
        const double width = (end - first) / domain.dx;
        const double radius = std::max(.85, .5 * width);
        const double depth = std::max(1., std::min(3., radius));
        const double head = std::min(1., width / (2 * radius)) * pressure * domain.ny;
        const int west = domain.pixelX(centre - 2.5 * radius), east = domain.pixelX(centre + 2.5 * radius);
        const int up = std::max(0, y - int(std::ceil(domain.dy)));
        const int bottom = std::min(domain.height-1, y + int(std::ceil(3. * depth * domain.dy)));
        const multi::SandContact contact(west, up, east+1, bottom+1, first, end, y,
            [&](int x, int row) { return raster.material[row * domain.width + x]; });
        for (size_t i = 0; i < points[1].size(); ++i) {
            Marker &p = points[1][i];
            const double u = (p.pos.x - centre) / radius, z = p.pos.y - (y + .5) / domain.dy;
            if (std::abs(u) > 2.5 || z < -1. || z > 3. * depth) continue;
            const int foot = std::clamp(domain.pixelX(p.pos.x), first, end - 1);
            if (!contact.contains(domain.pixelX(p.pos.x), domain.pixelY(p.pos.y))) continue;
            if (!multi::visibleSegment(domain, domain.position(foot, y), p.pos)) continue;
            const double strength = 1. + .6 * saturation(p);
            const double target = std::min(3., 1.25 * std::log1p(head / strength)) *
                                  std::exp(-u*u - std::max(0., z) / depth);
            // Plastic hardening travels with each material point. Repeating an
            // unchanged static pressure can only approach its finite yield depth.
            const double increment = std::min(.75, .65 * (target - compaction[i]));
            if (increment <= 1.e-6) continue;
            Vec displacement{increment * (u * std::min(1.5, radius / depth) + .12 * direction),
                             increment * (1. - 2. * u * u)};
            const Vec initial = p.pos;
            multi::advect(domain, p.pos, displacement, 1.);
            const Vec actual = p.pos - initial;
            const double distance = multi::norm(actual);
            if (distance == 0.) continue;
            compaction[i] += increment;
            // External work lifts the ridges and overcomes granular friction.
            // A descending point releases its gravitational energy as heat.
            const double potential = -p.mass * gravity * actual.y;
            const double friction = p.mass * gravity * sandFriction * strength * distance;
            const double work = std::max(0., potential) + friction;
            const double heat = work - potential;
            p.thermal += heat;
            loadEnergy.external_work += work;
            loadEnergy.potential += potential;
            loadEnergy.thermal += heat;
        }
    }

  public:
    World(const SbxScene &s, const int *)
        : domain(s, 72, 42), nodes(domain.nx * domain.ny), previousPressure(nodes.size()),
          neighbors(nodes.size()), solidNode(nodes.size()), raster(domain, s), wetting((s.interactions & SBX_ABSORPTION) != 0),
          footprints((s.interactions & SBX_EMPREINTES) != 0) {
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
        sandIndexDirty = true;
        dirty = true;
    }
    void wake(SbxContactEau c) {
        const multi::Wake wake(domain, c);
        for (auto &p : points[0])
            p.velocity += wake.delta(p.pos, p.velocity);
        // Marker thermal energy is independent of externally supplied kinetic work.
    }
    SbxEnergieAppui sandLoadEnergy() const { return loadEnergy; }
    int loadSand(const SbxAppuiSable *loads, int count) {
        if (!footprints || !loads || count <= 0 || points[1].empty()) return 0;
        refresh();
        compaction.resize(points[1].size());
        int accepted = 0;
        for (int i = 0; i < count; ++i) {
            const auto &l = loads[i];
            if (l.x0 < 0 || l.x1 > domain.width || l.x0 >= l.x1 || l.y < 0 || l.y >= domain.height ||
                !std::isfinite(l.pression) || l.pression <= 0 || l.sens < -1 || l.sens > 1) continue;
            bool supported = false;
            auto carries = [&](int x) {
                const int k = l.y * domain.width + x;
                const int above = l.y ? raster.material[k - domain.width] : SBX_AIR;
                return raster.material[k] == SBX_SABLE &&
                       (above == SBX_AIR || above == SBX_EAU || above == SBX_CORPS);
            };
            for (int x = l.x0; x < l.x1;) {
                if (!carries(x)) { ++x; continue; }
                const int first = x++;
                while (x < l.x1 && carries(x)) ++x;
                indent(first, x, l.y, l.pression, l.sens);
                supported = true;
            }
            accepted += supported;
        }
        if (accepted) { dirty = true; sandIndexDirty = true; }
        return accepted;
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
        if (wetting) soak();
        dirty = true;
    }
    SbxPixel pixel(int x, int y) const {
        refresh();
        auto p = raster.inspect(domain, x, y);
        if (wetting && p.materiau == SBX_SABLE) {
            indexSand();
            p.saturation = sandShade(x, y);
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
        if (mat == SBX_SABLE) sandIndexDirty = true;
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
    SbxEauSable waterStorage() const {
        SbxEauSable state{};
        for (const auto &p : points[0]) state.libre += std::llround(p.pixels * multi::quantum);
        for (const auto &p : points[1]) state.retenue += p.retained;
        return state;
    }
    SbxEnergieMouillage wettingEnergy() const { return exchanges; }
    void readSaturation(uint8_t *out) const {
        if (!wetting) {
            std::fill_n(out, domain.rock.size(), 0);
            return;
        }
        refresh();
        indexSand();
        for (int y = 0; y < domain.height; ++y)
            for (int x = 0; x < domain.width; ++x) {
                const size_t i = size_t(y) * domain.width + x;
                out[i] = raster.material[i] == SBX_SABLE ? sandShade(x, y) : 0;
            }
    }
    multi::Budget budget() const {
        multi::Budget b;
        double surface = 0.;
        for (int f = 0; f < 2; ++f)
            for (const auto &p : points[f]) {
                (f ? b.sand : b.water) += std::llround(p.pixels * multi::quantum);
                if (p.retained) {
                    b.water += p.retained;
                    surface += wettingEnergy(p.retained, poreCapacity(p));
                }
                b.kinetic += .5 * p.mass * multi::dot(p.velocity, p.velocity);
                b.potential += p.mass * gravity * (domain.ny - p.pos.y);
                b.elastic += elastic(p, f);
                b.thermal += p.thermal;
            }
        b.energy = b.thermal + b.kinetic + b.potential + b.elastic + surface;
        return b;
    }
};
} // namespace mpm
