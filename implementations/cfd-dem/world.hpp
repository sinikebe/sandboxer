#pragma once
#include "../multiphase/discs.hpp"

namespace cfd {
using multi::Vec;
struct Fluid {
    int64_t amount = 0;
    Vec momentum{};
    double energy = 0;
};

// Cell-centred, weakly compressible finite volumes. Liquid volume is advected
// at faces in integer quanta. Ambient air fixes the free-surface pressure.
class World {
    static constexpr double gravity = .035, dt = .15, bulk = 10.;

  public:
    multi::Domain domain;

  private:
    bool averaged;
    multi::Discs solid;
    // Cloud-in-cell volume average; fold boundary weights back into the domain.
    template <class F> void stencil(Vec pos, F f) const {
        const int x = int(std::floor(pos.x - .5)), y = int(std::floor(pos.y - .5));
        const double fx = pos.x - .5 - x, fy = pos.y - .5 - y;
        for (int j = 0; j <= 1; ++j)
            for (int i = 0; i <= 1; ++i) {
                const int k =
                    std::clamp(x + i, 0, domain.nx - 1) + domain.nx * std::clamp(y + j, 0, domain.ny - 1);
                f(k, (i ? fx : 1 - fx) * (j ? fy : 1 - fy));
            }
    }
    std::vector<Fluid> water, change;
    std::vector<double> open, pressure;
    std::vector<Vec> speed;
    double mass(int64_t v) const { return double(v) / (multi::quantum * domain.area); }
    double potential(double y) const { return gravity * (domain.ny - y); }
    void put(int k, int64_t count, double t) {
        water[k].amount += count * multi::quantum;
        water[k].energy += mass(count * multi::quantum) * (t + potential(domain.centre(k).y));
    }
    void geometry() {
        for (size_t k = 0; k < open.size(); ++k)
            open[k] = 1 - domain.rockFill(int(k));
        for (const auto &a : solid.grains) {
            if (averaged) {
                stencil(a.pos, [&](int k, double w) { open[k] -= w * a.pixels / domain.area; });
                continue;
            }
            // Integrate the circular obstacle with a one-cell diffuse boundary.
            // Normalize to its geometrical area, including sub-cell brush grains.
            double weight = 0;
            auto kernel = [&](int k) {
                return multi::unit(a.radius + .65 - multi::norm(domain.centre(k) - a.pos));
            };
            domain.cellsNear(a.pos, a.radius + .65, [&](int k) { weight += kernel(k); });
            if (weight < 1e-12) {
                open[domain.index(a.pos)] -= a.pixels / domain.area;
                continue;
            }
            const double scale = a.pixels / (domain.area * weight);
            domain.cellsNear(a.pos, a.radius + .65, [&](int k) { open[k] -= scale * kernel(k); });
        }
        for (size_t k = 0; k < open.size(); ++k) {
            open[k] = std::clamp(open[k], .035, 1.);
            const double m = mass(water[k].amount);
            pressure[k] = bulk * std::max(0., m / open[k] - 1.);
            speed[k] = m > 0 ? water[k].momentum / m : Vec{};
        }
    }
    void face(int i, int j, Vec normal) {
        if (domain.rockFill(i) > .85 || domain.rockFill(j) > .85)
            return;
        const double aperture = std::min(open[i], open[j]);
        const double u = .5 * multi::dot(speed[i] + speed[j], normal) + dt * (pressure[i] - pressure[j]);
        const int from = u >= 0 ? i : j;
        const int to = u >= 0 ? j : i;
        const auto &donor = water[from];
        if (donor.amount) {
            const double fraction = std::min(.23, dt * aperture * std::abs(u) / open[from]);
            const auto sent = int64_t(std::floor(donor.amount * fraction));
            const double n = double(sent) / donor.amount;
            change[from].amount -= sent;
            change[to].amount += sent;
            const Vec impulse = donor.momentum * n;
            change[from].momentum -= impulse;
            change[to].momentum += impulse;
            const double e = donor.energy * n;
            change[from].energy -= e;
            change[to].energy += e;
        }
        const double p = .5 * (pressure[i] + pressure[j]) * aperture;
        if (!water[i].amount || !water[j].amount)
            return;
        change[i].momentum -= normal * (p * dt);
        change[j].momentum += normal * (p * dt);
        change[i].energy -= p * u * dt;
        change[j].energy += p * u * dt;
    }
    void volumeDrag(multi::Disc &a) {
        const double diameter = 2 * a.radius, volume = a.pixels / domain.area;
        stencil(a.pos, [&](int k, double weight) {
            const double m = mass(water[k].amount);
            if (m <= 1e-10 || weight <= 0)
                return;
            const double eps = std::max(.18, open[k]), wet = multi::unit(m / eps);
            const Vec relative = water[k].momentum / m - a.velocity;
            // Ergun packed-bed closure: viscous and inertial pressure losses.
            const double beta = weight * wet * volume *
                                (150 * .015 * (1 - eps) / (eps * diameter * diameter) +
                                 1.75 * multi::norm(relative) / (eps * diameter));
            const Vec c = domain.centre(k);
            const Vec grad{
                .5 * (pressure[domain.index(c + Vec{1, 0})] - pressure[domain.index(c - Vec{1, 0})]),
                .5 * (pressure[domain.index(c + Vec{0, 1})] - pressure[domain.index(c - Vec{0, 1})])};
            // Backward Euler for drag keeps stiff, small grains entrained.
            const Vec impulse = (relative * (dt * beta) - grad * (dt * weight * wet * volume)) /
                                (1 + dt * beta * (1 / a.mass + 1 / m));
            const double work = multi::dot(impulse, (water[k].momentum / m + a.velocity) * .5);
            a.velocity += impulse / a.mass;
            water[k].momentum -= impulse;
            a.energy += work;
            water[k].energy -= work;
        });
    }
    void couple(multi::Disc &a) {
        // Surface traction and a penalty on relative velocity at immersed markers.
        const int markers = std::max(8, int(std::ceil(2 * multi::pi * a.radius)));
        const double arc = 2 * multi::pi * a.radius / markers;
        for (int j = 0; j < markers; ++j) {
            const double angle = 2 * multi::pi * (j + .5) / markers;
            const Vec n{std::cos(angle), std::sin(angle)};
            const int k = domain.index(a.pos + n * (a.radius + .35));
            const double m = mass(water[k].amount);
            if (m <= 1e-10)
                continue;
            const Vec tangent{-n.y, n.x};
            const Vec relative = speed[k] - a.velocity - tangent * (a.spin * a.radius);
            const double wet = multi::unit(m / open[k]);
            Vec impulse = (relative * .45 - n * pressure[k]) * (dt * arc * wet);
            const double cap = .12 * std::min(m, a.mass) / markers;
            const double length = multi::norm(impulse);
            if (length > cap)
                impulse = impulse * (cap / length);
            const double work = multi::dot(impulse, (speed[k] + a.velocity) * .5);
            a.velocity += impulse / a.mass;
            a.spin += 2 * multi::dot(impulse, tangent) / (a.mass * a.radius);
            water[k].momentum -= impulse;
            a.energy += work;
            water[k].energy -= work;
        }
    }
    double fill(int k) const { return multi::unit(mass(water[k].amount) / open[k]); }

  public:
    World(const SbxScene &s, const int *settings)
        : domain(s, settings && settings[0] ? 48 : 112, settings && settings[0] ? 28 : 64),
          averaged(settings && settings[0]), solid(domain, gravity, averaged ? 1 : 4),
          water(domain.nx * domain.ny), change(water.size()), open(water.size()), pressure(water.size()),
          speed(water.size()) {
        for (size_t k = 0; k < water.size(); ++k) {
            const auto &c = domain.initial[k];
            if (c.count[SBX_EAU])
                put(int(k), c.count[SBX_EAU], c.temperature[SBX_EAU] / c.count[SBX_EAU]);
        }
        geometry();
    }
    void step() {
        geometry();
        for (auto &a : solid.grains) {
            if (averaged)
                volumeDrag(a);
            else
                couple(a);
        }
        std::fill(change.begin(), change.end(), Fluid{});
        for (int y = 0; y < domain.ny; ++y)
            for (int x = 0; x < domain.nx; ++x) {
                const int k = y * domain.nx + x;
                if (x + 1 < domain.nx)
                    face(k, k + 1, {1, 0});
                if (y + 1 < domain.ny)
                    face(k, k + domain.nx, {0, 1});
            }
        for (size_t k = 0; k < water.size(); ++k) {
            auto &w = water[k];
            const auto &v = change[k];
            w.amount += v.amount;
            w.energy += v.energy;
            w.momentum += v.momentum;
            const double m = mass(w.amount);
            if (m <= 0) {
                w.momentum = {};
                continue;
            }
            w.momentum.y += gravity * dt * m;
            const int x = int(k) % domain.nx, y = int(k) / domain.nx;
            if ((x == 0 && w.momentum.x < 0) || (x + 1 == domain.nx && w.momentum.x > 0))
                w.momentum.x = 0;
            if ((y == 0 && w.momentum.y < 0) || (y + 1 == domain.ny && w.momentum.y > 0))
                w.momentum.y = 0;
            // Velocity ceiling sets the advective CFL. Mechanical energy removed
            // by the limiter is retained in the cell's internal energy.
            const double vnorm = multi::norm(w.momentum);
            if (vnorm > 2 * m)
                w.momentum = w.momentum * (2 * m / vnorm);
        }
        solid.advance(dt);
    }
    SbxPixel pixel(int x, int y) const {
        if (domain.rock[size_t(y) * domain.width + x])
            return {SBX_ROCHE, 0, 0, 0};
        const Vec p = domain.position(x, y);
        if (const auto *a = solid.at(p))
            return {SBX_SABLE, 1, int16_t(std::clamp(solid.temperature(*a), -32768., 32767.)), 0};
        const int k = domain.index(p);
        if (p.y - std::floor(p.y) >= 1 - fill(k) && water[k].amount) {
            const double m = mass(water[k].amount);
            const Vec u = water[k].momentum / m;
            const double t = water[k].energy / m - potential(domain.centre(k).y) - .5 * multi::dot(u, u);
            return {SBX_EAU, 1, int16_t(std::clamp(t, -32768., 32767.)), 0};
        }
        return {SBX_AIR, 0, 0, 0};
    }
    void draw(uint8_t *out) const {
        for (int y = 0; y < domain.height; ++y)
            for (int x = 0; x < domain.width; ++x)
                out[size_t(y) * domain.width + x] = pixel(x, y).materiau;
    }
    void add(int x, int y, int r, int mat) {
        if (mat != SBX_EAU && mat != SBX_SABLE)
            return;
        int64_t n = 0;
        Vec sum{};
        std::vector<int> wetCells;
        domain.pixelsInDisc(x, y, r, [&](int i, int j, Vec p) {
            if (pixel(i, j).materiau != SBX_AIR)
                return;
            if (mat == SBX_EAU)
                wetCells.push_back(domain.index(p));
            else {
                ++n;
                sum += p;
            }
        });
        for (int k : wetCells)
            put(k, 1, 180);
        if (n)
            solid.add(sum / double(n), n, 220);
    }
    multi::Budget budget() const {
        multi::Budget b;
        for (const auto &w : water) {
            b.water += w.amount;
            b.energy += w.energy;
        }
        solid.tally(b);
        return b;
    }
};
} // namespace cfd
