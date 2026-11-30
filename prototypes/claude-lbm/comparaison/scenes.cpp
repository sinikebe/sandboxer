// Écrit les trois scènes communes du banc croisé (prototypes/claude/comparaison/croise.cpp)
// en grilles brutes 1920 × 1080, un octet par pixel : 0 air, 1 eau, 2 sable.
#include "cpp-sdl2/world.hpp"
#include "cpp-sdl2/scene.hpp"
extern "C" {
#include "../../claude/c/sim.h"
}
#include <cstdio>
#include <vector>
using namespace sandboxer;
enum { W = 1920, H = 1080 };
static uint8_t mem[TAILLE_GRILLE(W, H)];

int main() {
    const char* noms[3] = {"cpp-demo", "claude-active", "pluie-20pc"};
    for (int s = 0; s < 3; s++) {
        std::vector<uint8_t> c(W * H);
        if (s == 0) { World w(W, H); populateDemo(w); for (int y = 0; y < H; y++) for (int x = 0; x < W; x++) c[y * W + x] = (uint8_t)w.at(x, y); }
        else if (s == 1) { grille g; grille_vide(&g, W, H, mem); scene_active(&g, 1); for (int y = 0; y < H; y++) for (int x = 0; x < W; x++) c[y * W + x] = *cellule(&g, x, y); }
        else { uint32_t seed = 91; for (int y = 0; y < H; y++) for (int x = 0; x < W; x++) { seed = seed * 1664525u + 1013904223u; if ((seed >> 24) < 50) c[y * W + x] = (seed & 1) ? 2 : 1; } }
        char f[64]; snprintf(f, 64, "%s.raw", noms[s]);
        FILE* o = fopen(f, "wb"); fwrite(c.data(), 1, c.size(), o); fclose(o);
    }
}
