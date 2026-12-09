/* Host project in C only: builds against the installed package and runs one
 * engine through the public contract. */
#include <sandboxer/principal.h>

#include <float.h>
#include <stdio.h>
#include <string.h>

static int zero_load_energy(sbx_sand_load_energy e) {
    return e.external_work == 0 && e.potential == 0 && e.kinetic == 0 &&
           e.elastic == 0 && e.surface == 0 && e.thermal == 0;
}

static int control_measurements(const sbx_engine *e, sbx_world *world, int full_pixels) {
    if (!e->water_mass || !e->water_storage || !e->wetting_energy || !e->sand_load_energy || !e->retained_transport_energy)
        return 0;
    sbx_water_storage water;
    if (e->water_storage(world, &water) != 1 || water.free_water != 64 * full_pixels || water.retained_water != 0 ||
        water.units_per_water_mass != 1 || e->water_mass(world) != water.free_water) return 0;
    sbx_wetting_energy wet;
    if (e->wetting_energy(world, &wet) != 1 || wet.potential || wet.kinetic || wet.surface || wet.thermal) return 0;
    sbx_retained_transport_energy transport;
    if (e->retained_transport_energy(world, &transport) != 1 || transport.potential || transport.kinetic ||
        transport.thermal || transport.carrier_work || transport.external_work) return 0;
    sbx_sand_load_energy load;
    if (e->sand_load_energy(world, &load) != 1 || !zero_load_energy(load)) return 0;
    return !e->water_storage(NULL, &water) && !e->water_storage(world, NULL) && !e->wetting_energy(NULL, &wet) &&
           !e->retained_transport_energy(NULL, &transport) && !e->sand_load_energy(NULL, &load);
}

static int pressure_range(const sbx_engine *e) {
    enum { W = 24, H = 16, BED = 7 };
    uint8_t materials[W * H] = {0}, grid[W * H];
    memset(materials + BED * W, SBX_SAND, (H - BED) * W);
    sbx_scene scene = {W, H, materials, NULL, NULL, 1, SBX_SAND_FOOTPRINTS | (1u << 12)};
    if (!e->apply_sand_loads || !e->sand_load_energy) return 0;
    sbx_world *world = e->world_create(&scene, NULL);
    if (!world) return 0;

    /* A power-of-two limit plus FLT_EPSILON times itself is the next float. */
    const sbx_sand_load invalid[] = {
        {4, 5, BED, 0, 1}, {4, 5, BED, -1, 1}, {4, 5, BED, SBX_MAX_SAND_LOAD_PRESSURE * (1.0f + FLT_EPSILON), 1},
        {4, 5, BED, 1e30f, 1}
    };
    const sbx_sand_load light = {4, 5, BED, FLT_MIN, 1};
    const sbx_sand_load strong = {4, 5, BED, SBX_MAX_SAND_LOAD_PRESSURE, 1};
    const sbx_sand_load mixed[] = {{16, 17, BED, 1e30f, 1}, {16, 17, BED, 0.75f, 1}};
    sbx_sand_load_energy energy;
    int ok = !e->apply_sand_loads(world, invalid, 4) &&
             e->apply_sand_loads(world, &light, 1) == 1 &&
             e->sand_load_energy(world, &energy) && zero_load_energy(energy);
    e->read_materials(world, grid);
    ok = ok && !memcmp(materials, grid, sizeof grid);

    /* Two independent feet each lower the surface by one pixel. An ordinary
     * landing must still register in the ledger after the maximum load. */
    const double work_per_column = 512.0 * H;
    ok = ok && e->apply_sand_loads(world, &strong, 1) == 1 && e->sand_load_energy(world, &energy) &&
         energy.external_work == SBX_MAX_SAND_LOAD_PRESSURE * work_per_column &&
         e->apply_sand_loads(world, mixed, 2) == 1 && e->sand_load_energy(world, &energy) &&
         energy.external_work == (SBX_MAX_SAND_LOAD_PRESSURE + 0.75) * work_per_column &&
         energy.external_work == energy.potential + energy.kinetic + energy.elastic + energy.surface + energy.thermal;
    e->read_materials(world, grid);
    int sand = 0;
    for (int i = 0; i < W * H; ++i) sand += grid[i] == SBX_SAND;
    e->world_destroy(world);
    return ok && sand == (H - BED) * W;
}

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
    scene.interactions = 1u << 12; /* unknown bit alone gives the control */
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
    const int measured = control_measurements(engine, world, water);
    engine->world_destroy(world);
    printf("%s: %d water pixels, %d thread(s)\n", engine->id, water, sbx_thread_count());
    if (!measured) { fputs("Unexpected control measurements\n", stderr); return 1; }
    if (!pressure_range(engine)) { fputs("Unexpected pressure range or work balance\n", stderr); return 1; }
    return water == 16 && inside && !outside ? 0 : 1;
}
