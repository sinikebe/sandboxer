/* Sandboxer engine "multiscale" (id "multi-echelle"): link sandboxer::multiscale
 * and call sbx_multiscale_engine(). Design: issue #79.
 *
 * A world for large maps. It is cut into regions of 64 x 64 pixels. Regions
 * inside the focus are simulated pixel by pixel; regions outside it are kept
 * as exact compressed pixels while at rest, or simulated as coarse 8 x 8
 * cells of sand and water amounts while matter moves. Every change of level
 * keeps the amount of each material exactly. A region where a wall thinner
 * than a cell cuts a cell in two is never turned into amounts, which could
 * not tell the two sides apart: it is simulated in pixels while matter moves
 * there. A region loaded while matter can move keeps its exact pixels until
 * the first step.
 *
 * The engine fills the common sbx_engine table. With the default focus (the
 * whole world) every region is simulated in pixels, and regions at rest
 * sleep. With the `sommeil` and `niveau` settings off it gives the same grid
 * as a dense grid of the same rule; that mode visits every region at each
 * step and is meant for checks. The functions below are specific to this
 * engine; `world` must come from this engine.
 *
 * Water levelling (`niveau` setting, on by default): every 8 steps, the free
 * surfaces above one connected body of water move towards the same height,
 * whatever the path between them (a siphon), at every level of detail. Two
 * places belong to the same body of water only if water pixels that touch
 * join them: a wall one pixel thick separates two basins. Only surfaces in
 * cells of water and air alone take part. Water and air change places, so
 * water rises somewhere only if the air there has a path to the surface
 * that goes down: a closed pocket of air is not filled, and neither is a
 * tube closed at the top. That path is looked for straight up and across,
 * then by a search of 4,096 cells at most (four such searches per body of
 * water and per update); when none is found the transfer waits. A large body of
 * water is traversed over several updates (4,096 cells per update, up to
 * 262,144 cells per traversal).
 *
 * Bodies of the host (sbx_engine.occupy and stir_water): the regions where a
 * body is are simulated in pixels for as long as it stays, wherever the
 * focus is; a region where a pose only moved matter is in pixels for that
 * pose and follows the focus again at the next update. The water and the sand in the pixels the
 * bodies enter move as in the other pixel engines: within their own sheet
 * of water, to its free surface or to the pixels the bodies leave, never
 * through rock, and water never through sand. occupy returns 0 and changes
 * nothing, at any level of detail, when some matter has no such place. The
 * bodies are handled in groups, wherever they are on the map: bodies less
 * than 256 pixels apart are always one group, bodies further apart may be
 * separate ones (cells of 256 pixels that touch, corners included, are one
 * group, and so is everything that fits in a window of 1 million pixels).
 * Each group is searched in its own window (192 pixels around its bodies,
 * up to 3,072 when its pose is refused or when the free surface is above
 * the window); the windows never share a pixel, and a window that grows
 * takes in the groups it meets. One refused group refuses the whole call.
 * A single group whose window would exceed 16 million pixels is refused:
 * one body that large, a crowd that dense over that area, or a window
 * that would have to grow past that size with the groups it meets. After
 * a refused call the water a later call moves may go to another place of
 * the same sheet than if the refused call had not been made. A body
 * moving in water costs around 0.3 ms per call; past 16 million pixels of
 * windows in all (of the order of 100 groups, depending on the size of
 * their windows) the windows of the other groups are made again at each
 * call and the cost grows: up to 0.4 ms per body for 200 bodies, around
 * 0.5 s per call for 1,000 bodies and 1 s for 2,000 (more at the first
 * call). A body that leaves pixels deeper under the
 * surface than the tallest window that can be made (3,072 pixels, less
 * where that would exceed 16 million pixels) leaves air there, which rises
 * by itself; such a deep pose is planned two or three times (around 0.1 s
 * once). Only water above the window is looked for, not sand. Body pixels
 * read as SBX_BODY.
 *
 * No function throws. If memory runs out during a step, the world may have
 * lost matter or heat and should be destroyed.
 *
 * setting_values, where a function takes them, holds one value index per
 * setting of the engine (sbx_engine.setting_count, 3 today: focus, sommeil,
 * niveau). */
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

/* Heat. Every pixel has a temperature (tenths of a degree Celsius, from
 * sbx_scene.temperature; 20 degrees when that array is NULL and with
 * sbx_multiscale_world_create) and the same heat capacity.
 * In the focus a pixel that moves keeps its temperature, and heat passes
 * between neighbouring pixels every 16 steps (slowly through air, faster
 * through water and rock). Outside the focus each 8 x 8 cell keeps the sum
 * of its pixels and nothing moves: no conduction there, nor across the edge
 * of the focus. The total never changes except through add_heat.
 *
 * read_temperature writes width * height values; outside the focus a pixel
 * reads as the mean of its cell, outside the world as 20 degrees.
 * add_heat adds `tenths` tenths of a degree to one pixel (spread over its
 * cell outside the focus). It returns 0, with nothing changed, outside the
 * world or when the pixel would leave -3000..+3000 degrees. */
SBX_API int sbx_multiscale_read_temperature(sbx_world *world, int x, int y, int width, int height, int16_t *out);
SBX_API int sbx_multiscale_add_heat(sbx_world *world, int x, int y, int tenths);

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
    int64_t heat;                      /* sum of the temperatures of all pixels, in 1/256 of a
                                          tenth of a degree; the one-pixel rock border around
                                          the world and the padding of the last regions count.
                                          Only add_heat changes it. */
    int64_t heat_awake;                /* fine regions that conducted heat during the current
                                          period of 16 steps (complete just before a step
                                          whose number is a multiple of 16) */
} sbx_multiscale_stats;

/* Returns 1 on success. */
SBX_API int sbx_multiscale_statistics(sbx_world *world, sbx_multiscale_stats *out);

#ifdef __cplusplus
}
#endif
#endif
