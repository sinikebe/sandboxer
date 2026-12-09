// Le moteur Grille et l’hôte doivent voir le même profileur du SDK partagé.
#include <sandboxer/grid.h>
#include "gpu.hpp"

#include <array>
#include <cstdio>
#include <string>

int main() {
    constexpr int width = 64, height = 36;
    std::array<uint8_t, width * height> materials{};
    for (int y = height / 2; y < height; ++y)
        for (int x = 0; x < width / 3; ++x) materials[y * width + x] = SBX_WATER;
    sbx_scene scene{};
    scene.width = width;
    scene.height = height;
    scene.materials = materials.data();
    scene.seed = 1;

    const sbx_engine* engine = sbx_grid_engine();
    sbx_world* world = engine->world_create(&scene, nullptr);
    if (!world) return 1;
    // Le seul réglage de cette bibliothèque archivée est gpu (non/oui).
    if (engine->setting(world, 0, 1) != 1) {
        std::fputs("Le moteur Grille n’a pas activé le calcul GPU.\n", stderr);
        engine->world_destroy(world);
        return 1;
    }
    sbx::gpu::profiler(true);
    engine->step(world, 1);
    sbx::gpu::profiler(false);
    const auto profile = sbx::gpu::profil(1);
    engine->world_destroy(world);
    if (profile.find("passePression") != std::string::npos) return 0;
    std::fprintf(stderr, "L’hôte ne voit pas la passe de pression du moteur : %s\n", profile.c_str());
    return 1;
}
