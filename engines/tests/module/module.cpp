// A native extension (shared module, as a Godot GDExtension would be) that
// embeds one engine from the installed package.
#include <sandboxer/principal.h>

#include <vector>

extern "C" __attribute__((visibility("default"))) int sandboxer_module_run(void) {
    const int w = 64, h = 36;
    std::vector<uint8_t> materials(w * h, SBX_AIR), grid(w * h);
    for (int x = 0; x < w; ++x) materials[(h - 1) * w + x] = SBX_ROCK;
    for (int x = 8; x < 24; ++x) materials[4 * w + x] = SBX_WATER;
    const sbx_engine* engine = sbx_principal_engine();
    if (!engine || engine->abi_version != SBX_ABI_VERSION) return -1;
    sbx_scene scene{};
    scene.width = w;
    scene.height = h;
    scene.materials = materials.data();
    scene.seed = 1;
    sbx_world* world = engine->world_create(&scene, nullptr);
    if (!world) return -1;
    engine->step(world, 100);
    engine->read_materials(world, grid.data());
    engine->world_destroy(world);
    int water = 0;
    for (uint8_t m : grid) water += m == SBX_WATER;
    return water;
}
