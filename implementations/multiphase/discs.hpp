#pragma once
#include "domain.hpp"

namespace multi {
struct Disc {
    Vec pos, velocity;
    double radius, mass, spin, energy;
    int64_t pixels;
};

// Two-dimensional DEM with rotational inertia, Coulomb friction and restitution.
// Energy is extensive. Work lost at an inelastic contact stays as sensible heat.
class Discs {
    const Domain &d;
    double gravity, maxRadius = 0;
    std::vector<std::vector<int>> bins;

    void contact(Disc &a, Disc *b, Vec normal, double overlap) {
        const double invA = 1 / a.mass, invB = b ? 1 / b->mass : 0.;
        const Vec tangent{-normal.y, normal.x};
        const Vec delta = a.velocity - (b ? b->velocity : Vec{});
        const double vn = dot(delta, normal);
        const double vt = dot(delta, tangent) - a.spin * a.radius - (b ? b->spin * b->radius : 0.);
        const double normalImpulse = std::max(0., -1.08 * vn) / (invA + invB);
        const double friction =
            std::clamp(-vt / (3 * (invA + invB)), -.55 * normalImpulse, .55 * normalImpulse);
        const Vec impulse = normal * normalImpulse + tangent * friction;
        a.velocity += impulse * invA;
        a.spin -= 2 * friction * invA / a.radius;
        if (b) {
            b->velocity -= impulse * invB;
            b->spin -= 2 * friction * invB / b->radius;
            const double work = dot(impulse, (a.velocity + b->velocity) * .5);
            a.energy += work;
            b->energy -= work;
        }
        const Vec correction = normal * (.68 * std::max(0., overlap - .002) / (invA + invB));
        a.pos += correction * invA;
        if (b)
            b->pos -= correction * invB;
    }

    void walls(Disc &a) {
        const double r = a.radius;
        if (a.pos.x < r)
            contact(a, nullptr, {1, 0}, r - a.pos.x);
        if (a.pos.x > d.nx - r)
            contact(a, nullptr, {-1, 0}, a.pos.x + r - d.nx);
        if (a.pos.y < r)
            contact(a, nullptr, {0, 1}, r - a.pos.y);
        if (a.pos.y > d.ny - r)
            contact(a, nullptr, {0, -1}, a.pos.y + r - d.ny);
        d.cellsNear(a.pos, r, [&](int k) {
            if (d.rockFill(k) < .15)
                return;
            const Vec c = d.centre(k);
            const Vec q{std::clamp(a.pos.x, c.x - .5, c.x + .5), std::clamp(a.pos.y, c.y - .5, c.y + .5)};
            Vec n = a.pos - q;
            const double length = norm(n);
            if (length >= r)
                return;
            if (length > 1e-8)
                n = n / length;
            else if (std::abs(a.pos.x - c.x) > std::abs(a.pos.y - c.y))
                n = {a.pos.x >= c.x ? 1. : -1., 0};
            else
                n = {0, a.pos.y >= c.y ? 1. : -1.};
            contact(a, nullptr, n, r - length);
        });
    }

  public:
    std::vector<Disc> grains;
    Discs(const Domain &domain, double g, int group) : d(domain), gravity(g), bins(d.nx * d.ny) {
        for (int y = 0; y < d.ny; y += group)
            for (int x = 0; x < d.nx; x += group) {
                int64_t count = 0;
                Vec pos{};
                double temp = 0;
                for (int j = y; j < std::min(y + group, d.ny); ++j)
                    for (int i = x; i < std::min(x + group, d.nx); ++i) {
                        const auto &c = d.initial[j * d.nx + i];
                        count += c.count[SBX_SABLE];
                        pos += c.centre[SBX_SABLE];
                        temp += c.temperature[SBX_SABLE];
                    }
                if (count)
                    add(pos / double(count), count, temp / count);
            }
    }
    void add(Vec p, int64_t count, double temp) {
        const double vol = count / d.area, m = 2.65 * vol;
        const double r = std::sqrt(vol / pi);
        grains.push_back({p, {}, r, m, 0, m * (temp + gravity * (d.ny - p.y)), count});
        maxRadius = std::max(r, maxRadius);
        insert(int(grains.size()) - 1);
    }
    void insert(int i) {
        const Disc &a = grains[i];
        d.cellsNear(a.pos, a.radius, [&](int k) { bins[k].push_back(i); });
    }
    void rebuild() {
        for (auto &bin : bins)
            bin.clear();
        for (size_t i = 0; i < grains.size(); ++i)
            insert(int(i));
    }
    const Disc *at(Vec p) const {
        for (int i : bins[d.index(p)]) {
            const Disc &a = grains[i];
            const Vec delta = p - a.pos;
            if (dot(delta, delta) <= a.radius * a.radius)
                return &a;
        }
        return nullptr;
    }
    void advance(double dt) {
        for (auto &a : grains) {
            a.pos += a.velocity * dt + Vec{0, .5 * gravity * dt * dt};
            a.velocity.y += gravity * dt;
        }
        for (int it = 0; it < 2; ++it) {
            rebuild();
            for (size_t i = 0; i < grains.size(); ++i) {
                auto &a = grains[i];
                d.cellsNear(a.pos, a.radius + maxRadius, [&](int k) {
                    for (int j : bins[k]) {
                        if (j >= int(i))
                            continue;
                        auto &b = grains[j];
                        if (d.index(b.pos) != k)
                            continue;
                        const Vec delta = a.pos - b.pos;
                        const double sq = dot(delta, delta), r = a.radius + b.radius;
                        if (sq >= r * r)
                            continue;
                        const double length = std::sqrt(sq);
                        contact(a, &b, length > 1e-9 ? delta / length : Vec{1, 0}, r - length);
                    }
                });
                walls(a);
            }
        }
        rebuild();
    }
    double temperature(const Disc &a) const {
        return a.energy / a.mass - gravity * (d.ny - a.pos.y) - .5 * dot(a.velocity, a.velocity) -
               .25 * a.radius * a.radius * a.spin * a.spin;
    }
    void tally(Budget &b) const {
        for (const auto &a : grains) {
            b.sand += a.pixels * quantum;
            b.energy += a.energy;
        }
    }
};
} // namespace multi
