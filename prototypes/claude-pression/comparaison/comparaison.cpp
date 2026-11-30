// Banc de comparaison : C++/SDL2 (prototype/cpp-sdl2), Margolus seul (prototypes/claude)
// et Margolus + passe de pression (ce prototype), mêmes scènes, un fil, même processus.
// Usage : OMP_NUM_THREADS=4 ./comparaison [pas max=20000] [scène (0-3, -1 = toutes)=-1]
#include "cpp-sdl2/world.hpp"
#include "cpp-sdl2/scene.hpp"
extern "C" {
#include "../c/pression.h"
}
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <vector>
using namespace sandboxer;
enum { W = 1920, H = 1080 };
static double now() { return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now().time_since_epoch()).count(); }

static std::vector<uint8_t> scene(int s) {
    std::vector<uint8_t> c(W * H);
    static std::vector<uint8_t> mem(TAILLE_GRILLE(W, H));
    if (s == 0) { World w(W, H); populateDemo(w); for (int y = 0; y < H; y++) for (int x = 0; x < W; x++) c[y * W + x] = (uint8_t)w.at(x, y); }
    else if (s == 1) { grille g; grille_vide(&g, W, H, mem.data()); scene_active(&g, 1); for (int y = 0; y < H; y++) for (int x = 0; x < W; x++) c[y * W + x] = *cellule(&g, x, y); }
    else if (s == 2) { uint32_t seed = 91; for (int y = 0; y < H; y++) for (int x = 0; x < W; x++) { seed = seed * 1664525u + 1013904223u; if ((seed >> 24) < 50) c[y * W + x] = (seed & 1) ? 2 : 1; } }
    else {  // rupture de barrage : sol de sable plat, colonne d'eau de 400 x 700 à gauche lâchée d'un coup
        for (int y = 0; y < H; y++) for (int x = 0; x < W; x++) c[y * W + x] = y >= H - 80 ? 2 : (x < 400 && y >= H - 780) ? 1 : 0;
    }
    return c;
}
static double hauteur_eau(const std::vector<uint8_t>& c) { double s = 0; long n = 0; for (int y = 0; y < H; y++) for (int x = 0; x < W; x++) if (c[y * W + x] == 1) { s += H - 1 - y; n++; } return s / n; }
static double rugosite(const std::vector<uint8_t>& c) {
    std::vector<int> top(W, -1);
    for (int x = 0; x < W; x++) for (int y = 1; y < H; y++) if (c[y * W + x] == 1 && c[(y - 1) * W + x] == 0) { top[x] = y; break; }
    long n = 0; double s = 0; for (int x = 1; x < W; x++) if (top[x] >= 0 && top[x - 1] >= 0) { s += std::abs(top[x] - top[x - 1]); n++; }
    return n ? s / n : 0;
}
static void ppm(const char* f, const std::vector<uint8_t>& c) { static const uint8_t k[3][3] = {{219,232,240},{41,107,184},{217,176,102}}; FILE* o = fopen(f, "wb"); fprintf(o, "P6 %d %d 255\n", W, H); for (auto v : c) fwrite(k[v], 1, 3, o); fclose(o); }

// Un moteur = une grille Margolus (pour mesurer) + sa façon d'avancer.
struct Moteur {
    const char* nom; int k;  // k = 0 : Margolus seul ; k > 0 : pression tous les k pas ; k < 0 : C++
    int fils = 1;            // > 1 : Margolus multi-fils et passe de pression en 16 bandes (OpenMP)
    World* w = nullptr; std::vector<uint8_t> mem; grille g; pression p;
    double t_sim = 0, t_pres = 0; long pas = 0, deplaces = 0; long niv2 = -1, niv1 = -1;
};

int main(int argc, char** argv) {
    int nmax = argc > 1 ? atoi(argv[1]) : 20000, seule = argc > 2 ? atoi(argv[2]) : -1;
    construire_table();
    const char* noms[4] = {"cpp-demo", "claude-active", "pluie-20pc", "barrage"};
    std::vector<int> jalons; for (int j : {300, 1000, 3000, 10000, 20000, 50000}) if (j <= nmax) jalons.push_back(j);
    std::vector<uint8_t> memmesure(TAILLE_GRILLE(W, H)); grille gm; pression pm;
    grille_vide(&gm, W, H, memmesure.data()); pression_init(&pm, &gm, 1, 8, 1);
    for (int s = 0; s < 4; s++) {
        if (seule >= 0 && s != seule) continue;
        auto c0 = scene(s);
        Moteur m[5] = {{"C++", -1}, {"Margolus", 0}, {"Marg+pression k=1", 1}, {"Marg+pression k=4", 4}, {"M+P k=4, 4 fils", 4, 4}};
        for (auto& e : m) {
            if (e.k < 0) { e.w = new World(W, H); for (int y = 0; y < H; y++) for (int x = 0; x < W; x++) if (c0[y * W + x]) e.w->set(x, y, (Material)c0[y * W + x]); }
            else { e.mem.resize(TAILLE_GRILLE(W, H)); grille_vide(&e.g, W, H, e.mem.data()); pression_init(&e.p, &e.g, e.k, 8, e.fils > 1 ? 16 : 1);
                   for (int y = 0; y < H; y++) for (int x = 0; x < W; x++) *cellule(&e.g, x, y) = c0[y * W + x]; }
        }
        printf("scène %s : eau initiale h=%.1f\n", noms[s], hauteur_eau(c0));
        auto etat = [&](Moteur& e) { std::vector<uint8_t> c(W * H);
            for (int y = 0; y < H; y++) for (int x = 0; x < W; x++) c[y * W + x] = e.k < 0 ? (uint8_t)e.w->at(x, y) : *cellule(&e.g, x, y); return c; };
        auto denivele = [&](Moteur& e) { auto c = etat(e); for (int y = 0; y < H; y++) for (int x = 0; x < W; x++) *cellule(&gm, x, y) = c[y * W + x];
            return pression_denivele(&pm, &gm, 2000, nullptr); };
        size_t ij = 0;
        for (int p = 0; p < nmax; p++) {
            for (auto& e : m) {
                double a = now();
                if (e.k < 0) e.w->step(); else if (e.fils > 1) pas_table_saut_mt(&e.g, 1, (uint32_t)p); else pas_table_saut(&e.g, 1, (uint32_t)p);
                double b = now(); e.t_sim += b - a;
                if (e.k > 0 && p % e.k == 0) { e.deplaces += pas_pression(&e.p, &e.g, 1, (uint32_t)p); e.t_pres += now() - b; }
                e.pas++;
            }
            if ((p + 1) % 100 == 0)   // mise à niveau : premier pas où le dénivelé des nappes >= 2000 px passe sous 2 puis 1
                for (auto& e : m) { if (e.niv1 >= 0) continue; int d = denivele(e); if (d <= 2 && e.niv2 < 0) e.niv2 = p + 1; if (d <= 1) e.niv1 = p + 1; }
            if (ij < jalons.size() && p + 1 == jalons[ij]) {
                printf("  après %5d pas\n", p + 1);
                for (auto& e : m) { auto c = etat(e); int nn; for (int y = 0; y < H; y++) for (int x = 0; x < W; x++) *cellule(&gm, x, y) = c[y * W + x];
                    int d = pression_denivele(&pm, &gm, 2000, &nn);
                    printf("    %-18s %6.3f ms/pas (dont pression %5.3f) | eau h=%6.1f rug=%5.2f | dénivelé %3d px (%d nappes) | déplacés %ld\n",
                           e.nom, (e.t_sim + e.t_pres) / e.pas, e.t_pres / e.pas, hauteur_eau(c), rugosite(c), d, nn, e.deplaces);
                    if (p + 1 == 3000 || p + 1 == nmax) { char f[96]; snprintf(f, 96, "%s_%d_%s.ppm", noms[s], p + 1, e.k < 0 ? "cpp" : e.k == 0 ? "margolus" : e.k == 1 ? "pression1" : e.fils > 1 ? "pression4mt" : "pression4"); ppm(f, c); } }
                ij++; fflush(stdout);
            }
        }
        printf("  mise à niveau (dénivelé <= 2 / <= 1, contrôlé tous les 100 pas) :");
        for (auto& e : m) printf("  %s %ld / %ld ;", e.nom, e.niv2, e.niv1);
        printf("\n"); fflush(stdout);
        for (auto& e : m) { delete e.w; if (e.k >= 0) pression_libere(&e.p); }
    }
}
