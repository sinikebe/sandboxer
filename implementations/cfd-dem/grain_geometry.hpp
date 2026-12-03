#pragma once
#include "../multiphase/rigid_grains.hpp"
#include <array>

namespace cfd {
using multi::Vec;
inline Vec vector(b2Vec2 v) { return {v.x, v.y}; }
inline b2Vec2 vector(Vec v) { return {float(v.x), float(v.y)}; }

// Clip a convex DEM grain against the four faces of a fluid control volume.
// The actual intersection keeps a packed bed full, including its shore.
struct Polygon {
    std::array<Vec, b2_maxPolygonVertices + 4> v{};
    int count = 0;
    explicit Polygon(const b2Fixture &fixture) {
        const auto &shape = *static_cast<const b2PolygonShape *>(fixture.GetShape());
        count = shape.m_count;
        for (int i = 0; i < count; ++i)
            v[i] = vector(fixture.GetBody()->GetWorldPoint(shape.m_vertices[i]));
    }
    void clip(int axis, double edge, int sign) {
        if (!count)
            return;
        auto distance = [&](Vec p) { return sign * ((axis ? p.y : p.x) - edge); };
        std::array<Vec, b2_maxPolygonVertices + 4> out;
        int n = 0;
        Vec prev = v[count - 1];
        double d0 = distance(prev);
        for (int i = 0; i < count; ++i) {
            Vec p = v[i];
            const double d1 = distance(p);
            if ((d0 < 0 && d1 > 0) || (d0 > 0 && d1 < 0))
                out[n++] = prev + (p - prev) * (d0 / (d0 - d1));
            if (d1 >= 0)
                out[n++] = p;
            prev = p;
            d0 = d1;
        }
        count = n;
        std::copy_n(out.begin(), n, v.begin());
    }
    double area() const {
        double twice = 0;
        for (int j = 1; j + 1 < count; ++j) {
            const Vec a = v[j] - v[0], b = v[j + 1] - v[0];
            twice += a.x * b.y - a.y * b.x;
        }
        return .5 * twice;
    }
};
} // namespace cfd
