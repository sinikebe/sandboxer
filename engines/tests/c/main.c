/* Host project in C only: builds against the installed package and runs one
 * engine through the public contract. */
#include <sandboxer/principal.h>

#include <stdio.h>
#include <string.h>

int main(void) {
    enum { W = 64, H = 36 };
    static uint8_t materials[W * H], grid[W * H];
    for (int x = 0; x < W; ++x) materials[(H - 1) * W + x] = SBX_ROCK;
    for (int x = 8; x < 24; ++x) materials[4 * W + x] = SBX_WATER;
    const sbx_engine *engine = sbx_principal_engine();
    if (!engine || engine->abi_version != SBX_ABI_VERSION) return 1;
    sbx_scene scene;
    memset(&scene, 0, sizeof scene);
    scene.width = W;
    scene.height = H;
    scene.materials = materials;
    scene.seed = 1;
    sbx_world *world = engine->world_create(&scene, NULL);
    if (!world) return 1;
    engine->step(world, 100);
    engine->read_materials(world, grid);
    int water = 0;
    for (int i = 0; i < W * H; ++i) water += grid[i] == SBX_WATER;
    /* A pixel that was never written must come back filled, or not touched at all. */
    sbx_pixel pixel;
    const int inside = engine->inspect ? engine->inspect(world, 8, H - 2, &pixel) : 1;
    const int outside = engine->inspect ? engine->inspect(world, -1, -1, &pixel) : 0;
    engine->world_destroy(world);
    printf("%s: %d water pixels, %d thread(s)\n", engine->id, water, sbx_thread_count());
    return water == 16 && inside && !outside ? 0 : 1;
}
