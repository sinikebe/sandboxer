#pragma once
#include "domain.hpp"
#include <new>

// The same callbacks power the launcher, inspector, brush, and both benchmarks.
namespace multi {
template <class World> struct Bridge {
    static void *create(const SbxScene *s, const int *settings) {
        if (!s || !s->materiaux || s->largeur < 1 || s->hauteur < 1)
            return nullptr;
        return new (std::nothrow) World(*s, settings);
    }
    static void destroy(void *w) { delete static_cast<World *>(w); }
    static void step(void *w, int n) {
        auto &a = *static_cast<World *>(w);
        for (int i = 0; i < n; ++i)
            a.step();
    }
    static void add(void *w, int x, int y, int r, int m) { static_cast<World *>(w)->add(x, y, r, m); }
    static void draw(void *w, uint8_t *out) { static_cast<World *>(w)->draw(out); }
    static int inspect(void *w, int x, int y, SbxPixel *p) {
        auto &a = *static_cast<World *>(w);
        if (!p || x < 0 || y < 0 || x >= a.domain.width || y >= a.domain.height)
            return 0;
        *p = a.pixel(x, y);
        return 1;
    }
    static int64_t water(void *w) { return static_cast<World *>(w)->budget().water; }
    static void stats(void *w, char *s, int n) {
        const auto b = static_cast<World *>(w)->budget();
        std::snprintf(s, n, "EAU %.2f  SABLE %.2f  E %.6g", double(b.water) / quantum,
                      double(b.sand) / quantum, b.energy);
    }
};
} // namespace multi
