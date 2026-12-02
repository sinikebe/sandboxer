#pragma once
#include "../multiphase/points.hpp"
#include <array>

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
struct Marker : multi::Point {
    Matrix affine{}, stress{};
    double restVolume = 0, logVolume = 0, deviator = 0, shear = 0;
};
struct PhaseNode {
    double mass = 0, volume = 0, work = 0;
    Vec velocity{}, force{};
};
struct Node {
    std::array<PhaseNode, 2> phase{};
    double porePressure = 0, rhs = 0, nextPressure = 0, packing = 0;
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
    std::array<std::vector<Marker>, 2> points;
    std::vector<Node> nodes;
    std::vector<double> previousPressure;
    mutable std::array<std::vector<multi::Sample>, 2> image;
    struct VisiblePoint {
        Vec pos;
        double radius2, temperature;
        int phase;
    };
    mutable std::vector<std::vector<VisiblePoint>> dilute;
    mutable bool dirty = true;
    static double rho(int phase) { return phase ? 2.65 : 1.; }
    static double volume(const Marker &p) { return p.restVolume * std::exp(p.logVolume); }
    void addPoint(int phase, multi::Point base) {
        Marker p{};
        static_cast<multi::Point &>(p) = base;
        p.restVolume = p.mass / rho(phase);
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
            auto material = [&](int y) { return s.materiaux[size_t(y) * domain.width + x]; };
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
                p->energy += elastic(*p, 1);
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
            p.stress = {2 * waterViscosity * a.xx, shear, shear, 2 * waterViscosity * a.yy};
            return;
        }
        const double dilation = a.xx + a.yy;
        const Vec strainRate{a.xx - a.yy, a.xy + a.yx};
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
    void projectLiquid() {
        // Mixed velocity-pressure MPM: pressure is a grid unknown and water
        // points retain their reference volume. The surface is at ambient pressure.
        auto neighbor = [&](int k, int d) {
            static const Vec offset[] = {{-1, 0}, {1, 0}, {0, -1}, {0, 1}};
            int j = domain.index(domain.centre(k) + offset[d]);
            return j == k || domain.rockFill(j) >= .2 ? -1 : j;
        };
        for (auto &n : nodes) {
            const double porosity = std::clamp(1. - n.phase[1].volume, .12, 1.);
            const double saturation = multi::unit(n.phase[0].mass / porosity);
            n.mixture = (n.phase[0].velocity * porosity + n.phase[1].velocity * (1 - porosity)) * saturation;
            n.porePressure = previousPressure[size_t(&n - nodes.data())];
        }
        for (int k = 0; k < int(nodes.size()); ++k) {
            auto &n = nodes[k];
            const double voidVolume = std::max(.12, 1. - n.phase[1].volume);
            double div = 0;
            for (int d = 0; d < 4; ++d) {
                const int j = neighbor(k, d);
                if (j < 0)
                    continue;
                const Vec v = (n.mixture + nodes[j].mixture) * .5;
                div += (d % 2 ? 1. : -1.) * (d < 2 ? v.x : v.y);
            }
            n.rhs = -div / dt + .15 * std::max(0., n.phase[0].mass - voidVolume) / (dt * dt);
        }
        for (int it = 0; it < 16; ++it) {
            for (int k = 0; k < int(nodes.size()); ++k) {
                auto &n = nodes[k];
                const double eps = std::max(.12, 1. - n.phase[1].volume);
                n.nextPressure = 0;
                if (n.phase[0].mass < .55 * eps || domain.rockFill(k) >= .2)
                    continue;
                double sum = 0, a = 0;
                for (int d = 0; d < 4; ++d) {
                    const int j = neighbor(k, d);
                    if (j < 0)
                        continue;
                    const double w = std::min(eps, std::max(.12, 1. - nodes[j].phase[1].volume));
                    sum += w * nodes[j].porePressure;
                    a += w;
                }
                if (a > 0)
                    n.nextPressure = std::max(0., (sum + n.rhs) / a);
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
            const Vec pos = domain.centre(k);
            auto pressure = [&](Vec offset) {
                const int j = domain.index(pos + offset);
                return domain.rockFill(j) >= .2 ? n.porePressure : nodes[j].porePressure;
            };
            const Vec grad{.5 * (pressure({1, 0}) - pressure({-1, 0})),
                           .5 * (pressure({0, 1}) - pressure({0, -1}))};
            if (water.mass > 1e-10)
                water.velocity -= grad * dt;
            if (water.mass > 1e-10 && sand.mass > 1e-10) {
                const double reduced = water.mass * sand.mass / (water.mass + sand.mass);
                const double rate = 2.5 * multi::unit(water.volume + sand.volume);
                const Vec slip = water.velocity - sand.velocity;
                const Vec impulse = slip * (reduced * (-std::expm1(-rate * dt))) -
                                    grad * (dt * multi::unit(sand.volume) * multi::unit(water.volume));
                const double work = multi::dot(impulse, (water.velocity + sand.velocity) * .5);
                water.velocity -= impulse / water.mass;
                sand.velocity += impulse / sand.mass;
                water.work -= work;
                sand.work += work;
            }
            for (int phase = 0; phase < 2; ++phase) {
                auto &f = n.phase[phase];
                if (f.mass <= 1e-10)
                    continue;
                // Walls impose no penetration. A granular wall supports Coulomb friction.
                if (domain.rockFill(k) >= .2)
                    f.velocity = {};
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
                f.work += dt * multi::dot(f.force, f.velocity);
            }
        }
    }
    void gather() {
        for (int phase = 0; phase < 2; ++phase)
            for (auto &p : points[phase]) {
                Vec u{};
                Matrix gradient{};
                const double v = volume(p);
                basis(p.pos, [&](int k, double w, Vec grad) {
                    const auto &n = nodes[k].phase[phase];
                    if (n.mass <= 1e-10)
                        return;
                    u += n.velocity * w;
                    gradient.outer(n.velocity, grad);
                    // Distribute nodal work and debit the stress work of its actual contributors.
                    p.energy += n.work * (w * p.mass / n.mass) +
                                dt * v * multi::dot(p.stress.apply(grad), n.velocity);
                });
                p.affine = gradient;
                p.velocity = u;
                multi::advect(domain, p.pos, p.velocity, dt);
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
            for (auto &n : nodes)
                n.porePressure = std::max(0., n.porePressure - std::max(.12, 1 - n.phase[1].volume));
            for (auto &p : points[0]) {
                Vec shift{};
                basis(p.pos, [&](int k, double, Vec grad) { shift -= grad * (.32 * nodes[k].porePressure); });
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
    void refresh() const {
        if (!dirty)
            return;
        for (int phase = 0; phase < 2; ++phase) {
            auto &field = image[phase];
            std::fill(field.begin(), field.end(), multi::Sample{});
            for (const auto &p : points[phase]) {
                const double vol = volume(p);
                const double t = (p.energy - elastic(p, phase)) / p.mass - gravity * (domain.ny - p.pos.y) -
                                 .5 * multi::dot(p.velocity, p.velocity);
                basis(p.pos, [&](int k, double w, Vec) {
                    field[k].volume += w * vol;
                    field[k].thermal += w * vol * t;
                });
            }
        }
        for (auto &bin : dilute)
            bin.clear();
        // A continuum isosurface cannot display a lone drop or a dilute grain.
        // Rasterise these actual quadrature packets at their material area.
        for (int f = 0; f < 2; ++f)
            for (const auto &p : points[f]) {
                if (image[f][domain.index(p.pos)].volume >= .65)
                    continue;
                const double radius = std::sqrt(volume(p) / multi::pi);
                const VisiblePoint dot{p.pos, radius * radius,
                                       (p.energy - elastic(p, f)) / p.mass - gravity * (domain.ny - p.pos.y) -
                                           .5 * multi::dot(p.velocity, p.velocity),
                                       f};
                domain.cellsNear(p.pos, radius, [&](int k) { dilute[k].push_back(dot); });
            }
        dirty = false;
    }

  public:
    World(const SbxScene &s, const int *)
        : domain(s, 72, 42), nodes(domain.nx * domain.ny), previousPressure(nodes.size()),
          dilute(nodes.size()) {
        for (int phase = 0; phase < 2; ++phase) {
            image[phase].resize(nodes.size());
            for (const auto &p :
                 multi::stratified(domain, s, phase ? SBX_SABLE : SBX_EAU, rho(phase), gravity))
                addPoint(phase, p);
        }
        preloadBed(s);
    }
    void step() {
        for (int sub = 0; sub < 4; ++sub) {
            scatter();
            projectLiquid();
            gridUpdate();
            gather();
            relaxLiquid();
        }
        dirty = true;
    }
    SbxPixel pixel(int x, int y) const {
        if (domain.rock[size_t(y) * domain.width + x])
            return {SBX_ROCHE, 0, 0, 0};
        refresh();
        const Vec p = domain.position(x, y);
        for (const auto &packet : dilute[domain.index(p)]) {
            const Vec delta = p - packet.pos;
            if (multi::dot(delta, delta) <= packet.radius2)
                return {uint8_t(packet.phase ? SBX_SABLE : SBX_EAU), 1,
                        int16_t(std::clamp(packet.temperature, -32768., 32767.)), 0};
        }
        multi::Sample s[2]{};
        basis(p, [&](int k, double w, Vec) {
            for (int f = 0; f < 2; ++f) {
                s[f].volume += w * image[f][k].volume;
                s[f].thermal += w * image[f][k].thermal;
            }
        });
        const int phase = s[1].volume >= s[0].volume ? 1 : 0;
        if (s[phase].volume < .4)
            return {SBX_AIR, 0, 0, 0};
        return {uint8_t(phase ? SBX_SABLE : SBX_EAU), 1,
                int16_t(std::clamp(s[phase].thermal / s[phase].volume, -32768., 32767.)), 0};
    }
    void draw(uint8_t *out) const {
        refresh();
        for (int y = 0; y < domain.height; ++y)
            for (int x = 0; x < domain.width; ++x)
                out[size_t(y) * domain.width + x] = pixel(x, y).materiau;
    }
    void add(int x, int y, int r, int mat) {
        if (mat != SBX_EAU && mat != SBX_SABLE)
            return;
        int n = 0;
        Vec pos{};
        domain.pixelsInDisc(x, y, r, [&](int i, int j, Vec p) {
            if (pixel(i, j).materiau == SBX_AIR) {
                ++n;
                pos += p;
            }
        });
        if (n) {
            const int phase = mat == SBX_SABLE;
            addPoint(phase, multi::point(domain, pos / n, n, rho(phase), phase ? 220 : 180, gravity));
            dirty = true;
        }
    }
    // Sample the material points independently of the rendered sand surface.
    template <class F> void visitSand(F sample) const {
        for (const auto &p : points[1])
            sample(p.pos, p.pixels);
    }
    multi::Budget budget() const {
        multi::Budget b;
        for (int f = 0; f < 2; ++f)
            for (const auto &p : points[f]) {
                (f ? b.sand : b.water) += p.pixels * multi::quantum;
                b.energy += p.energy;
            }
        return b;
    }
};
} // namespace mpm
