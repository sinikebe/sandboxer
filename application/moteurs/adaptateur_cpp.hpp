// Adaptateur générique pour les mondes C++ (sandboxer::World, margolus::World,
// vases::World) : ils partagent at/set/state/step/cells.
#pragma once
#include "sbx_moteur.h"
#include "../../implementations/cpp-sdl2/world.hpp"

#include <cstring>
#include <new>

namespace sbx {

template<class World>
void* creerMonde(const SbxScene* s) {
    auto* w = new (std::nothrow) World(s->largeur, s->hauteur);
    if (!w) return nullptr;
    for (int y = 0; y < s->hauteur; ++y)
        for (int x = 0; x < s->largeur; ++x) {
            const std::size_t i = std::size_t(y) * s->largeur + x;
            const auto m = static_cast<sandboxer::Material>(s->materiaux[i] & 3);
            if (m == sandboxer::Material::Air && s->temperature[i] == 0 && s->humidite[i] == 0) continue;
            w->set(x, y, m, {s->temperature[i], s->humidite[i]});
        }
    return w;
}

template<class World> void detruireMonde(void* w) { delete static_cast<World*>(w); }
template<class World> void avancerMonde(void* p, int n) { auto* w = static_cast<World*>(p); for (int i = 0; i < n; ++i) w->step(); }

template<class World>
void deposerMonde(void* p, int cx, int cy, int r, int m) {
    auto* w = static_cast<World*>(p);
    if (m < SBX_EAU || m > SBX_ROCHE) return;
    const auto mat = static_cast<sandboxer::Material>(m);
    const auto temperature = static_cast<std::int16_t>(m == SBX_SABLE ? 220 : 180);
    for (int dy = -r; dy <= r; ++dy)
        for (int dx = -r; dx <= r; ++dx) {
            const int x = cx + dx, y = cy + dy;
            if (x < 0 || y < 0 || x >= w->width() || y >= w->height() || dx * dx + dy * dy > r * r) continue;
            if (w->at(x, y) == sandboxer::Material::Air) w->set(x, y, mat, {temperature, 0});
        }
}

template<class World>
void materiauxMonde(void* p, std::uint8_t* out) {
    const auto& c = static_cast<World*>(p)->cells();
    std::memcpy(out, c.data(), c.size());
}

template<class World>
int inspecterMonde(void* p, int x, int y, SbxPixel* px) {
    auto* w = static_cast<World*>(p);
    if (x < 0 || y < 0 || x >= w->width() || y >= w->height()) return 0;
    const auto st = w->state(x, y);
    px->materiau = static_cast<std::uint8_t>(w->at(x, y));
    px->a_etat = 1;
    px->temperature = st.temperature;
    px->humidite = st.humidity;
    return 1;
}

} // namespace sbx
