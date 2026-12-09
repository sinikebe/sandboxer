#pragma once
#include "domain.hpp"

// The same callbacks power the launcher, inspector, brush, and both benchmarks.
namespace multi {
template <class World, bool (World::*CanOccupy)(bool) const = nullptr,
          int (World::*DisplacementMaterial)(int) const = nullptr> struct Bridge {
    static void *create(const SbxScene *s, const int *settings) {
        if (!s || !s->materiaux || s->largeur < 1 || s->hauteur < 1)
            return nullptr;
        try {
            return new World(*s, settings);
        } catch (...) {
            return nullptr;
        }
    }
    static void destroy(void *w) { delete static_cast<World *>(w); }
    static void step(void *w, int n) {
        auto &a = *static_cast<World *>(w);
        for (int i = 0; i < n; ++i)
            a.step();
    }
    static void add(void *w, int x, int y, int r, int m) {
        try {
            static_cast<World *>(w)->add(x, y, r, m);
        } catch (...) {
            std::fputs("Dépôt de matière interrompu par le moteur.\n", stderr);
        }
    }
    static void wake(void *w, const SbxContactEau *contacts, int n) {
        auto &world = *static_cast<World *>(w);
        for (int i = 0; i < n; ++i)
            world.wake(contacts[i]);
    }
    static int occupy(void *w, const SbxBande *spans, int n) {
        auto &world = *static_cast<World *>(w);
        auto &d = world.domain;
        auto validate = [&](bool projected) {
            if constexpr (CanOccupy != nullptr) return (world.*CanOccupy)(projected);
            return projected;
        };
        auto material = [&](int p) {
            if constexpr (DisplacementMaterial != nullptr) return (world.*DisplacementMaterial)(p);
            return int(world.pixel(p % d.width, p / d.width).materiau);
        };
        if (!d.occupy(spans, n, material, validate)) return 0;
        if (d.displacement.change) world.updateBodies();
        return 1;
    }
    static void draw(void *w, uint8_t *out) {
        auto &world = *static_cast<World *>(w);
        world.draw(out);
        for (int p : world.domain.displacement.volume.pixels())
            out[p] = SBX_CORPS;
    }
    static int inspect(void *w, int x, int y, SbxPixel *p) {
        auto &a = *static_cast<World *>(w);
        if (!p || x < 0 || y < 0 || x >= a.domain.width || y >= a.domain.height)
            return 0;
        *p = a.domain.body(y * a.domain.width + x) ? SbxPixel{SBX_CORPS,0,0,0} : a.pixel(x, y);
        return 1;
    }
    static int64_t water(void *w) { return static_cast<World *>(w)->budget().water; }
    static int64_t sand(void *w) { return static_cast<World *>(w)->budget().sand; }
    static int storage(void *w, SbxEauSable *out) {
        if (!out) return 0;
        *out = static_cast<World *>(w)->waterStorage();
        return 1;
    }
    static void saturation(void *w, uint8_t *out) {
        auto &world = *static_cast<World *>(w);
        world.readSaturation(out);
        for (int p : world.domain.displacement.volume.pixels()) out[p] = 0;
    }
    static int wettingEnergy(void *w, SbxEnergieMouillage *out) {
        if (!out) return 0;
        *out = static_cast<World *>(w)->wettingEnergy();
        return 1;
    }
    static int loadSand(void *w, const SbxAppuiSable *loads, int count) {
        return static_cast<World *>(w)->loadSand(loads, count);
    }
    static int sandLoadEnergy(void *w, SbxEnergieAppui *out) {
        if (!out) return 0;
        *out = static_cast<World *>(w)->sandLoadEnergy();
        return 1;
    }
    static SbxGrille grid(void *w) {
        const auto &domain = static_cast<World *>(w)->domain;
        return {domain.nx, domain.ny};
    }
    static void stats(void *w, char *s, int n) {
        const auto b = static_cast<World *>(w)->budget();
        std::snprintf(s, n, "EAU %.2f  SABLE %.2f  E %.6g", double(b.water) / quantum,
                      double(b.sand) / quantum, b.energy);
    }
};
} // namespace multi
