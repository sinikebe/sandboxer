/* Minimal use of one Sandboxer engine from C, through the public contract
 * only. Built once per engine: SBX_EXAMPLE_ENGINE names the engine, and the
 * program links nothing but that engine's library.
 *
 * A basin of rock holds sand and a block of water that collapses, sand is
 * poured from above, and the world runs for a while. The program fails if the engine breaks its own contract. */
#include <sandboxer/sandboxer.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define JOIN_(a, b, c) a##b##c
#define JOIN(a, b, c) JOIN_(a, b, c)
const sbx_engine *JOIN(sbx_, SBX_EXAMPLE_ENGINE, _engine)(void);

enum { WIDTH = 160, HEIGHT = 90, STEPS = 200 };

static int count(const uint8_t *grid, int material) {
    int n = 0;
    for (int i = 0; i < WIDTH * HEIGHT; ++i) n += grid[i] == material;
    return n;
}

int main(void) {
    const sbx_engine *engine = JOIN(sbx_, SBX_EXAMPLE_ENGINE, _engine)();
    if (!engine || engine->abi_version != SBX_ABI_VERSION) {
        fprintf(stderr, "engine built for another version of the contract\n");
        return 1;
    }

    uint8_t *materials = calloc(WIDTH * HEIGHT, 1); /* all air */
    uint8_t *grid = malloc(WIDTH * HEIGHT);
    if (!materials || !grid) return 1;
    for (int y = 0; y < HEIGHT; ++y)
        for (int x = 0; x < WIDTH; ++x) {
            if (x < 2 || x >= WIDTH - 2 || y >= HEIGHT - 2) materials[y * WIDTH + x] = SBX_ROCK;
            else if (y >= HEIGHT - 20) materials[y * WIDTH + x] = SBX_SAND;
            else if (y >= HEIGHT - 50 && x < WIDTH / 3) materials[y * WIDTH + x] = SBX_WATER;
        }

    sbx_scene scene;
    memset(&scene, 0, sizeof scene);
    scene.width = WIDTH;
    scene.height = HEIGHT;
    scene.materials = materials;
    scene.seed = 1;

    sbx_world *world = engine->world_create(&scene, NULL); /* NULL: default preset */
    if (!world) {
        fprintf(stderr, "%s: world_create failed\n", engine->id);
        return 1;
    }
    engine->deposit(world, WIDTH / 2, 20, 8, SBX_SAND);
    engine->step(world, STEPS);
    engine->read_materials(world, grid);

    const int water = count(grid, SBX_WATER), sand = count(grid, SBX_SAND), rock = count(grid, SBX_ROCK);
    printf("%-16s rules %u, %d thread(s): %d water, %d sand, %d rock pixels after %d steps\n", engine->id,
           engine->rules_version, sbx_thread_count(), water, sand, rock, STEPS);

    int ok = water > 0 && sand > 0;
    /* Side view: the rock frame of the scene never moves. */
    if (!(engine->capabilities & SBX_TOP_VIEW)) ok = ok && rock == count(materials, SBX_ROCK);
    engine->world_destroy(world);
    free(materials);
    free(grid);
    if (!ok) fprintf(stderr, "%s: unexpected result\n", engine->id);
    return ok ? 0 : 1;
}
