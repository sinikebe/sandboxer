#pragma once
#include "domain.hpp"

namespace multi {
// Four cell-centred shape functions. Boundary weights fold onto the final node;
// the weights sum to one even at a closed wall.
template <class F> void cic(const Domain &d, Vec p, F apply) {
    const int x = int(std::floor(p.x - .5)), y = int(std::floor(p.y - .5));
    const double fx = p.x - .5 - x, fy = p.y - .5 - y;
    for (int j = 0; j <= 1; ++j)
        for (int i = 0; i <= 1; ++i) {
            const double a = i ? fx : 1 - fx, b = j ? fy : 1 - fy;
            const int k = std::clamp(x + i, 0, d.nx - 1) + d.nx * std::clamp(y + j, 0, d.ny - 1);
            apply(k, a * b, Vec{(i ? 1. : -1.) * b, (j ? 1. : -1.) * a});
        }
}
inline void advect(const Domain &d, Vec &p, Vec &velocity, double dt) {
    const Vec trial = p + velocity * dt;
    auto clear = [&](Vec q) {
        return q.x >= .025 && q.y >= .025 && q.x <= d.nx - .025 && q.y <= d.ny - .025 &&
               d.rockFill(d.index(q)) < .2;
    };
    if (clear({trial.x, p.y}))
        p.x = trial.x;
    else
        velocity.x = 0;
    if (clear({p.x, trial.y}))
        p.y = trial.y;
    else
        velocity.y = 0;
}
struct Point {
    Vec pos, velocity;
    int64_t pixels;
    double mass, energy;
};
inline Point point(const Domain &d, Vec p, int64_t pixels, double density, double temperature,
                   double gravity) {
    const double m = pixels * density / d.area;
    return {p, {}, pixels, m, m * (temperature + gravity * (d.ny - p.y))};
}
// Four stratified samples per full fluid cell; partial cells retain the true
// mass, centroid and sensible heat of their source pixels.
inline std::vector<Point> stratified(const Domain &d, const SbxScene &s, int material, double rho, double g) {
    struct Batch {
        int count = 0;
        Vec sum{};
        double temp = 0;
    };
    std::vector<Batch> batches(4 * d.nx * d.ny);
    for (int y = 0; y < d.height; ++y)
        for (int x = 0; x < d.width; ++x) {
            const int i = y * d.width + x;
            if (s.materiaux[i] != material)
                continue;
            const Vec p = d.position(x, y);
            const int bx = std::min(2 * d.nx - 1, int(p.x * 2)), by = std::min(2 * d.ny - 1, int(p.y * 2));
            auto &b = batches[by * 2 * d.nx + bx];
            ++b.count;
            b.sum += p;
            b.temp += s.temperature ? s.temperature[i] : 200;
        }
    std::vector<Point> out;
    for (const auto &b : batches)
        if (b.count)
            out.push_back(point(d, b.sum / b.count, b.count, rho, b.temp / b.count, g));
    return out;
}
inline int16_t temperature(const Domain &d, const Point &p, double gravity) {
    const double t = p.energy / p.mass - gravity * (d.ny - p.pos.y) - .5 * dot(p.velocity, p.velocity);
    return int16_t(std::clamp(t, -32768., 32767.));
}
struct Sample {
    double volume = 0, thermal = 0;
};
template <class Points>
void sample(const Domain &d, const Points &particles, double gravity, std::vector<Sample> &out) {
    std::fill(out.begin(), out.end(), Sample{});
    for (const auto &p : particles) {
        const auto t = temperature(d, p, gravity);
        cic(d, p.pos, [&](int k, double w, Vec) {
            const double v = w * p.pixels / d.area;
            out[k].volume += v;
            out[k].thermal += v * t;
        });
    }
}
} // namespace multi
