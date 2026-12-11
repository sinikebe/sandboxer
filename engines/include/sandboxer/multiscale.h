/* Sandboxer engine "multiscale" (id "multi-echelle"): link sandboxer::multiscale
 * and call sbx_multiscale_engine(). Design: issue #79.
 *
 * A world for large maps. It is cut into regions of 64 x 64 pixels. Regions
 * inside the focus are simulated pixel by pixel; regions outside it are kept
 * as exact compressed pixels while at rest, or simulated as coarse 8 x 8
 * cells of sand and water amounts while matter moves. Every change of level
 * keeps the amount of each material exactly.
 *
 * The engine fills the common sbx_engine table. With the default focus (the
 * whole world) every region is simulated in pixels, and regions at rest
 * sleep. With the `sommeil` setting off it gives the same grid as a dense
 * grid of the same rule; that mode visits every region at each step and is
 * meant for checks. The functions below are specific to this engine; `world`
 * must come from this engine.
 *
 * No function throws. If memory runs out during a step, the world may have
 * lost matter and should be destroyed. */
#ifndef SANDBOXER_MULTISCALE_H
#define SANDBOXER_MULTISCALE_H
#include "sandboxer.h"
#ifdef __cplusplus
extern "C" {
#endif

SBX_API const sbx_engine *sbx_multiscale_engine(void);

/* A rectangle of interest, in pixels (a camera, a player's surroundings). */
typedef struct sbx_focus {
    int x, y, width, height;
} sbx_focus;

/* Replaces the rectangles simulated at pixel level and switches the `focus`
 * setting to "hote". count == 0 leaves no fine zone. The change takes effect
 * at the next level-of-detail update (every 8 steps, and before the first
 * step). Returns 1 on success, 0 on failure (NULL world, negative count,
 * NULL rectangles with count > 0, memory). */
SBX_API int sbx_multiscale_set_focus(sbx_world *world, const sbx_focus *rectangles, int count);

/* Fills `out` with the width * height materials of the rectangle (x, y) of
 * the initial world, row by row. Called once per region at creation. */
typedef void (*sbx_multiscale_source)(void *user, int x, int y, int width, int height, uint8_t *out);

/* Creates a world without an array of the area of the map: `source` provides
 * the initial materials region by region. Loading holds two rows of regions
 * in pixels at a time (128 bytes per pixel of width). `rectangles` is the
 * initial focus (count 0: no fine zone); only what it covers is expanded to
 * pixels. setting_values as in sbx_engine.world_create, except that the
 * `focus` setting is always "hote" here. Width and height are at most 2^30
 * and the world at most 2^26 regions. Returns NULL on failure. */
SBX_API sbx_world *sbx_multiscale_world_create(int width, int height, uint32_t seed,
                                               sbx_multiscale_source source, void *user,
                                               const sbx_focus *rectangles, int count,
                                               const int *setting_values);

/* Writes the materials of a rectangle (width * height bytes). Pixels outside
 * the world read as SBX_ROCK. Coarse regions are shown as their cells filled
 * from the bottom. Returns 1 on success. */
SBX_API int sbx_multiscale_read_region(sbx_world *world, int x, int y, int width, int height, uint8_t *out);

/* Level of each region. */
enum {
    SBX_REGION_UNIFORM = 0, /* one material, no storage */
    SBX_REGION_FROZEN = 1,  /* at rest outside the focus: exact compressed pixels */
    SBX_REGION_COARSE = 2,  /* outside the focus: amounts per 8 x 8 cell */
    SBX_REGION_FINE = 3     /* inside the focus: pixels */
};

typedef struct sbx_multiscale_stats {
    int64_t regions;                   /* all regions of the world */
    int64_t uniform, frozen, coarse, fine;
    int64_t fine_awake;                /* fine regions stepped at the last step */
    int64_t coarse_awake;              /* regions examined at the last coarse update */
    int64_t bytes;                     /* memory held by the world */
} sbx_multiscale_stats;

/* Returns 1 on success. */
SBX_API int sbx_multiscale_statistics(sbx_world *world, sbx_multiscale_stats *out);

#ifdef __cplusplus
}
#endif
#endif
