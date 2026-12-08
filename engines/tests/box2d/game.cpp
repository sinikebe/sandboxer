// A game that has its own Box2D (stood in for by the few global names below,
// the ones Box2D 2.4 defines) and links three engines that embed LiquidFun's
// Box2D 2.3. Both must stay apart in the same executable.
#include <sandboxer/cfd_dem.h>
#include <sandboxer/gic.h>
#include <sandboxer/liquidfun.h>

#include <cstdio>
#include <cstdlib>
#include <vector>

struct b2Version {
    int major, minor, revision;
};
b2Version b2_version = {2, 4, 0};
static int gameAllocations = 0;
void* b2Alloc(int size) {
    ++gameAllocations;
    return std::malloc(size);
}
void b2Free(void* memory) { std::free(memory); }

static bool run(const sbx_engine* engine) {
    const int w = 64, h = 36;
    std::vector<uint8_t> materials(w * h, SBX_AIR), grid(w * h);
    for (int x = 0; x < w; ++x) materials[(h - 1) * w + x] = SBX_ROCK;
    for (int y = 20; y < 30; ++y)
        for (int x = 8; x < 24; ++x) materials[y * w + x] = y < 25 ? SBX_WATER : SBX_SAND;
    sbx_scene scene{};
    scene.width = w;
    scene.height = h;
    scene.materials = materials.data();
    scene.seed = 1;
    sbx_world* world = engine->world_create(&scene, nullptr);
    if (!world) return false;
    engine->step(world, 30);
    engine->read_materials(world, grid.data());
    engine->world_destroy(world);
    return true;
}

int main() {
    bool ok = run(sbx_liquidfun_engine()) && run(sbx_cfd_dem_engine()) && run(sbx_gic_engine());
    std::printf("game Box2D %d.%d.%d, %d allocation(s) through the game's b2Alloc\n", b2_version.major,
                b2_version.minor, b2_version.revision, gameAllocations);
    // The engines must not have used or replaced the game's Box2D.
    ok = ok && b2_version.major == 2 && b2_version.minor == 4 && gameAllocations == 0;
    b2Free(b2Alloc(8));
    return ok && gameAllocations == 1 ? 0 : 1;
}
