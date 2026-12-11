/* Sandboxer: common contract of the simulation engines (issue #72).
 *
 * Every engine is its own library (sandboxer::principal, sandboxer::lbm...)
 * and exposes one function, declared in <sandboxer/NAME.h>:
 *
 *     const sbx_engine *sbx_NAME_engine(void);
 *
 * The table it returns is the whole interface: a game creates a world from a
 * scene, steps it, reads the materials back and moves its bodies through the
 * callbacks below. Optional callbacks are NULL when the engine lacks them.
 *
 * Plain C, so that C, C++ and game-engine bindings can all use it. A world is
 * used from one thread at a time; two worlds can live side by side. */
#ifndef SANDBOXER_H
#define SANDBOXER_H
#include <stdint.h>

#if defined(_WIN32) && defined(SBX_BUILDING_SHARED)
#define SBX_API __declspec(dllexport)
#elif defined(_WIN32) && defined(SBX_USING_SHARED)
#define SBX_API __declspec(dllimport)
#elif defined(__GNUC__)
#define SBX_API __attribute__((visibility("default")))
#else
#define SBX_API
#endif

#ifdef __cplusplus
extern "C" {
#endif

/* Version of this contract. An engine built against another version must not
 * be used: check sbx_engine.abi_version before anything else. */
#define SBX_ABI_VERSION 6

/* Materials shared by all engines. */
enum { SBX_AIR = 0, SBX_WATER = 1, SBX_SAND = 2, SBX_ROCK = 3, SBX_MATERIAL_COUNT = 4 };
/* Value read back for a pixel reserved by a body of the host (see occupy). */
#define SBX_BODY 4
#define SBX_BIT(m) (1u << (m))
#define SBX_ALL_MATERIALS (SBX_BIT(SBX_AIR) | SBX_BIT(SBX_WATER) | SBX_BIT(SBX_SAND) | SBX_BIT(SBX_ROCK))

/* Bit mask fixed at world creation. Combine known bits with |. Zero selects
 * the control. This ABI ignores unknown bits. Record the mask for replays. */
enum { SBX_SAND_ABSORPTION = 1u, SBX_SAND_FOOTPRINTS = 2u, SBX_WATER_CYCLE = 4u };

/* Optional initial conditions for the principal engine. Arrays use the same
 * row-major layout as materials and are read only at world creation. Retained
 * water uses 0..16 quanta per sand pixel. Gas stocks are quanta per air pixel.
 * NULL vapor derives the initial stock from humidity (0..255 = 0..100% RH)
 * and temperature (tenths of a degree Celsius). Condensate defaults to zero.
 * The default boundary is closed. An open top exchanges with the specified
 * ambient temperature and relative humidity through exposed air pixels. */
typedef struct sbx_cycle_setup {
    const uint8_t *retained;
    const uint16_t *vapor, *condensate;
    int open_top;
    int16_t ambient_temperature;
    uint8_t ambient_humidity;
} sbx_cycle_setup;

typedef struct sbx_cycle_cell {
    int16_t temperature;
    uint16_t relative_humidity; /* percent, may exceed 100 in supersaturated air */
    uint32_t vapor, condensate, dry_air;
    uint32_t deposited_water; /* free liquid here, including films and full pixels */
} sbx_cycle_cell;

/* Instantaneous inventories; one full liquid pixel contains 64 water quanta.
 * The four water stocks are mutually exclusive. Gross event and boundary
 * counters are cumulative from creation. Dew is included in
 * condensed. Rain counts the airborne liquid that has reached a surface.
 * Energies use one native unit, positive for energy held by the subsystem
 * or supplied to it. Heat input and work can have either sign. */
typedef struct sbx_cycle_budget {
    int64_t free_water, retained_water, vapor, condensate, dry_air;
    int64_t evaporated_free, evaporated_retained, evaporated_drops, condensed, dew, rain_deposited;
    int64_t thermal, latent, surface, potential, kinetic;
    int64_t heat_input, boundary_water_in, boundary_water_out, boundary_air_in, boundary_air_out;
    int64_t boundary_energy_in, boundary_energy_out, added_water, external_work;
} sbx_cycle_budget;

/* Initial content of a world. Arrays hold width * height values, row by row,
 * origin at the top left. temperature and humidity may be NULL. */
typedef struct sbx_scene {
    int width, height;
    const uint8_t *materials;
    const int16_t *temperature;
    const uint8_t *humidity;
    uint32_t seed; /* seed of the engine's randomness */
    unsigned interactions;
    const sbx_cycle_setup *cycle; /* optional; ignored if SBX_WATER_CYCLE is off */
} sbx_scene;

typedef struct sbx_pixel {
    uint8_t material;
    int has_state; /* 1 when the engine carries a local state (temperature, humidity) */
    int16_t temperature;
    uint8_t humidity;
    uint8_t sand_saturation; /* fraction of sand pore capacity filled, 0..255 */
} sbx_pixel;

/* Liquid stocks in one integer unit. Without the water cycle their sum is
 * units_per_water_mass * water_mass(world). With the cycle, also add vapor
 * and condensate from water_cycle_budget. In principal and Margolus the
 * factor is one, with 64 units per full liquid pixel. */
typedef struct sbx_water_storage {
    int64_t free_water, retained_water;
    uint32_t units_per_water_mass;
} sbx_water_storage;

/* Signed energy changes due to wetting since world creation, in one native
 * energy unit per engine. Negative surface energy is released by filling dry
 * pores. Excludes exchanges caused by other solver steps and external work. */
typedef struct sbx_wetting_energy {
    double potential, kinetic, surface, thermal;
} sbx_wetting_energy;

/* Mechanical transport of water already retained in sand, in native energy
 * units. Changes since world creation exclude sorption. carrier_work is work
 * received from the grain skeleton, external_work from prescribed motion.
 * During isolated free fall the rise in kinetic energy offsets the loss in
 * potential energy. Irreversible contact can turn it into heat. In the
 * Pipes column model the moving bed also carries the free water above it,
 * so this ledger includes the change in height of that water. */
typedef struct sbx_retained_transport_energy {
    double potential, kinetic, thermal, carrier_work, external_work;
} sbx_retained_transport_energy;

/* A host body's load on sand for one step. [x0, x1) covers the supporting
 * pixels on row y. In a side view this is the ground just under the feet.
 * In a top view the load acts down the columns. Pressure is the mean normal
 * load per covered pixel, relative to the weight per pixel of a full-height
 * column of dry sand. A landing includes its impulse averaged over the step.
 * Acceptable pressure is finite and in (0, SBX_MAX_SAND_LOAD_PRESSURE].
 * Each out-of-range segment is ignored before it can affect the terrain or
 * its energy. Direction is -1, 0 or +1 along the x axis. */
#define SBX_MAX_SAND_LOAD_PRESSURE 1024.0f
typedef struct sbx_sand_load {
    int x0, x1, y;
    float pressure;
    int direction;
} sbx_sand_load;

/* Work received by the terrain and the signed changes it caused. Each
 * engine uses one native unit for all six fields. Loads on rigid, motionless
 * supports do no work. Totals start at zero when the world is created. */
typedef struct sbx_sand_load_energy {
    double external_work, potential, kinetic, elastic, surface, thermal;
} sbx_sand_load_energy;

/* One row of the footprint of the host's bodies: x0 included, x1 excluded.
 * Only the union of the spans takes up room. */
enum { SBX_SPAN_FIXED, SBX_SPAN_MOVING, SBX_SPAN_OTHER_ACTOR };
typedef struct sbx_span {
    int y, x0, x1, role;
} sbx_span;

/* A body moving through water: wet centre, radius in pixels, horizontal
 * direction (-1 or +1). */
typedef struct sbx_water_contact {
    int x, y, radius, direction;
} sbx_water_contact;

/* Size of the physical grid, in cells, when it differs from the pixels. */
typedef struct sbx_grid_size {
    int width, height;
} sbx_grid_size;

/* Capabilities (sbx_engine.capabilities). */
enum {
    SBX_LOCAL_STATE = 1,   /* can carry temperature and humidity per pixel */
    SBX_DETERMINISTIC = 2, /* same scene, seed and step count: same grid, whatever the thread count */
    SBX_POROUS_MEDIUM = 4, /* sand is a porous medium that water goes through */
    SBX_TOP_VIEW = 8       /* height field seen from above: each pixel is a column and
                              gravity is perpendicular to the image */
};

/* A setting has a list of values; the current value is an index in it. */
typedef struct sbx_setting {
    const char *id;            /* stable identifier */
    const char *name;          /* display name */
    int value_count;
    const char *const *values; /* stable identifiers of the values */
    const char *const *labels; /* display names of the values */
    int hot;                   /* 1: can change while the world runs; 0: fixed at creation */
} sbx_setting;

/* A named set of setting values. */
typedef struct sbx_preset {
    const char *id;
    const char *name;
    const int *values; /* setting_count value indices, or NULL for the defaults */
} sbx_preset;

/* A world is opaque: only the engine that created it can use it. */
typedef struct sbx_world sbx_world;

typedef struct sbx_engine {
    uint32_t abi_version;   /* SBX_ABI_VERSION the engine was built with */
    uint32_t rules_version; /* engine-specific revision of the physical rules, including
                               optional ones. Replay with the same id, rules_version,
                               settings, interaction mask, initial scene/seed and inputs. */
    const char *id;         /* stable identifier ("principal", "lbm"...) */
    const char *name;       /* display name */
    unsigned capabilities;
    unsigned scene_materials; /* materials the scene loader understands (SBX_BIT) */
    unsigned brush_materials; /* materials deposit() accepts (SBX_BIT) */
    int setting_count;
    const sbx_setting *settings;
    int preset_count; /* at least 1; the first one is the default */
    const sbx_preset *presets;
    const char *parameters; /* fixed numeric parameters, for reports, or NULL */

    /* setting_values: setting_count value indices, or NULL for the default
     * preset. Returns NULL on failure (memory, impossible combination). */
    sbx_world *(*world_create)(const sbx_scene *scene, const int *setting_values);
    void (*world_destroy)(sbx_world *world);
    void (*step)(sbx_world *world, int steps);
    /* Puts `material` in the air pixels of the disc (x, y, radius). */
    void (*deposit)(sbx_world *world, int x, int y, int radius, int material);
    /* Writes the visible material of each pixel (width * height bytes). */
    void (*read_materials)(sbx_world *world, uint8_t *out);

    /* ---- optional: NULL when the engine lacks them ---- */
    int (*inspect)(sbx_world *world, int x, int y, sbx_pixel *pixel); /* 1 on success; `pixel` is only written on success */
    void (*statistics)(sbx_world *world, char *text, int size);
    /* Setting `index`: value < 0 reads it, otherwise sets it when the setting
     * is hot. Returns the value in force. */
    int (*setting)(sbx_world *world, int index, int value);
    /* Exact amount of water, in the engine's own integer unit, when counting
     * water pixels does not give it. Includes all four stocks with the cycle;
     * may also change at an open boundary. */
    int64_t (*water_mass)(sbx_world *world);
    sbx_grid_size (*physical_grid)(sbx_world *world);
    int64_t (*sand_mass)(sbx_world *world);
    /* Bodies stirring the water before a step: mechanical work only, no
     * matter is added or removed. */
    void (*stir_water)(sbx_world *world, const sbx_water_contact *contacts, int count);
    /* Replaces the union of the host's bodies. An empty list frees the room.
     * Returns 0 on refusal (no room left): the previous footprint and all the
     * matter are then kept. */
    int (*occupy)(sbx_world *world, const sbx_span *spans, int count);
    /* Top view: gap between the highest and lowest water surface; -1 without water. */
    int (*water_relief)(sbx_world *world);
    /* Shade of each pixel (width * height bytes, 255 = plain material colour,
     * less = darker), to show a height or a depth. */
    void (*read_shades)(sbx_world *world, uint8_t *out);
    /* water_storage and the three energy queries below return 1 for a valid
     * measurement (including zero), 0 on failure (including NULL world/out).
     * Read out only on success. A NULL function pointer means the engine
     * does not expose that measurement. Energies share a native unit within
     * each engine. A disabled interaction contributes zero to its ledger. */
    int (*water_storage)(sbx_world *world, sbx_water_storage *out);
    /* One saturation byte per visible pixel, zero outside sand or when
     * neither absorption nor the water cycle tracks pore water. A full pore volume reads as 255. */
    void (*read_sand_saturation)(sbx_world *world, uint8_t *out);
    int (*wetting_energy)(sbx_world *world, sbx_wetting_energy *out);
    /* Returns the number of segments supported by sand. An invalid segment
     * or a world created without SBX_SAND_FOOTPRINTS contributes zero. */
    int (*apply_sand_loads)(sbx_world *world, const sbx_sand_load *loads, int count);
    int (*sand_load_energy)(sbx_world *world, sbx_sand_load_energy *out);
    /* Optional ledger for models that transport bound water separately from
     * the dry grains. Other models include its mass in their native dynamics. */
    int (*retained_transport_energy)(sbx_world *world, sbx_retained_transport_energy *out);
    /* Optional water cycle. Queries and add_heat return 1 on success. A zero
     * energy or quantity is a valid measurement. Disabled/unsupported cycles,
     * invalid positions and NULL outputs return 0. Only use output on success.
     * add_heat applies signed external heat at one pixel. read_cycle_layers
     * writes width*height bytes to each non-NULL output: airborne condensate
     * and free liquid (films included), clamped to 255. Disabled layers are zero. */
    int (*water_cycle_budget)(sbx_world *world, sbx_cycle_budget *out);
    int (*water_cycle_cell)(sbx_world *world, int x, int y, sbx_cycle_cell *out);
    int (*water_cycle_add_heat)(sbx_world *world, int x, int y, int heat);
    void (*read_cycle_layers)(sbx_world *world, uint8_t *airborne, uint8_t *deposited);
    /* Optional single-pass display layers. Airborne and deposited use the
     * units of read_cycle_layers. Falling is the part of airborne currently
     * falling, clamped to 255. Each output is independently optional. */
    void (*read_weather_layers)(sbx_world *world, uint8_t *airborne, uint8_t *deposited, uint8_t *falling);
} sbx_engine;

/* Worker threads used by the engines of this process (OpenMP when available,
 * otherwise always 1). */
SBX_API int sbx_thread_count(void);
SBX_API void sbx_set_thread_count(int count);

#ifdef __cplusplus
}
#endif
#endif
