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
    // Sweep each component to the first solid pixel, including obstacles thinner
    // than a grid cell. Contact removes only the normal velocity.
    auto slide = [&](double &position, double &speed, bool horizontal) {
        const double scale = horizontal ? d.dx : d.dy;
        const double end = (horizontal ? d.nx : d.ny) - .025;
        const double trial = position + speed * dt;
        double target = std::clamp(trial, .025, end);
        if (d.boundaries() && target != position) {
            auto pixel = [&](double value) {
                return horizontal ? d.pixelX(value) : d.pixelY(value);
            };
            const int start = pixel(position), finish = pixel(target);
            const int sign = target > position ? 1 : -1;
            const int fixed = horizontal ? d.pixelY(p.y) : d.pixelX(p.x);
            for (int k = start; k != finish;) {
                k += sign;
                if (horizontal ? d.solid(k, fixed) : d.solid(fixed, k)) {
                    const double face = double(sign > 0 ? k : k + 1);
                    target = (face - sign * 1e-7) / scale;
                    break;
                }
            }
        }
        if (target != trial)
            speed = 0;
        position = target;
    };
    slide(p.x, velocity.x, true);
    slide(p.y, velocity.y, false);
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
        int left = 0, right = 0, top = 0, bottom = 0;
        bool cut = false;
    };
    std::vector<Batch> batches(4 * d.nx * d.ny);
    auto accumulate = [&](Batch &b, int i) {
        const int x = i % d.width, y = i / d.width;
        if (!b.count) {
            b.left = b.right = x;
            b.top = y;
        }
        b.left = std::min(b.left, x);
        b.right = std::max(b.right, x);
        b.bottom = y;
        ++b.count;
        b.sum += d.position(x, y);
        b.temp += s.temperature ? s.temperature[i] : 200;
    };
    for (int y = 0; y < d.height; ++y)
        for (int x = 0; x < d.width; ++x) {
            const int i = y * d.width + x, m = s.materiaux[i];
            if (m != material && m != SBX_ROCHE)
                continue;
            const Vec p = d.position(x, y);
            const int bx = std::min(2 * d.nx - 1, int(p.x * 2)), by = std::min(2 * d.ny - 1, int(p.y * 2));
            auto &b = batches[by * 2 * d.nx + bx];
            if (m == SBX_ROCHE)
                b.cut = true;
            else
                accumulate(b, i);
        }
    std::vector<Point> out;
    std::vector<int> owner;
    std::vector<int> open;
    for (const auto &b : batches) {
        if (!b.count)
            continue;
        if (!b.cut) {
            out.push_back(point(d, b.sum / b.count, b.count, rho, b.temp / b.count, g));
            continue;
        }
        // A quadrature bin can contain both sides of a one-pixel wall. Seed
        // each connected material patch separately, always on its own side.
        if (owner.empty())
            owner.assign(d.rock.size(), -1);
        for (int y = b.top; y <= b.bottom; ++y)
            for (int x = b.left; x <= b.right; ++x) {
                const int start = y * d.width + x;
                if (owner[start] >= 0 || s.materiaux[start] != material)
                    continue;
                open.assign(1, start);
                owner[start] = start;
                Batch patch;
                for (size_t j = 0; j < open.size(); ++j) {
                    const int pixel = open[j];
                    accumulate(patch, pixel);
                    d.neighbors4(pixel, [&](int n) {
                        const int px = n % d.width, py = n / d.width;
                        if (px < b.left || px > b.right || py < b.top || py > b.bottom || owner[n] >= 0 ||
                            s.materiaux[n] != material)
                            return;
                        owner[n] = start;
                        open.push_back(n);
                    });
                }
                Vec pos = patch.sum / patch.count;
                if (owner[d.pixelY(pos.y) * d.width + d.pixelX(pos.x)] != start) {
                    auto distance = [&](int i) {
                        const Vec r = d.position(i % d.width, i / d.width) - pos;
                        return dot(r, r);
                    };
                    const int nearest = *std::min_element(
                        open.begin(), open.end(), [&](int a, int c) { return distance(a) < distance(c); });
                    pos = d.position(nearest % d.width, nearest / d.width);
                }
                out.push_back(point(d, pos, patch.count, rho, patch.temp / patch.count, g));
            }
    }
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
