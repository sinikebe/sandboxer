#pragma once
#include "domain.hpp"

namespace multi {
// Relax nearby water toward the moving foot. The kernel is expressed in
// native cells, with one cell of support even for a sub-cell contact.
struct Wake {
    Vec centre;
    double rx, ry;
    int direction;
    Wake(const Domain &d, SbxContactEau c)
        : centre(d.position(c.x, c.y)), rx(std::max(1., c.rayon / d.dx)),
          ry(std::max(1., c.rayon / d.dy)), direction(c.sens) {}
    Vec delta(Vec position, Vec velocity) const {
        const double x = (position.x - centre.x) / rx, y = (position.y - centre.y) / ry;
        const double weight = std::max(0., 1. - x * x - y * y);
        const double impulse = .32 * weight * std::clamp(.65 - direction * velocity.x, 0., 1.);
        return {direction * impulse, -.35 * impulse};
    }
    static double work(Vec velocity, Vec delta, double mass) {
        return mass * dot(delta, velocity + delta * .5);
    }
};
} // namespace multi
