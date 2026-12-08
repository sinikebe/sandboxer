// Host project in C++ only: builds against the installed package (or against
// engines/ added with add_subdirectory) and runs one engine.
#include <sandboxer/principal.h>

#include <cstdio>
#include <vector>

int main() {
    const int w = 64, h = 36;
    std::vector<uint8_t> materials(w * h, SBX_AIR), grid(w * h);
    for (int x = 0; x < w; ++x) materials[(h - 1) * w + x] = SBX_ROCK;
    for (int x = 8; x < 24; ++x) materials[4 * w + x] = SBX_WATER;
    const sbx_engine* engine = sbx_principal_engine();
    if (!engine || engine->abi_version != SBX_ABI_VERSION) return 1;
    sbx_scene scene{};
    scene.width = w;
    scene.height = h;
    scene.materials = materials.data();
    scene.seed = 1;
    sbx_world* world = engine->world_create(&scene, nullptr);
    if (!world) return 1;
    engine->step(world, 100);
    engine->read_materials(world, grid.data());
    engine->world_destroy(world);
    int water = 0;
    for (uint8_t m : grid) water += m == SBX_WATER;
    std::printf("%s: %d water pixels, %d thread(s)\n", engine->id, water, sbx_thread_count());
    return water == 16 ? 0 : 1;
}
