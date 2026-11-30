// Copie de prototypes/claude/comparaison/croise.cpp avec un jalon à 60 000 pas, pour mesurer les deux moteurs existants sur la même machine que le LBM.
#include "cpp-sdl2/world.hpp"
#include "cpp-sdl2/scene.hpp"
extern "C" {
#include "../../claude/c/sim.h"
}
#include <algorithm>
#include <chrono>
#include <cstdio>
#include <vector>
using namespace sandboxer;
enum { W = 1920, H = 1080 };
static uint8_t mem[TAILLE_GRILLE(W, H)];
static double now() { return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now().time_since_epoch()).count(); }

// scènes communes, décrites comme une grille de matériaux 0 air 1 eau 2 sable
static std::vector<uint8_t> scene(int s) {
    std::vector<uint8_t> c(W * H);
    if (s == 0) { World w(W, H); populateDemo(w); for (int y = 0; y < H; y++) for (int x = 0; x < W; x++) c[y * W + x] = (uint8_t)w.at(x, y); }
    else if (s == 1) { grille g; grille_vide(&g, W, H, mem); scene_active(&g, 1); for (int y = 0; y < H; y++) for (int x = 0; x < W; x++) c[y * W + x] = *cellule(&g, x, y); }
    else { uint32_t seed = 91; for (int y = 0; y < H; y++) for (int x = 0; x < W; x++) { seed = seed * 1664525u + 1013904223u; if ((seed >> 24) < 50) c[y * W + x] = (seed & 1) ? 2 : 1; } }
    return c;
}
// énergie potentielle moyenne de l'eau : hauteur moyenne des pixels d'eau au-dessus du fond (plus bas = plus reposé)
static double hauteur_eau(const std::vector<uint8_t>& c) { double s = 0; long n = 0; for (int y = 0; y < H; y++) for (int x = 0; x < W; x++) if (c[y * W + x] == 1) { s += H - 1 - y; n++; } return s / n; }
// rugosité : écart max entre surfaces d'eau voisines (colonnes adjacentes, même nappe)
static double rugosite(const std::vector<uint8_t>& c) {
    std::vector<int> top(W, -1);
    for (int x = 0; x < W; x++) for (int y = 1; y < H; y++) if (c[y * W + x] == 1 && c[(y - 1) * W + x] == 0) { top[x] = y; break; }
    long n = 0; double s = 0; for (int x = 1; x < W; x++) if (top[x] >= 0 && top[x - 1] >= 0) { s += std::abs(top[x] - top[x - 1]); n++; }
    return n ? s / n : 0;
}
static void ppm(const char* f, const std::vector<uint8_t>& c) { static const uint8_t k[3][3] = {{219,232,240},{41,107,184},{217,176,102}}; FILE* o = fopen(f, "wb"); fprintf(o, "P6 %d %d 255\n", W, H); for (auto v : c) fwrite(k[v], 1, 3, o); fclose(o); }

int main() {
    construire_table();
    const char* noms[3] = {"cpp-demo", "claude-active", "pluie-20pc"};
    int jalons[] = {300, 3000, 20000, 60000};
    for (int s = 0; s < 3; s++) {
        auto c0 = scene(s);
        // moteur C++
        World w(W, H); for (int y = 0; y < H; y++) for (int x = 0; x < W; x++) if (c0[y * W + x]) w.set(x, y, (Material)c0[y * W + x]);
        // moteur Margolus
        grille g; grille_vide(&g, W, H, mem); for (int y = 0; y < H; y++) for (int x = 0; x < W; x++) *cellule(&g, x, y) = c0[y * W + x];
        double tc = 0, tm = 0; int fait = 0;
        printf("scène %s : eau initiale h=%.1f\n", noms[s], hauteur_eau(c0));
        for (int j : jalons) {
            double a = now(); for (int p = fait; p < j; p++) w.step(); tc += now() - a;
            a = now(); for (int p = fait; p < j; p++) pas_table_saut(&g, 1, (uint32_t)p); tm += now() - a;
            std::vector<uint8_t> cc(W * H), cm(W * H);
            for (int y = 0; y < H; y++) for (int x = 0; x < W; x++) { cc[y * W + x] = (uint8_t)w.at(x, y); cm[y * W + x] = *cellule(&g, x, y); }
            printf("  après %5d pas | C++ : %.3f ms/pas cumulé, eau h=%.1f rug=%.2f | Margolus 1 fil : %.3f ms/pas, eau h=%.1f rug=%.2f\n",
                   j, tc / j, hauteur_eau(cc), rugosite(cc), tm / j, hauteur_eau(cm), rugosite(cm));
            if (j == 60000) { char f[64]; snprintf(f, 64, "%s_cpp.ppm", noms[s]); ppm(f, cc); snprintf(f, 64, "%s_margolus.ppm", noms[s]); ppm(f, cm); }
            fait = j;
        }
        fflush(stdout);
    }
}
