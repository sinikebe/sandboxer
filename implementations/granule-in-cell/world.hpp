#pragma once
#include "../multiphase/discs.hpp"
#include "../multiphase/points.hpp"

namespace gic {
using multi::Vec;
struct Node {
    double water = 0, grainVolume = 0, porosity = 1, pressure = 0, rhs = 0, work = 0;
    Vec fluid{}, solid{}, mixed{};
};
class World {
    static constexpr double gravity = .035, dt = .22;

  public:
    multi::Domain domain;

  private:
    multi::Discs grains;
    std::vector<multi::Point> liquid;
    std::vector<Node> nodes;
    std::vector<double> scratch;
    mutable std::vector<multi::Sample> image;
    mutable std::vector<double> voidVolume;
    mutable bool dirty = true;
    void scatter() {
        std::fill(nodes.begin(), nodes.end(), Node{});
        for (const auto &p : liquid)
            multi::cic(domain, p.pos, [&](int k, double w, Vec) {
                nodes[k].water += w * p.mass;
                nodes[k].fluid += p.velocity * (w * p.mass);
            });
        for (const auto &a : grains.grains)
            multi::cic(domain, a.pos, [&](int k, double w, Vec) {
                const double vol = w * a.pixels / domain.area;
                nodes[k].grainVolume += vol;
                nodes[k].solid += a.velocity * vol;
            });
        for (auto &n : nodes) {
            n.porosity = std::clamp(1. - n.grainVolume, .12, 1.);
            if (n.water > 1e-10) {
                n.fluid = n.fluid / n.water;
                n.fluid.y += gravity * dt;
            }
            if (n.grainVolume > 0)
                n.solid = n.solid / n.grainVolume;
            n.mixed = n.fluid * n.porosity + n.solid * (1 - n.porosity);
        }
    }
    int adjacent(int k, int dir) const {
        const int x = k % domain.nx;
        if (dir == 0)
            return x > 0 ? k - 1 : -1;
        if (dir == 1)
            return x + 1 < domain.nx ? k + 1 : -1;
        if (dir == 2)
            return k >= domain.nx ? k - domain.nx : -1;
        return k + domain.nx < int(nodes.size()) ? k + domain.nx : -1;
    }
    bool wall(int k) const { return k < 0 || domain.rockFill(k) >= .2; }
    static double component(Vec v, int dir) { return dir < 2 ? v.x : v.y; }
    double weight(int k, int j) const { return std::min(nodes[k].porosity, nodes[j].porosity); }
    void project() {
        // Variable-porosity pressure projection; dry neighbours impose ambient
        // pressure, impermeable faces have zero normal discharge.
        for (int k = 0; k < int(nodes.size()); ++k) {
            auto &n = nodes[k];
            if (wall(k) || n.water < 1e-8)
                continue;
            double divergence = 0;
            for (int dir = 0; dir < 4; ++dir) {
                const int j = adjacent(k, dir);
                if (wall(j))
                    continue;
                divergence += (dir % 2 ? 1. : -1.) * .5 * component(n.mixed + nodes[j].mixed, dir);
            }
            n.rhs = -divergence / dt + .16 * std::max(0., n.water - n.porosity) / (dt * dt);
        }
        for (int it = 0; it < 14; ++it) {
            for (int k = 0; k < int(nodes.size()); ++k) {
                const auto &n = nodes[k];
                if (wall(k) || n.water < n.porosity * .55) {
                    scratch[k] = 0;
                    continue;
                }
                double diagonal = 0, sum = 0;
                for (int dir = 0; dir < 4; ++dir) {
                    const int j = adjacent(k, dir);
                    if (wall(j))
                        continue;
                    const double a = weight(k, j);
                    diagonal += a;
                    sum += a * nodes[j].pressure;
                }
                scratch[k] = diagonal ? std::max(0., (sum + n.rhs) / diagonal) : 0.;
            }
            for (size_t k = 0; k < nodes.size(); ++k)
                nodes[k].pressure = scratch[k];
        }
        // Face pressure work has exactly one source and one recipient.
        for (int k = 0; k < int(nodes.size()); ++k)
            for (int dir : {1, 3}) {
                const int j = adjacent(k, dir);
                if (wall(k) || wall(j) || nodes[k].water < 1e-8 || nodes[j].water < 1e-8)
                    continue;
                const double work = dt * .25 * (nodes[k].pressure + nodes[j].pressure) *
                                    component(nodes[k].mixed + nodes[j].mixed, dir) * weight(k, j);
                nodes[k].work -= work;
                nodes[j].work += work;
            }
        for (int k = 0; k < int(nodes.size()); ++k)
            if (nodes[k].water > 1e-8)
                nodes[k].fluid -= gradient(k) * dt;
    }
    Vec gradient(int k) const {
        auto pressure = [&](int dir) {
            const int j = adjacent(k, dir);
            return wall(j) ? nodes[k].pressure : nodes[j].pressure;
        };
        return {.5 * (pressure(1) - pressure(0)), .5 * (pressure(3) - pressure(2))};
    }
    void exchange() {
        for (auto &a : grains.grains) {
            multi::cic(domain, a.pos, [&](int k, double w, Vec) {
                Node &n = nodes[k];
                if (n.water < 1e-8 || w <= 0)
                    return;
                const double vol = w * a.pixels / domain.area;
                const double wet = multi::unit(n.water / n.porosity);
                const Vec slip = n.fluid - a.velocity;
                const double drag =
                    wet * vol * (.18 + multi::norm(slip)) / (std::max(.08, a.radius) * n.porosity);
                const Vec impulse = (slip * (dt * drag) - gradient(k) * (dt * vol * wet)) /
                                    (1 + dt * drag * (1 / a.mass + 1 / n.water));
                const double work = multi::dot(impulse, (n.fluid + a.velocity) * .5);
                a.velocity += impulse / a.mass;
                n.fluid -= impulse / n.water;
                a.energy += work;
                n.work -= work;
            });
        }
    }
    void refresh() const {
        if (dirty) {
            multi::sample(domain, liquid, gravity, image);
            std::fill(voidVolume.begin(), voidVolume.end(), 1.);
            for (const auto &a : grains.grains)
                multi::cic(domain, a.pos,
                           [&](int k, double w, Vec) { voidVolume[k] -= w * a.pixels / domain.area; });
            dirty = false;
        }
    }

  public:
    World(const SbxScene &s, const int *)
        : domain(s, 72, 42), grains(domain, gravity, 2), nodes(domain.nx * domain.ny), scratch(nodes.size()),
          image(nodes.size()), voidVolume(nodes.size()) {
        liquid = multi::stratified(domain, s, SBX_EAU, 1., gravity);
    }
    // A conservative particle shift limits PIC clustering. Only crowded
    // pores generate a correction; each marker keeps its mass and energy.
    void regularise() {
        for (int iteration = 0; iteration < 2; ++iteration) {
            std::fill(scratch.begin(), scratch.end(), 0.);
            for (const auto &p : liquid)
                multi::cic(domain, p.pos, [&](int k, double w, Vec) { scratch[k] += w * p.mass; });
            for (size_t k = 0; k < scratch.size(); ++k)
                scratch[k] = std::max(0., scratch[k] / nodes[k].porosity - 1.);
            for (auto &p : liquid) {
                Vec shift{};
                multi::cic(domain, p.pos,
                           [&](int k, double, Vec gradient) { shift -= gradient * (.22 * scratch[k]); });
                const double len = multi::norm(shift);
                if (len > .16)
                    shift = shift * (.16 / len);
                multi::advect(domain, p.pos, shift, 1.);
            }
        }
    }
    void step() {
        scatter();
        project();
        exchange();
        for (auto &p : liquid) {
            Vec u{};
            multi::cic(domain, p.pos, [&](int k, double w, Vec) {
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
        grains.advance(dt);
        dirty = true;
    }
    SbxPixel pixel(int x, int y) const {
        if (domain.rock[size_t(y) * domain.width + x])
            return {SBX_ROCHE, 0, 0, 0};
        const Vec p = domain.position(x, y);
        if (const auto *a = grains.at(p))
            return {SBX_SABLE, 1, int16_t(std::clamp(grains.temperature(*a), -32768., 32767.)), 0};
        refresh();
        double saturation = 0., heat = 0., volume = 0.;
        multi::cic(domain, p, [&](int k, double w, Vec) {
            saturation += w * multi::unit(image[k].volume / std::max(.12, voidVolume[k]));
            volume += w * image[k].volume;
            heat += w * image[k].thermal;
        });
        if (saturation >= .5 && volume > 0)
            return {SBX_EAU, 1, int16_t(std::clamp(heat / volume, -32768., 32767.)), 0};
        return {SBX_AIR, 0, 0, 0};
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
        if (!n)
            return;
        if (mat == SBX_SABLE)
            grains.add(pos / n, n, 220);
        else
            liquid.push_back(multi::point(domain, pos / n, n, 1., 180, gravity));
        dirty = true;
    }
    multi::Budget budget() const {
        multi::Budget b;
        for (const auto &p : liquid) {
            b.water += p.pixels * multi::quantum;
            b.energy += p.energy;
        }
        grains.tally(b);
        return b;
    }
};
} // namespace gic
