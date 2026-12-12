// Sandboxer engine "multiscale" (id "multi-echelle"), issue #79.
//
// A world for large maps: precision goes where someone looks or where
// something changes. The world is cut into regions of 64 x 64 pixels, each in
// one of these levels:
//
//   FINE     one byte per pixel, stepped with the 2 x 2 block rule of the
//            principal engine; asleep when nothing has moved vertically for
//            CALM_LIMIT steps;
//   FROZEN   outside the focus and at rest: exact run-length pixels plus a
//            per-cell summary; costs nothing per step;
//   UNIFORM  one material, no storage (sky, deep rock);
//   COARSE   outside the focus while matter moves: sand and water amounts per
//            8 x 8 cell, exact rock, one update every COARSE_PERIOD steps.
//
// Every change of level keeps the amount of each material exactly: a cell
// count is the number of pixels of that material in the cell.
//
// On top of that: water levelling by basin (levelBasins), the bodies of the
// host (occupy, stir) and heat (one temperature per pixel in fine regions,
// one sum per cell elsewhere; see conduct).
//
// Storage coordinates are world coordinates + 1: the world is surrounded by a
// rock border, so that blocks and cells never need a bounds test.
#include "sbx_interne.h"

#include "rule.hpp"
#include "sandboxer/multiscale.h"
#include "sillage_pixels.hpp"
#include "volumes.hpp"

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <memory>
#include <new>
#include <cmath>
#include <numeric>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace {

using namespace sbx::multiscale;
enum { REGION = 64, CELL = 8, CELLS = REGION / CELL, PIXELS = REGION * REGION };
enum { COARSE_PERIOD = 8, CALM_LIMIT = 96, PROBATION = CALM_LIMIT - 16 };
// A fine region is promoted within MARGIN_IN regions of the focus and demoted
// beyond MARGIN_OUT, so that a camera moving back and forth does not thrash.
enum { MARGIN_IN = 1, MARGIN_OUT = 2 };
// Water level difference (in pixels of one cell) that starts a lateral
// transfer. Across the fine/coarse border the threshold exceeds one row of
// wandering surface pixels, otherwise the border would never rest.
enum { LEVEL_COARSE = 2, LEVEL_BORDER = 10 };
enum : std::uint8_t { K_UNIFORM = SBX_REGION_UNIFORM, K_FROZEN = SBX_REGION_FROZEN, K_COARSE = SBX_REGION_COARSE, K_FINE = SBX_REGION_FINE };
enum : std::uint8_t { F_CHANGED = 1, F_MOVED = 2 };
enum : std::int32_t { HEAT_UNIT = 256, DEFAULT_TEMPERATURE = 200 * HEAT_UNIT, HEAT_LIMIT = 30000 * HEAT_UNIT };
enum { HEAT_PERIOD = 16 };
// A region where no two neighbours differ by more than a hundredth of a
// degree stops conducting until something changes.
enum : std::int32_t { HEAT_REST = HEAT_UNIT / 10 };
// Matter that moves wakes conduction only in a region whose temperatures
// span a degree or more.
enum : std::int32_t { HEAT_MIX = 10 * HEAT_UNIT };
// Share of a temperature difference that crosses a pixel edge at each heat
// update, in sixteenths, for the less conductive of the two materials
// (indexed by material: air, water, sand, rock).
const int CONDUCTION[4] = {2, 6, 4, 6};
enum { FOCUS_ALL, FOCUS_CENTRE, FOCUS_NONE, FOCUS_HOST };

// ---- storage of a region ----
// Per 8 x 8 cell: pixels of sand, water and rock, and for each side the mask
// of its non-rock pixels (matter passes between two cells only where both
// sides are open).
struct Summary {
    std::uint8_t sand[CELLS * CELLS], water[CELLS * CELLS], rock[CELLS * CELLS];
    std::uint8_t left[CELLS * CELLS], right[CELLS * CELLS], up[CELLS * CELLS], down[CELLS * CELLS];
};

struct Region {
    std::unique_ptr<std::uint8_t[]> pixels;   // FINE
    std::unique_ptr<Summary> summary;         // FROZEN, COARSE
    std::unique_ptr<std::uint64_t[]> rockRows; // COARSE with partly rocky cells: one bit per pixel
    std::vector<std::uint8_t> runs;           // FROZEN: (length, material) pairs
    std::uint32_t stamp = 0;                  // step + 1 of the last fine step that processed it
    std::atomic<std::uint8_t> flags{0};       // F_* raised during a fine step
    std::uint8_t kind = K_UNIFORM, uniform = ROCK, calm = 0;
    std::uint16_t bodies = 0;                 // pixels held by the host's bodies: the region stays fine
    std::uint32_t seenTick = 0;               // basin levelling: cells visited in this round
    std::uint64_t seen = 0;
    bool inBasin = false;
    bool cutHeld = false;                     // fine because of a cell cut in two beside it (cutPair), until it rests
    std::uint32_t summaryTick = 0;            // FINE: `summary` counts the pixels as they are during this basin levelling
    // Heat, in units of 1/256 of a tenth of a degree. One value for the whole
    // region, or one per pixel (FINE), or one sum per cell (the other levels).
    std::int32_t temperature = DEFAULT_TEMPERATURE;
    std::unique_ptr<std::int32_t[]> temps, cellHeat;
    std::uint8_t heatWake = 0;
    std::int32_t heatSpan = 0;                // highest minus lowest pixel at its last turn of conduction
    bool inThermal = false;
    bool inAwake = false, inCoarse = false, inStray = false;
};

struct Info {
    int sand = 0, water = 0, rock = CELL * CELL;
    std::uint8_t left = 0, right = 0, up = 0, down = 0;
    int space() const { return CELL * CELL - rock - sand - water; }
    int level() const { return rock + sand + water; }
};

void summarize(const std::uint8_t* px, Summary& s) {
    for (int cy = 0; cy < CELLS; ++cy)
        for (int cx = 0; cx < CELLS; ++cx) {
            const int c = cy * CELLS + cx;
            int sand = 0, water = 0, rock = 0;
            unsigned left = 0, right = 0, up = 0, down = 0;
            for (int y = 0; y < CELL; ++y) {
                const std::uint8_t* row = px + (cy * CELL + y) * REGION + cx * CELL;
                for (int x = 0; x < CELL; ++x) {
                    sand += row[x] == SAND;
                    water += row[x] == WATER;
                    rock += row[x] == ROCK;
                }
                left |= unsigned(row[0] != ROCK) << y;
                right |= unsigned(row[CELL - 1] != ROCK) << y;
            }
            const std::uint8_t* top = px + cy * CELL * REGION + cx * CELL;
            const std::uint8_t* bottom = top + (CELL - 1) * REGION;
            for (int x = 0; x < CELL; ++x) {
                up |= unsigned(top[x] != ROCK) << x;
                down |= unsigned(bottom[x] != ROCK) << x;
            }
            s.sand[c] = std::uint8_t(sand); s.water[c] = std::uint8_t(water); s.rock[c] = std::uint8_t(rock);
            s.left[c] = std::uint8_t(left); s.right[c] = std::uint8_t(right);
            s.up[c] = std::uint8_t(up); s.down[c] = std::uint8_t(down);
        }
}

void encodeRuns(const std::uint8_t* px, std::vector<std::uint8_t>& runs) {
    runs.clear();
    for (int i = 0; i < PIXELS;) {
        int n = 1;
        while (i + n < PIXELS && n < 255 && px[i + n] == px[i]) ++n;
        runs.push_back(std::uint8_t(n));
        runs.push_back(px[i]);
        i += n;
    }
    runs.shrink_to_fit();
}

void decodeRuns(const std::vector<std::uint8_t>& runs, std::uint8_t* px) {
    int i = 0;
    for (std::size_t k = 0; k + 1 < runs.size(); k += 2) {
        std::memset(px + i, runs[k + 1], runs[k]);
        i += runs[k];
    }
}

// Pixels of a cell are bits: bit y * 8 + x.
// The pixels of `within` connected to `seeds` by their sides.
std::uint64_t spread(std::uint64_t seeds, std::uint64_t within) {
    std::uint64_t reached = seeds & within, before;
    do {
        before = reached;
        reached |= (reached << 8 | reached >> 8 | (reached << 1 & 0xfefefefefefefefeull) | (reached >> 1 & 0x7f7f7f7f7f7f7f7full)) & within;
    } while (reached != before);
    return reached;
}
// The pixels of the next cell in direction d (up, left, right, down) that touch the pixels `reached` of a cell.
std::uint64_t across(std::uint64_t reached, int d) {
    return d == 0 ? (reached & 0xffull) << 56 : d == 1 ? (reached & 0x0101010101010101ull) << 7
         : d == 2 ? (reached & 0x8080808080808080ull) >> 7 : reached >> 56;
}

// Does a wall cut a cell of these pixels in two? Amounts per cell cannot
// tell the two sides apart: a region with such a cell keeps exact pixels
// (frozen at rest, fine otherwise) and is never stored as amounts.
bool cutBits(std::uint64_t open) { return open && spread(open & (~open + 1), open) != open; }
bool cut(const std::uint8_t* px) {
    for (int cy = 0; cy < CELLS; ++cy)
        for (int cx = 0; cx < CELLS; ++cx) {
            std::uint64_t open = 0;
            for (int y = 0; y < CELL; ++y)
                for (int x = 0; x < CELL; ++x) open |= std::uint64_t(px[(cy * CELL + y) * REGION + cx * CELL + x] != ROCK) << (y * CELL + x);
            if (cutBits(open)) return true;
        }
    return false;
}

struct Range { int x0, y0, x1, y1; }; // regions, x1 and y1 excluded
struct AirStep { int distance, cell; std::uint64_t reached; }; // search of airEscapes

class World {
public:
    World(int width, int height, std::uint32_t seed, const int* values)
        : w_(width), h_(height), nx_((width + 2 + REGION - 1) / REGION), ny_((height + 2 + REGION - 1) / REGION),
          seed_(seed), regions_(std::size_t(nx_) * std::size_t(ny_)) {
        if (values) {
            focusMode_ = std::clamp(values[0], 0, int(FOCUS_HOST));
            sleep_ = values[1] != 1;
            level_ = values[2] != 1;
        }
    }

    // Loads the initial materials region by region, one row of regions
    // behind, so that the blocks that straddle two regions can be tested.
    // A region of the focus starts fine. Elsewhere a region at rest under
    // the pixel rule is kept exact; any other is exact too until the first
    // step (the host may place its bodies before), then becomes coarse.
    void load(sbx_multiscale_source source, void* user) {
        focusRanges(want_, MARGIN_IN);
        focusRanges(keep_, MARGIN_OUT);
        focusDirty_ = false;
        std::vector<std::uint8_t> previous(std::size_t(nx_) * PIXELS), current(std::size_t(nx_) * PIXELS), part(PIXELS);
        std::vector<std::uint8_t> unsettledPrevious(nx_), unsettledCurrent(nx_);
        const auto unsettled = [](std::uint8_t a, std::uint8_t b, std::uint8_t c, std::uint8_t d) {
            return UNSETTLED[a | b << 2 | c << 4 | d << 6] != 0;
        };
        const auto store = [&](int ry, const std::vector<std::uint8_t>& row, const std::vector<std::uint8_t>& flags) {
            for (int rx = 0; rx < nx_; ++rx) {
                const int i = ry * nx_ + rx;
                const std::uint8_t* px = row.data() + std::size_t(rx) * PIXELS;
                Region& r = regions_[i];
                if (inside(want_, rx, ry)) {
                    r.pixels.reset(new std::uint8_t[PIXELS]);
                    std::memcpy(r.pixels.get(), px, PIXELS);
                    r.kind = K_FINE;
                    r.calm = CALM_LIMIT;
                    wakeFine(i, 0);
                    wakeCoarse(i);
                } else {
                    compress(i, px);
                    if (flags[rx]) fresh_.push_back(i);
                }
            }
        };
        const int e = REGION - 1;
        for (int ry = 0; ry < ny_; ++ry) {
            std::fill(unsettledCurrent.begin(), unsettledCurrent.end(), std::uint8_t(0));
            for (int rx = 0; rx < nx_; ++rx) {
                std::uint8_t* px = current.data() + std::size_t(rx) * PIXELS;
                std::memset(px, ROCK, PIXELS);
                // World rectangle covered by this region (storage = world + 1).
                const int x0 = std::max(rx * REGION - 1, 0), y0 = std::max(ry * REGION - 1, 0);
                const int x1 = std::min((rx + 1) * REGION - 1, w_), y1 = std::min((ry + 1) * REGION - 1, h_);
                if (x0 < x1 && y0 < y1) {
                    source(user, x0, y0, x1 - x0, y1 - y0, part.data());
                    for (int y = y0; y < y1; ++y) {
                        std::uint8_t* out = px + (y + 1 - ry * REGION) * REGION + (x0 + 1 - rx * REGION);
                        const std::uint8_t* in = part.data() + std::size_t(y - y0) * (x1 - x0);
                        for (int x = 0; x < x1 - x0; ++x) out[x] = in[x] < SBX_MATERIAL_COUNT ? in[x] : std::uint8_t(AIR);
                    }
                }
                bool moving = false; // blocks inside the region, both phases
                for (int phase = 0; phase < 2 && !moving; ++phase)
                    for (int y = phase; y + 1 < REGION && !moving; y += 2)
                        for (int x = phase; x + 1 < REGION; x += 2) {
                            const std::uint8_t* q = px + y * REGION + x;
                            if (unsettled(q[0], q[1], q[REGION], q[REGION + 1])) { moving = true; break; }
                        }
                unsettledCurrent[rx] |= moving;
            }
            for (int rx = 0; rx < nx_; ++rx) {
                const std::uint8_t* px = current.data() + std::size_t(rx) * PIXELS;
                const std::uint8_t* right = rx + 1 < nx_ ? px + PIXELS : nullptr;
                const std::uint8_t* up = ry > 0 ? previous.data() + std::size_t(rx) * PIXELS : nullptr;
                const std::uint8_t* upRight = up && right ? up + PIXELS : nullptr;
                if (right)
                    for (int y = 1; y < e; y += 2)
                        if (unsettled(px[y * REGION + e], right[y * REGION], px[(y + 1) * REGION + e], right[(y + 1) * REGION]))
                            unsettledCurrent[rx] = unsettledCurrent[rx + 1] = 1;
                if (up)
                    for (int x = 1; x < e; x += 2)
                        if (unsettled(up[e * REGION + x], up[e * REGION + x + 1], px[x], px[x + 1]))
                            unsettledPrevious[rx] = unsettledCurrent[rx] = 1;
                if (up && unsettled(up[e * REGION + e], upRight ? upRight[e * REGION] : std::uint8_t(ROCK), px[e],
                                    right ? right[0] : std::uint8_t(ROCK))) {
                    unsettledPrevious[rx] = unsettledCurrent[rx] = 1;
                    if (right) unsettledPrevious[rx + 1] = unsettledCurrent[rx + 1] = 1;
                }
            }
            if (ry > 0) store(ry - 1, previous, unsettledPrevious);
            previous.swap(current);
            unsettledPrevious.swap(unsettledCurrent);
        }
        store(ny_ - 1, previous, unsettledPrevious);
    }

    bool setFocus(const sbx_focus* rects, int count) {
        hostFocus_.assign(rects, rects + count);
        focusMode_ = FOCUS_HOST;
        focusDirty_ = true;
        return true;
    }

    void step(int steps) {
        for (int i = 0; i < steps; ++i) {
            if (step_ % COARSE_PERIOD == 0) {
                updateLevels();
                if (!fresh_.empty()) { // loaded while matter could move, and still outside the focus
                    for (int f : fresh_) {
                        makeCoarse(f);
                        if (regions_[f].kind == K_FINE) wakeFine(f, 0); // in the focus by now, or a wall cuts one of its cells
                        wakeCoarse(f);
                    }
                    fresh_ = {};
                }
                coarseUpdate();
            }
            if (step_ % HEAT_PERIOD == 0) lastThermal_ = 0; // regions of the four turns of a period
            if (step_ % (HEAT_PERIOD / 4) == 0) conduct();
            fineStep();
        }
    }

    void deposit(int x, int y, int radius, int material) {
        if (material != WATER && material != SAND && material != ROCK) return;
        if (radius < 0) return;
        const std::int64_t r2 = std::int64_t(radius) * radius;
        const int y0 = int(std::max<std::int64_t>(std::int64_t(y) - radius, 0)), y1 = int(std::min<std::int64_t>(std::int64_t(y) + radius, h_ - 1));
        const int x0 = int(std::max<std::int64_t>(std::int64_t(x) - radius, 0)), x1 = int(std::min<std::int64_t>(std::int64_t(x) + radius, w_ - 1));
        for (int py = y0; py <= y1; ++py)
            for (int px = x0; px <= x1; ++px) {
                const std::int64_t dx = std::int64_t(px) - x, dy = std::int64_t(py) - y;
                if (dx * dx + dy * dy > r2) continue;
                const int sx = px + 1, sy = py + 1, i = (sy / REGION) * nx_ + sx / REGION;
                Region& r = regions_[i];
                if (r.kind != K_FINE) {
                    if (r.kind == K_UNIFORM && r.uniform != AIR) continue;
                    promote(i);
                    if (!r.inStray) { r.inStray = true; stray_.push_back(i); }
                }
                std::uint8_t& p = r.pixels[(sy % REGION) * REGION + sx % REGION];
                if (p != AIR) continue;
                p = std::uint8_t(material);
                wakeFine(i, 0);
                wakeCoarse(i);
            }
    }

    void readRegion(int x, int y, int width, int height, std::uint8_t* out) const {
        std::vector<std::uint8_t> px(PIXELS);
        std::memset(out, ROCK, std::size_t(width) * std::size_t(height));
        // Storage rectangle, clipped to the stored regions.
        const std::int64_t sx0 = std::max<std::int64_t>(std::int64_t(x) + 1, 0), sy0 = std::max<std::int64_t>(std::int64_t(y) + 1, 0);
        const std::int64_t sx1 = std::min<std::int64_t>(std::int64_t(x) + 1 + width, std::int64_t(nx_) * REGION);
        const std::int64_t sy1 = std::min<std::int64_t>(std::int64_t(y) + 1 + height, std::int64_t(ny_) * REGION);
        if (sx0 >= sx1 || sy0 >= sy1) return;
        for (int ry = int(sy0 / REGION); ry <= int((sy1 - 1) / REGION); ++ry)
            for (int rx = int(sx0 / REGION); rx <= int((sx1 - 1) / REGION); ++rx) {
                const Region& r = regions_[ry * nx_ + rx];
                const std::uint8_t* src = r.pixels.get();
                if (r.kind != K_FINE) { materialize(r, px.data()); src = px.data(); }
                const int ax0 = int(std::max<std::int64_t>(sx0, std::int64_t(rx) * REGION)), ax1 = int(std::min<std::int64_t>(sx1, std::int64_t(rx + 1) * REGION));
                const int ay0 = int(std::max<std::int64_t>(sy0, std::int64_t(ry) * REGION)), ay1 = int(std::min<std::int64_t>(sy1, std::int64_t(ry + 1) * REGION));
                for (int sy = ay0; sy < ay1; ++sy)
                    std::memcpy(out + std::size_t(sy - 1 - y) * width + (ax0 - 1 - x),
                                src + (sy - ry * REGION) * REGION + (ax0 - rx * REGION), std::size_t(ax1 - ax0));
            }
        // Pixels held by the host's bodies (sorted by row, then column).
        for (auto it = std::lower_bound(body_.begin(), body_.end(), pack(0, int(sy0))); it != body_.end() && unpackY(*it) < sy1; ++it) {
            const int sx = unpackX(*it), sy = unpackY(*it);
            if (sx >= sx0 && sx < sx1) out[std::size_t(sy - 1 - y) * width + (sx - 1 - x)] = SBX_BODY;
        }
    }

    void shades(std::uint8_t* out) const {
        for (int y = 0; y < h_; ++y)
            for (int x = 0; x < w_; ++x) {
                const Region& r = regions_[((y + 1) / REGION) * nx_ + (x + 1) / REGION];
                out[std::size_t(y) * w_ + x] = r.kind == K_FINE ? 255 : r.kind == K_COARSE ? 170 : 205;
            }
    }

    int inspect(int x, int y, SbxPixel* pixel) const {
        if (x < 0 || y < 0 || x >= w_ || y >= h_) return 0;
        std::uint8_t m = pixelAt(x + 1, y + 1);
        const Region& r = regions_[regionOfPixel(x + 1, y + 1)];
        if (r.kind == K_COARSE) readRegion(x, y, 1, 1, &m); // amounts per cell: as read_materials lays them out
        else if (m == ROCK && r.bodies && std::binary_search(body_.begin(), body_.end(), pack(x + 1, y + 1))) m = SBX_BODY;
        const int tenths = int(std::floor(double(temperatureAt(x + 1, y + 1)) / HEAT_UNIT + 0.5));
        *pixel = SbxPixel{m, 1, std::int16_t(std::clamp(tenths, -32768, 32767)), 0, 0};
        return 1;
    }

    // ---- heat ----
    // Temperatures of a rectangle, in tenths of a degree. Outside the fine
    // zone a pixel reads as the mean of its cell.
    void readTemperature(int x, int y, int width, int height, std::int16_t* out) const {
        for (int row = 0; row < height; ++row)
            for (int col = 0; col < width; ++col) {
                const std::int64_t wx = std::int64_t(x) + col, wy = std::int64_t(y) + row;
                int tenths = DEFAULT_TEMPERATURE / HEAT_UNIT;
                if (wx >= 0 && wy >= 0 && wx < w_ && wy < h_) tenths = int(std::floor(double(temperatureAt(int(wx) + 1, int(wy) + 1)) / HEAT_UNIT + 0.5));
                out[std::size_t(row) * width + col] = std::int16_t(std::clamp(tenths, -32768, 32767));
            }
    }

    // Adds heat to one pixel: `tenths` tenths of a degree for that pixel (the
    // same amount spread over its cell outside the fine zone). Refused when
    // the pixel would leave -3000..+3000 degrees.
    int addHeat(int x, int y, int tenths) {
        if (x < 0 || y < 0 || x >= w_ || y >= h_) return 0;
        const int sx = x + 1, sy = y + 1, i = regionOfPixel(sx, sy);
        Region& r = regions_[i];
        const std::int64_t add = std::int64_t(tenths) * HEAT_UNIT;
        if (std::abs(temperatureAt(sx, sy) + add) > HEAT_LIMIT) return 0;
        if (r.kind == K_FINE) {
            ensureTemps(i);
            r.temps[(sy % REGION) * REGION + sx % REGION] += std::int32_t(add);
            r.heatWake = 2;
            r.heatSpan = HEAT_MIX; // unknown until its next turn
        } else {
            if (!r.cellHeat) {
                r.cellHeat.reset(new std::int32_t[CELLS * CELLS]);
                std::fill(r.cellHeat.get(), r.cellHeat.get() + CELLS * CELLS, r.temperature * (CELL * CELL));
            }
            r.cellHeat[((sy % REGION) / CELL) * CELLS + (sx % REGION) / CELL] += std::int32_t(add);
        }
        return 1;
    }

    // Sum of the temperatures of all pixels (rock border of the storage
    // included), in 1/256 of a tenth of a degree: constant without addHeat.
    std::int64_t heat() const {
        std::int64_t total = 0;
        for (const Region& r : regions_) {
            if (r.temps) total = std::accumulate(r.temps.get(), r.temps.get() + PIXELS, total);
            else if (r.cellHeat) total = std::accumulate(r.cellHeat.get(), r.cellHeat.get() + CELLS * CELLS, total);
            else total += std::int64_t(r.temperature) * PIXELS;
        }
        return total;
    }

    // Initial temperatures (tenths of a degree, one per pixel of the world).
    // The rock border of the storage takes the temperature of the nearest pixel.
    void loadTemperature(const std::int16_t* field) {
        std::unique_ptr<std::int32_t[]> t(new std::int32_t[PIXELS]);
        for (int i = 0; i < int(regions_.size()); ++i) {
            Region& r = regions_[i];
            const int rx = i % nx_, ry = i / nx_;
            for (int y = 0; y < REGION; ++y) {
                const std::size_t wy = std::size_t(std::clamp(ry * REGION + y - 1, 0, h_ - 1));
                for (int x = 0; x < REGION; ++x)
                    t[y * REGION + x] = std::int32_t(std::clamp<int>(field[wy * w_ + std::size_t(std::clamp(rx * REGION + x - 1, 0, w_ - 1))], -30000, 30000)) * HEAT_UNIT;
            }
            if (std::count(t.get(), t.get() + PIXELS, t[0]) == PIXELS) {
                r.temperature = t[0];
            } else if (r.kind == K_FINE) {
                ensureTemps(i);
                std::copy(t.get(), t.get() + PIXELS, r.temps.get());
            } else {
                r.cellHeat.reset(new std::int32_t[CELLS * CELLS]());
                for (int p = 0; p < PIXELS; ++p) r.cellHeat[((p / REGION) / CELL) * CELLS + (p % REGION) / CELL] += t[p];
            }
        }
        heatWork_.resize(regions_.size());
        std::iota(heatWork_.begin(), heatWork_.end(), 0);
        syncTemps(heatWork_);
    }

    std::int64_t mass(int material) const {
        std::int64_t total = 0;
        for (const Region& r : regions_) {
            if (r.kind == K_UNIFORM) total += r.uniform == material ? PIXELS : 0;
            else if (r.kind == K_FINE) total += std::count(r.pixels.get(), r.pixels.get() + PIXELS, std::uint8_t(material));
            else {
                const std::uint8_t* counts = material == SAND ? r.summary->sand : r.summary->water;
                for (int c = 0; c < CELLS * CELLS; ++c) total += counts[c];
            }
        }
        return total;
    }

    sbx_multiscale_stats stats() const {
        sbx_multiscale_stats s{};
        s.regions = std::int64_t(regions_.size());
        s.bytes = std::int64_t(sizeof *this + regions_.size() * sizeof(Region));
        for (const Region& r : regions_) {
            if (r.kind == K_UNIFORM) ++s.uniform;
            else if (r.kind == K_FROZEN) ++s.frozen;
            else if (r.kind == K_COARSE) ++s.coarse;
            else ++s.fine;
            if (r.pixels) s.bytes += PIXELS;
            if (r.summary) s.bytes += sizeof(Summary);
            if (r.rockRows) s.bytes += REGION * sizeof(std::uint64_t);
            s.bytes += std::int64_t(r.runs.capacity());
            if (r.temps) s.bytes += PIXELS * std::int64_t(sizeof(std::int32_t));
            if (r.cellHeat) s.bytes += CELLS * CELLS * std::int64_t(sizeof(std::int32_t));
        }
        s.fine_awake = lastFine_;
        s.coarse_awake = lastCoarse_;
        s.heat = heat();
        s.heat_awake = lastThermal_;
        return s;
    }

    void statistics(char* text, int size) const {
        const sbx_multiscale_stats s = stats();
        std::snprintf(text, std::size_t(size), "fines %lld (%lld actives) ; grossieres %lld (%lld) ; gelees %lld ; uniformes %lld ; %lld Ko",
                      (long long)s.fine, (long long)s.fine_awake, (long long)s.coarse, (long long)s.coarse_awake,
                      (long long)s.frozen, (long long)s.uniform, (long long)(s.bytes / 1024));
    }

    int setting(int index, int value) {
        if (index == 0) {
            if (value >= 0 && value <= FOCUS_HOST && value != focusMode_) { focusMode_ = value; focusDirty_ = true; }
            return focusMode_;
        }
        if (index == 1) {
            if (value == 0 || value == 1) sleep_ = value == 0;
            return sleep_ ? 0 : 1;
        }
        if (index == 2) {
            if (value == 0 && !level_) { // what rested without levelling is examined again
                basinAll_ = true;
                basin_.active = false;
            }
            if (value == 0 || value == 1) level_ = value == 0;
            return level_ ? 0 : 1;
        }
        return -1;
    }

    // Replaces the union of the host's bodies. The water and the sand in the
    // pixels the bodies enter move as in the other pixel engines (common
    // volumes.hpp): within their own sheet of water, to the free surface or
    // to the pixels the bodies leave; nothing crosses a wall. Returns 0, with
    // nothing changed, when some matter has no place.
    //
    // Bodies far from each other are handled in groups. Each group has its
    // own window, widened when its pose is refused; the windows never share a
    // pixel, so the groups are planned one after the other on the same world
    // and written together once every one of them is accepted. The searches
    // read the regions outside the fine zone without changing them: they
    // become fine only when the pose is accepted.
    int occupy(const sbx_span* spans, int count) {
        std::vector<SbxBande> wanted; // clipped to the world first: the host may pass any coordinates
        for (int k = 0; k < count; ++k) {
            SbxBande b = spans[k];
            if (b.y < 0 || b.y >= h_ || std::max(b.x0, 0) >= std::min(b.x1, w_)) continue;
            b.x0 = std::max(b.x0, 0);
            b.x1 = std::min(b.x1, w_);
            wanted.push_back(b);
        }
        if (wanted.empty() && body_.empty()) return 1;
        struct Forget { // the regions read through peek are kept for one call only
            World& world;
            ~Forget() { world.peeked_.clear(); world.peekRegions_.clear(); }
        } forget{*this};
        try {
            groupBodies(wanted);
            bool change = false;
            for (std::size_t g = 0; g < groups_.size(); ++g) {
                if (groups_[g]->dead) continue;
                if (!planGroup(*groups_[g])) {
                    // A solver that took its new pose no longer matches body_. The refused
                    // group is given back too: its window was widened as far as it goes.
                    const Group* refused = groups_[g].get();
                    groups_.erase(std::remove_if(groups_.begin(), groups_.end(), [&](const std::unique_ptr<Group>& group) {
                        return group.get() == refused || group->dead || !group->built || (group->planned && group->solver.change);
                    }), groups_.end());
                    return 0;
                }
                change = change || groups_[g]->solver.change;
                keepGroup(*groups_[g]);
            }
            groups_.erase(std::remove_if(groups_.begin(), groups_.end(), [](const std::unique_ptr<Group>& group) {
                return group->dead || !group->built;
            }), groups_.end());
            if (!change) return 1;
            const auto region = [&](std::int64_t key) { return regionOfPixel(unpackX(key), unpackY(key)); };
            const auto at = [&](std::int64_t key) { return pixel(unpackX(key), unpackY(key)); };
            // Everything that can fail comes before the first pixel written.
            std::vector<int> touched;
            std::vector<std::int64_t> held;
            std::size_t pixels = 0;
            plans_.erase(std::remove_if(plans_.begin(), plans_.end(), [](const Plan& plan) { return !plan.live; }), plans_.end());
            for (const Plan& plan : plans_) pixels += plan.held.size();
            if (plans_.size() > 1) held.reserve(pixels);
            for (Plan& plan : plans_) {
                for (std::int64_t key : plan.out) touched.push_back(region(key));
                for (std::int64_t key : plan.in) touched.push_back(region(key));
                for (const auto& move : plan.moves) { touched.push_back(region(move.first)); touched.push_back(region(move.second)); }
                if (plans_.size() == 1) held.swap(plan.held); // already in order
                else held.insert(held.end(), plan.held.begin(), plan.held.end());
            }
            if (plans_.size() > 1) std::sort(held.begin(), held.end());
            std::sort(touched.begin(), touched.end());
            touched.erase(std::unique(touched.begin(), touched.end()), touched.end());
            for (int i : touched)
                if (regions_[i].kind != K_FINE) {
                    promote(i);
                    if (!regions_[i].inStray) { regions_[i].inStray = true; stray_.push_back(i); }
                }
            for (int i : touched) {
                wakeFine(i, 0);
                wakeCoarse(i);
                forNeighbours(i, [&](int n) { if (regions_[n].kind == K_FINE) wakeFine(n, 0); });
            }
            for (const Plan& plan : plans_) {
                for (std::int64_t key : plan.out) {
                    *at(key) = AIR;
                    --regions_[region(key)].bodies;
                }
                for (const auto& move : plan.moves) std::swap(*at(move.first), *at(move.second));
                for (std::int64_t key : plan.in) {
                    *at(key) = ROCK;
                    ++regions_[region(key)].bodies;
                }
            }
            body_.swap(held);
            return 1;
        } catch (...) {
            groups_.clear(); // the solvers are rebuilt from body_ at the next call
            throw;
        }
    }

    // A body moving through water pushes the surface ahead of it (same rule
    // as the other pixel engines). Only in the fine zone.
    void stir(const SbxContactEau& contact) {
        sbx::sillagePixels(w_, h_, contact,
            [&](int x, int y) {
                const std::uint8_t* q = pixel(x + 1, y + 1);
                return q ? int(*q) : int(ROCK);
            },
            [&](int x, int y, int nx, int ny) {
                std::swap(*pixel(x + 1, y + 1), *pixel(nx + 1, ny + 1));
                for (const int i : {regionOfPixel(x + 1, y + 1), regionOfPixel(nx + 1, ny + 1)}) {
                    wakeFine(i, 0);
                    wakeCoarse(i);
                }
            });
    }

    int width() const { return w_; }
    int height() const { return h_; }

private:
    enum {
        BODY_MARGIN = 192, BODY_MARGIN_MAX = 3072, BODY_NEIGHBOURHOOD = 2048,
        BODY_WINDOW = 1 << 24,  // pixels of one window, and of all the windows kept between two calls
        BODY_SINGLE = 1 << 20,  // bodies that fit in a window of this size are one group, without sorting them
        BODY_CELL = 8,          // bodies are sorted into groups by cells of 256 pixels
        BODY_APART = 256,       // two groups stay apart when this many pixels separate their boxes
        BODY_SLACK = 64,        // a kept window is used again while it holds the bodies and this margin
    };
    struct Box {
        int x0 = 1, y0 = 1, x1 = 0, y1 = 0; // inclusive
        bool empty() const { return x1 < x0; }
        void add(int x, int y) {
            if (empty()) { x0 = x1 = x; y0 = y1 = y; return; }
            x0 = std::min(x0, x); x1 = std::max(x1, x);
            y0 = std::min(y0, y); y1 = std::max(y1, y);
        }
        void add(const Box& other) {
            if (other.empty()) return;
            add(other.x0, other.y0);
            add(other.x1, other.y1);
        }
    };
    // World pixels: `cols` columns and h rows from (x, y). The solver sees
    // rows of w pixels, a power of two (pixel p of the window is column
    // p & (w - 1) of row p >> shift); the columns from `cols` on, and what
    // lies beyond the world, read as rock.
    struct Window {
        int x = 0, y = 0, w = 0, h = 0, shift = 0, cols = 0;
        std::int64_t area() const { return std::int64_t(w) * h; }
        bool meets(const Window& o) const { return cols > 0 && o.cols > 0 && x < o.x + o.cols && o.x < x + cols && y < o.y + o.h && o.y < y + h; }
        bool holds(const Window& o) const { return cols > 0 && x <= o.x && y <= o.y && x + cols >= o.x + o.cols && y + h >= o.y + o.h; }
        void add(const Window& o) {
            const int right = std::max(x + cols, o.x + o.cols), bottom = std::max(y + h, o.y + o.h);
            x = std::min(x, o.x);
            y = std::min(y, o.y);
            cols = right - x;
            h = bottom - y;
        }
        void stride() {
            shift = 0;
            while ((1 << shift) < cols) ++shift;
            w = 1 << shift;
        }
    };
    // What one group of bodies asks of the world, in storage pixels.
    struct Plan {
        std::vector<std::int64_t> out, in, held;
        std::vector<std::pair<std::int64_t, std::int64_t>> moves;
        bool live = true; // false once its group has joined another one
    };
    // Bodies near each other: their box, the spans the host asks for them,
    // the window their moves are searched in and its solver. The solver is
    // there (`built`) from the first search to the end of the call, and kept
    // for the next call while the kept windows fit in BODY_WINDOW.
    struct Group {
        Box box;
        std::vector<SbxBande> spans; // world coordinates
        Window win;
        sbx::DeplacementVolume solver;
        bool built = false, dead = false;
        bool planned = false; // in this call; its plan is then plans_[plan]
        std::size_t plan = 0;
    };
    Window around(const Box& box, int margin) const {
        Window win;
        win.x = int(std::max<std::int64_t>(std::int64_t(box.x0) - margin, 0));
        win.y = int(std::max<std::int64_t>(std::int64_t(box.y0) - margin, 0));
        win.cols = int(std::min<std::int64_t>(std::int64_t(box.x1) + margin + 1, w_)) - win.x;
        win.h = int(std::min<std::int64_t>(std::int64_t(box.y1) + margin + 1, h_)) - win.y;
        win.stride();
        return win;
    }
    // First window of a group: the usual margin, a small one when that is
    // too large, none (cols 0) when the bodies alone are too large.
    Window firstWindow(const Box& box) const {
        Window win = around(box, BODY_MARGIN);
        if (win.area() > BODY_WINDOW) win = around(box, BODY_SLACK);
        if (win.area() > BODY_WINDOW) win = Window{};
        return win;
    }
    // Sorts the spans asked and the pixels held into groups_, each with a
    // window, no two windows sharing a pixel. A window kept from the last
    // call is used again, with its solver, when it holds every body near it.
    void groupBodies(std::vector<SbxBande>& wanted) {
        struct Cluster { Box box; std::vector<SbxBande> spans; bool taken = false; };
        std::vector<Cluster> clusters;
        Box all;
        for (const SbxBande& b : wanted) { all.add(b.x0, b.y); all.add(b.x1 - 1, b.y); }
        for (std::int64_t key : body_) all.add(unpackX(key) - 1, unpackY(key) - 1);
        if (around(all, BODY_MARGIN).area() <= BODY_SINGLE) {
            clusters.emplace_back();
            clusters.back().box = all;
            clusters.back().spans.swap(wanted);
        } else {
            // Cells of 256 pixels that hold a body pixel; cells that touch, by a side or a corner, are one group.
            std::unordered_map<std::int64_t, int> cells;
            std::vector<int> parent;
            const auto find = [&](int i) {
                while (parent[i] != i) i = parent[i] = parent[parent[i]];
                return i;
            };
            const auto cell = [&](int cx, int cy) {
                const auto found = cells.emplace(std::int64_t(cy) << 32 | std::uint32_t(cx), int(parent.size()));
                if (found.second) parent.push_back(int(parent.size()));
                return found.first->second;
            };
            const auto mark = [&](int y, int x0, int x1) { // columns x0 to x1 - 1; returns one of its cells
                const int first = cell(x0 >> BODY_CELL, y >> BODY_CELL);
                for (int cx = (x0 >> BODY_CELL) + 1; cx <= (x1 - 1) >> BODY_CELL; ++cx) parent[find(cell(cx, y >> BODY_CELL))] = find(first);
                return first;
            };
            struct Run { int y, x0, x1, cell; };
            std::vector<Run> runs;
            std::vector<int> spanCell;
            for (const SbxBande& b : wanted) spanCell.push_back(mark(b.y, b.x0, b.x1));
            for (std::size_t k = 0; k < body_.size();) { // one run per row of pixels side by side
                std::size_t end = k + 1;
                while (end < body_.size() && body_[end] == body_[end - 1] + 1) ++end;
                Run run{unpackY(body_[k]) - 1, unpackX(body_[k]) - 1, unpackX(body_[end - 1]), 0};
                run.cell = mark(run.y, run.x0, run.x1);
                runs.push_back(run);
                k = end;
            }
            static const int side[4][2] = {{1, 0}, {-1, 1}, {0, 1}, {1, 1}};
            for (const auto& entry : cells) {
                const int cx = int(std::uint32_t(entry.first)), cy = int(entry.first >> 32);
                for (const auto& d : side) {
                    const auto next = cells.find(std::int64_t(cy + d[1]) << 32 | std::uint32_t(cx + d[0]));
                    if (next != cells.end()) parent[find(next->second)] = find(entry.second);
                }
            }
            std::vector<int> of(parent.size(), -1); // cluster of each root
            const auto cluster = [&](int id) -> Cluster& {
                int& c = of[find(id)];
                if (c < 0) { c = int(clusters.size()); clusters.emplace_back(); }
                return clusters[c];
            };
            for (std::size_t k = 0; k < wanted.size(); ++k) {
                Cluster& c = cluster(spanCell[k]);
                c.box.add(wanted[k].x0, wanted[k].y);
                c.box.add(wanted[k].x1 - 1, wanted[k].y);
                c.spans.push_back(wanted[k]);
            }
            for (const Run& run : runs) {
                Cluster& c = cluster(run.cell);
                c.box.add(run.x0, run.y);
                c.box.add(run.x1 - 1, run.y);
            }
        }
        std::vector<std::unique_ptr<Group>> kept;
        kept.swap(groups_);
        plans_.clear();
        const auto join = [](std::vector<SbxBande>& to, std::vector<SbxBande>& from) {
            if (to.empty()) to.swap(from);
            else to.insert(to.end(), from.begin(), from.end());
        };
        for (std::unique_ptr<Group>& old : kept) {
            Box box;
            bool fits = false;
            for (const Cluster& c : clusters) {
                const Window near = around(c.box, BODY_SLACK);
                if (!near.meets(old->win)) continue;
                fits = old->win.holds(near) && !c.taken;
                if (!fits) break;
                box.add(c.box);
            }
            // A window much larger than needed, left by a pose that had to search far, is given back.
            if (!fits || old->win.area() > 16 * std::int64_t(around(box, BODY_MARGIN).cols) * around(box, BODY_MARGIN).h) continue;
            old->box = box;
            old->planned = false;
            old->spans.clear();
            for (Cluster& c : clusters)
                if (!c.taken && around(c.box, BODY_SLACK).meets(old->win)) {
                    c.taken = true;
                    join(old->spans, c.spans);
                }
            groups_.push_back(std::move(old));
        }
        for (Cluster& c : clusters) {
            if (c.taken) continue;
            groups_.emplace_back(new Group);
            groups_.back()->box = c.box;
            groups_.back()->spans.swap(c.spans);
            groups_.back()->win = firstWindow(c.box);
        }
        // Windows that meet: a new one is cut back where its bodies are far
        // enough from the other group, else the two groups become one.
        const auto gap = [](int a0, int a1, int b0, int b1) { return std::max(b0 - a1, a0 - b1) - 1; }; // pixels between two intervals
        for (bool changed = true; changed;) {
            changed = false;
            for (std::size_t i = 0; i < groups_.size(); ++i)
                for (std::size_t j = i + 1; j < groups_.size(); ++j) {
                    Group* a = groups_[i].get();
                    Group* b = groups_[j].get();
                    if (a->dead || b->dead || !a->win.meets(b->win)) continue;
                    if (a->built) std::swap(a, b); // of the two, only b may be a kept window
                    changed = true;
                    const Box other = b->built ? Box{b->win.x, b->win.y, b->win.x + b->win.cols - 1, b->win.y + b->win.h - 1} : b->box;
                    const int gx = gap(a->box.x0, a->box.x1, other.x0, other.x1), gy = gap(a->box.y0, a->box.y1, other.y0, other.y1);
                    const int room = std::max(gx, gy), each = b->built ? room : room / 2;
                    if (each < (b->built ? int(BODY_SLACK) : BODY_APART / 2)) { // too close: one group, in a new window
                        a->box.add(b->box);
                        join(a->spans, b->spans);
                        a->win = firstWindow(a->box);
                        b->dead = true;
                        b->built = false;
                        b->solver = sbx::DeplacementVolume();
                        continue;
                    }
                    const auto cut = [](Window& win, int line, bool before, bool rows) {
                        // keeps the side of `line` where the box is: [.., line) when before, [line, ..) else
                        int& from = rows ? win.y : win.x;
                        int& size = rows ? win.h : win.cols;
                        if (before) size = std::min(size, line - from);
                        else { size -= std::max(line - from, 0); from = std::max(from, line); }
                    };
                    const bool rows = gy > gx;
                    const int a1 = rows ? a->box.y1 : a->box.x1;
                    const int b0 = rows ? other.y0 : other.x0, b1 = rows ? other.y1 : other.x1;
                    const bool before = a1 < b0; // a lies before b on that axis
                    if (b->built) cut(a->win, before ? b0 : b1 + 1, before, rows);
                    else {
                        const int line = before ? a1 + 1 + each : b1 + 1 + each;
                        cut(a->win, line, before, rows);
                        cut(b->win, line, !before, rows);
                        b->win.stride();
                    }
                    a->win.stride();
                }
        }
        groups_.erase(std::remove_if(groups_.begin(), groups_.end(), [](const std::unique_ptr<Group>& group) { return group->dead; }), groups_.end());
    }
    // Starts the solver of a group in its window and tells it the pixels the
    // bodies hold there.
    void buildGroup(Group& g) {
        g.solver = sbx::DeplacementVolume();
        g.solver.limite = BODY_NEIGHBOURHOOD;
        g.built = false;
        const Window& win = g.win;
        std::vector<SbxBande> held;
        auto it = std::lower_bound(body_.begin(), body_.end(), pack(win.x + 1, win.y + 1));
        for (int y = win.y; y < win.y + win.h && it != body_.end(); ++y) { // row by row: other groups may hold pixels of the same rows
            it = std::lower_bound(it, body_.end(), pack(win.x + 1, y + 1));
            const auto end = std::lower_bound(it, body_.end(), pack(win.x + win.cols + 1, y + 1));
            while (it != end) { // one span per run of pixels
                auto last = it + 1;
                while (last != end && *last == *(last - 1) + 1) ++last;
                held.push_back(SbxBande{y - win.y, unpackX(*it) - 1 - win.x, unpackX(*(last - 1)) - win.x, SBX_BANDE_FIXE});
                it = last;
            }
        }
        if (!held.empty()) {
            g.solver.volume.preparer(win.w, win.h, held.data(), int(held.size()), [](int) { return false; });
            g.solver.volume.terminer(true);
        }
        g.built = true;
    }
    // Gives a group a window with `margin` pixels around its bodies. The
    // groups whose windows are in the way join it. False, with nothing
    // changed, when that window would be too large.
    bool widenGroup(Group& g, int margin) {
        Window win = around(g.box, margin);
        if (g.built && g.win.holds(win)) return true;
        std::vector<Group*> joined;
        for (bool changed = true; changed;) {
            changed = false;
            for (const std::unique_ptr<Group>& other : groups_) {
                if (other.get() == &g || other->dead || !other->win.meets(win)) continue;
                if (std::find(joined.begin(), joined.end(), other.get()) != joined.end()) continue;
                joined.push_back(other.get());
                win.add(other->win);
                changed = true;
            }
        }
        win.stride();
        if (win.area() > BODY_WINDOW) return false;
        for (Group* other : joined) {
            g.box.add(other->box);
            g.spans.insert(g.spans.end(), other->spans.begin(), other->spans.end());
            other->dead = true;
            other->built = false;
            other->solver = sbx::DeplacementVolume();
            if (other->planned) plans_[other->plan].live = false;
        }
        g.win = win;
        g.built = false;
        g.solver = sbx::DeplacementVolume();
        return true;
    }
    // Plans the pose of one group and records what it asks of the world.
    // False when some matter has no place.
    bool planGroup(Group& g) {
        std::vector<SbxBande> local;
        bool again = false, acceptUnder = false;
        for (int margin = BODY_MARGIN;; margin *= 4) {
            if (margin != BODY_MARGIN && !widenGroup(g, margin)) {
                if (!again) return false; // refused in the widest window there can be
                acceptUnder = true;       // no taller window can be made: the plan of the last one is taken as it was
            }
            if (!g.win.cols) return false;
            if (!g.built) buildGroup(g);
            const Window win = g.win;
            peekX_ = (win.x + 1) >> 6;
            peekY_ = win.y >> 6; // from the row above the window
            peekWidth_ = ((win.x + win.cols) >> 6) - peekX_ + 1;
            peekRegions_.assign(std::size_t(peekWidth_) * std::size_t(((win.y + win.h) >> 6) - peekY_ + 1), nullptr);
            local.clear();
            for (SbxBande b : g.spans) {
                b.y -= win.y;
                b.x0 -= win.x;
                b.x1 -= win.x;
                local.push_back(b);
            }
            const auto read = [&](int p) {
                const int column = p & (win.w - 1);
                return column < win.cols ? int(peek(win.x + column + 1, win.y + (p >> win.shift) + 1)) : int(ROCK);
            };
            const auto rock = [&](int p) { return read(p) == ROCK; };
            const bool whole = win.x == 0 && win.y == 0 && win.cols >= w_ && win.h >= h_;
            const bool last = whole || margin >= BODY_MARGIN_MAX || acceptUnder;
            if (g.solver.preparer(win.w, win.h, local.data(), int(local.size()), read, rock, [](bool possible) { return possible; })) {
                // The top row of the window passes for a free surface. Water taken there
                // while more water lies above would leave a bubble inside the sheet: the
                // pose is planned again in a taller window (the widest one is kept as it is).
                bool under = false;
                if (win.y > 0 && !last)
                    for (const auto& move : g.solver.mouvements)
                        under = under || (move.first < win.w && peek(win.x + move.first + 1, win.y) == WATER);
                if (!under) break;
                g.built = false; // the solver holds the pose: it starts again from body_
                again = true;
                continue;
            }
            if (last) return false;
        }
        const Window win = g.win;
        const auto key = [&](int p) { return pack(win.x + (p & (win.w - 1)) + 1, win.y + (p >> win.shift) + 1); };
        g.planned = true;
        g.plan = plans_.size();
        plans_.emplace_back();
        Plan& plan = plans_.back();
        plan.held.reserve(g.solver.volume.pixels().size());
        for (int p : g.solver.volume.pixels()) plan.held.push_back(key(p));
        if (g.solver.change) {
            for (int p : g.solver.volume.sorties) plan.out.push_back(key(p));
            for (int p : g.solver.volume.entrees) plan.in.push_back(key(p));
            for (const auto& move : g.solver.mouvements) plan.moves.emplace_back(key(move.first), key(move.second));
        }
        return true;
    }
    // After its plan is recorded, a group keeps its solver for the next call
    // only while the windows kept so far fit in BODY_WINDOW.
    void keepGroup(Group& g) {
        std::int64_t kept = 0;
        for (const std::unique_ptr<Group>& other : groups_)
            if (other->built && !other->dead) kept += other->win.area();
        if (kept <= BODY_WINDOW) return;
        g.built = false;
        g.solver = sbx::DeplacementVolume();
    }
    // Material at storage coordinates, whatever the level of the region,
    // for the searches of occupy (they read the same pixels many times).
    // Outside the fine zone the pixels are those the region would get if it
    // became fine now; beyond the world, rock. The regions of the window are
    // found once per call (peekRegions_, emptied by occupy).
    std::uint8_t peek(int sx, int sy) {
        const std::uint8_t*& px = peekRegions_[std::size_t(((sy >> 6) - peekY_) * peekWidth_ + ((sx >> 6) - peekX_))];
        if (!px) px = peekRegion(sx >> 6, sy >> 6);
        return px[(sy & (REGION - 1)) * REGION + (sx & (REGION - 1))];
    }
    const std::uint8_t* peekRegion(int rx, int ry) {
        static const struct Blocks {
            std::uint8_t of[4][PIXELS];
            Blocks() { for (int m = 0; m < 4; ++m) std::memset(of[m], m, PIXELS); }
        } uniform;
        if (rx >= nx_ || ry >= ny_) return uniform.of[ROCK];
        const int i = ry * nx_ + rx;
        const Region& r = regions_[i];
        if (r.kind == K_FINE) return r.pixels.get();
        if (r.kind == K_UNIFORM) return uniform.of[r.uniform & 3];
        std::unique_ptr<std::uint8_t[]>& px = peeked_[i];
        if (!px) {
            px.reset(new std::uint8_t[PIXELS]);
            materialize(r, px.get());
        }
        return px.get();
    }

    // Storage pixel packed so that sorting gives rows, then columns.
    static std::int64_t pack(int sx, int sy) { return std::int64_t(sy) << 32 | std::uint32_t(sx); }
    static int unpackX(std::int64_t key) { return int(std::uint32_t(key)); }
    static int unpackY(std::int64_t key) { return int(key >> 32); }
    int regionOfPixel(int sx, int sy) const { return (sy / REGION) * nx_ + sx / REGION; }
    // Pixel of a fine region, or null anywhere else.
    std::uint8_t* pixel(int sx, int sy) {
        if (sx < 0 || sy < 0 || sx >= nx_ * REGION || sy >= ny_ * REGION) return nullptr;
        Region& r = regions_[regionOfPixel(sx, sy)];
        return r.kind == K_FINE ? r.pixels.get() + (sy % REGION) * REGION + sx % REGION : nullptr;
    }

    // ---- representation changes (all exact in mass) ----
    void materialize(const Region& r, std::uint8_t* px) const {
        switch (r.kind) {
        case K_UNIFORM: std::memset(px, r.uniform, PIXELS); break;
        case K_FROZEN: decodeRuns(r.runs, px); break;
        case K_FINE: std::memcpy(px, r.pixels.get(), PIXELS); break;
        default: {
            // Each cell is filled from the bottom: sand, then water, then air.
            const Summary& s = *r.summary;
            for (int cy = 0; cy < CELLS; ++cy)
                for (int cx = 0; cx < CELLS; ++cx) {
                    const int c = cy * CELLS + cx;
                    int sand = s.sand[c], water = s.water[c];
                    for (int y = CELL - 1; y >= 0; --y) {
                        const int py = cy * CELL + y;
                        std::uint8_t* row = px + py * REGION + cx * CELL;
                        for (int x = 0; x < CELL; ++x) {
                            const bool rock = r.rockRows ? ((r.rockRows[py] >> (cx * CELL + x)) & 1u) != 0 : s.rock[c] != 0;
                            if (rock) row[x] = ROCK;
                            else if (sand) { row[x] = SAND; --sand; }
                            else if (water) { row[x] = WATER; --water; }
                            else row[x] = AIR;
                        }
                    }
                }
        }
        }
    }

    // Stores pixels at rest: uniform when possible, otherwise frozen.
    void compress(int i, const std::uint8_t* px) {
        Region& r = regions_[i];
        r.pixels.reset();
        r.rockRows.reset();
        if (std::count(px, px + PIXELS, px[0]) == PIXELS) {
            r.kind = K_UNIFORM;
            r.uniform = px[0];
            r.summary.reset();
            r.runs = {};
            return;
        }
        if (!r.summary) r.summary.reset(new Summary);
        summarize(px, *r.summary);
        encodeRuns(px, r.runs);
        r.kind = K_FROZEN;
    }

    // Stores pixels as amounts per cell.
    void coarsen(int i, const std::uint8_t* px) {
        Region& r = regions_[i];
        if (!r.summary) r.summary.reset(new Summary);
        summarize(px, *r.summary);
        bool partial = false;
        for (int c = 0; c < CELLS * CELLS; ++c) partial |= r.summary->rock[c] != 0 && r.summary->rock[c] != CELL * CELL;
        r.rockRows.reset();
        if (partial) {
            r.rockRows.reset(new std::uint64_t[REGION]);
            for (int y = 0; y < REGION; ++y) {
                std::uint64_t bits = 0;
                for (int x = 0; x < REGION; ++x) bits |= std::uint64_t(px[y * REGION + x] == ROCK) << x;
                r.rockRows[y] = bits;
            }
        }
        r.runs = {};
        r.pixels.reset();
        r.kind = K_COARSE;
    }

    // Makes a region writable by the coarse update: amounts per cell, or
    // fine pixels when a wall cuts one of its cells.
    void makeCoarse(int i) {
        Region& r = regions_[i];
        if (r.kind == K_COARSE || r.kind == K_FINE) return;
        if (decoded_ == i) decoded_ = -1;
        std::uint8_t px[PIXELS];
        materialize(r, px);
        if (cut(px)) { // stays exact: the transfer takes and puts pixels
            promote(i);
            if (!r.inStray) { r.inStray = true; stray_.push_back(i); }
            return;
        }
        coarsen(i, px);
    }

    void promote(int i) {
        Region& r = regions_[i];
        if (r.kind == K_FINE) return;
        if (decoded_ == i) decoded_ = -1;
        std::unique_ptr<std::uint8_t[]> px(new std::uint8_t[PIXELS]);
        materialize(r, px.get());
        // Cells filled from the bottom must settle. Exact pixels were at
        // rest and stay asleep, unless a block shared with a fine neighbour
        // can now move (the border was a wall until now).
        const bool settle = r.kind == K_COARSE;
        r.summary.reset();
        r.rockRows.reset();
        r.runs = {};
        r.pixels = std::move(px);
        r.kind = K_FINE;
        r.calm = CALM_LIMIT;
        r.flags.store(0, std::memory_order_relaxed);
        if (r.cellHeat) { // each pixel takes the mean of its cell, the remainder goes to the first pixels
            const std::unique_ptr<std::int32_t[]> sums = std::move(r.cellHeat);
            ensureTemps(i);
            for (int c = 0; c < CELLS * CELLS; ++c) {
                const int area = CELL * CELL, sum = sums[c];
                const int quotient = sum >= 0 ? sum / area : -((-sum + area - 1) / area), rest = sum - quotient * area;
                std::int32_t* base = r.temps.get() + (c / CELLS) * CELL * REGION + (c % CELLS) * CELL;
                for (int k = 0; k < area; ++k) base[(k / CELL) * REGION + k % CELL] = quotient + (k < rest);
            }
        }
        if (settle) wakeFine(i, 0);
        forNeighbours(i, [&](int n) { if (regions_[n].temps) regions_[n].heatWake = 2; });
        heatWork_.assign(1, i);
        syncTemps(heatWork_);
        const int rx = i % nx_, ry = i / nx_;
        for (int dy = -1; dy <= 0; ++dy)
            for (int dx = -1; dx <= 0; ++dx)
                if (rx + dx >= 0 && ry + dy >= 0) wakeUnsettledEdges((ry + dy) * nx_ + rx + dx);
        wakeCoarse(i);
        forNeighbours(i, [&](int n) { wakeCoarse(n); });
    }

    // Wakes the fine regions that share an unsettled block with the right
    // and bottom edges of region i (the blocks stepRegion straddles).
    void wakeUnsettledEdges(int i) {
        const int rx = i % nx_, ry = i / nx_, e = REGION - 1;
        const auto pixels = [&](int x, int y) -> const std::uint8_t* {
            if (x >= nx_ || y >= ny_) return nullptr;
            const Region& r = regions_[y * nx_ + x];
            return r.kind == K_FINE ? r.pixels.get() : nullptr;
        };
        const std::uint8_t *a = pixels(rx, ry), *b = pixels(rx + 1, ry), *c = pixels(rx, ry + 1), *d = pixels(rx + 1, ry + 1);
        const auto at = [](const std::uint8_t* px, int x, int y) { return px ? px[y * REGION + x] : std::uint8_t(ROCK); };
        const auto unsettled = [](unsigned p0, unsigned p1, unsigned p2, unsigned p3) {
            return UNSETTLED[p0 | p1 << 2 | p2 << 4 | p3 << 6] != 0;
        };
        bool right = false, below = false;
        if (a && b)
            for (int y = 1; y < e && !right; y += 2) right = unsettled(a[y * REGION + e], b[y * REGION], a[(y + 1) * REGION + e], b[(y + 1) * REGION]);
        if (a && c)
            for (int x = 1; x < e && !below; x += 2) below = unsettled(a[e * REGION + x], a[e * REGION + x + 1], c[x], c[x + 1]);
        const bool corner = unsettled(at(a, e, e), at(b, 0, e), at(c, e, 0), at(d, 0, 0));
        const auto wake = [&](const std::uint8_t* px, int n) { if (px) wakeFine(n, 0); };
        if (right || corner) { wake(a, i); wake(b, i + 1); }
        if (below || corner) { wake(a, i); wake(c, i + nx_); }
        if (corner) wake(d, i + nx_ + 1);
    }

    void demote(int i) {
        Region& r = regions_[i];
        if (r.kind != K_FINE) return;
        // A body of the host is here, or matter moves beside a wall that
        // cuts a cell: retried at each update.
        if (r.bodies || (r.calm < CALM_LIMIT && (r.cutHeld || cut(r.pixels.get())))) {
            if (!r.inStray) { r.inStray = true; stray_.push_back(i); }
            return;
        }
        r.cutHeld = false;
        std::unique_ptr<std::uint8_t[]> px = std::move(r.pixels);
        try {
            if (r.calm >= CALM_LIMIT) compress(i, px.get());
            else coarsen(i, px.get());
        } catch (...) {
            r.pixels = std::move(px); // still fine
            throw;
        }
        if (r.temps) { // heat is kept per cell
            const std::unique_ptr<std::int32_t[]> t = std::move(r.temps);
            if (std::count(t.get(), t.get() + PIXELS, t[0]) == PIXELS) {
                r.temperature = t[0];
            } else {
                r.cellHeat.reset(new std::int32_t[CELLS * CELLS]());
                for (int p = 0; p < PIXELS; ++p) r.cellHeat[((p / REGION) / CELL) * CELLS + (p % REGION) / CELL] += t[p];
            }
        }
        r.inAwake = false; // the awake list drops it at the next fine step
        wakeCoarse(i);
        forNeighbours(i, [&](int n) { wakeCoarse(n); });
    }

    // ---- heat (private part) ----
    std::int32_t temperatureAt(int sx, int sy) const {
        const Region& r = regions_[regionOfPixel(sx, sy)];
        const int x = sx % REGION, y = sy % REGION;
        if (r.temps) return r.temps[y * REGION + x];
        if (r.cellHeat) {
            const int sum = r.cellHeat[(y / CELL) * CELLS + x / CELL], area = CELL * CELL;
            return sum >= 0 ? (sum + area / 2) / area : -((-sum + area / 2) / area);
        }
        return r.temperature;
    }

    // One temperature per pixel for a fine region.
    void ensureTemps(int i) {
        Region& r = regions_[i];
        if (r.temps) return;
        r.temps.reset(new std::int32_t[PIXELS]);
        std::fill(r.temps.get(), r.temps.get() + PIXELS, r.temperature);
        r.heatWake = 2;
        if (!r.inThermal) { r.inThermal = true; thermal_.push_back(i); }
    }

    // Two fine regions that touch can exchange matter and heat only if
    // nothing is lost when a pixel crosses their edge: either both hold one
    // temperature per pixel, or the pixels along the edge are all at the one
    // temperature of the region that holds a single value. Starting from the
    // regions given, every pair that breaks this rule gets its arrays, and
    // so on from the regions that received one.
    void syncTemps(std::vector<int>& work) {
        const int e = REGION - 1;
        // Does a pixel of region `a` along its edge towards (dx, dy) differ from `value`?
        const auto edgeDiffers = [&](const Region& a, int dx, int dy, std::int32_t value) {
            const int x0 = dx > 0 ? e : 0, x1 = dx < 0 ? 0 : e, y0 = dy > 0 ? e : 0, y1 = dy < 0 ? 0 : e;
            for (int py = y0; py <= y1; ++py)
                for (int px = x0; px <= x1; ++px)
                    if (a.temps[py * REGION + px] != value) return true;
            return false;
        };
        for (std::size_t j = 0; j < work.size(); ++j) {
            const int i = work[j];
            if (regions_[i].kind != K_FINE) continue;
            const int rx = i % nx_, ry = i / nx_;
            for (int dy = -1; dy <= 1; ++dy)
                for (int dx = -1; dx <= 1; ++dx) {
                    const int x = rx + dx, y = ry + dy;
                    if ((!dx && !dy) || x < 0 || y < 0 || x >= nx_ || y >= ny_) continue;
                    const int n = y * nx_ + x;
                    Region& a = regions_[i];
                    Region& b = regions_[n];
                    if (b.kind != K_FINE || (a.temps && b.temps)) continue;
                    if (!a.temps && !b.temps) {
                        if (a.temperature == b.temperature) continue;
                        ensureTemps(i);
                        ensureTemps(n);
                        work.push_back(i);
                        work.push_back(n);
                    } else if (a.temps) {
                        if (!edgeDiffers(a, dx, dy, b.temperature)) continue;
                        ensureTemps(n);
                        work.push_back(n);
                    } else {
                        if (!edgeDiffers(b, -dx, -dy, a.temperature)) continue;
                        ensureTemps(i);
                        work.push_back(i);
                    }
                }
        }
        work.clear();
    }

    // Conduction between the pixels of the fine regions that hold one
    // temperature per pixel. Two neighbours exchange an amount taken from
    // one and given to the other, so the total is exact. A region takes its
    // turn every HEAT_PERIOD steps, with the regions of the same parity in
    // x and y: they never touch, so they can run together, each one doing
    // its own pairs and those it shares with the regions on its right and
    // below. The draw rounds each amount up or down so that small
    // differences still even out.
    void conduct() {
        const int turn = int(step_ / (HEAT_PERIOD / 4)) & 3;
        std::vector<int>& list = heatRun_;
        list.clear();
        std::size_t kept = 0;
        for (std::size_t k = 0; k < thermal_.size(); ++k) { // syncTemps may add to the list
            const int i = thermal_[k];
            Region& r = regions_[i];
            if (r.kind != K_FINE || !r.temps) { r.inThermal = false; continue; }
            thermal_[kept++] = i;
            if (!r.heatWake || ((i % nx_) & 1) + 2 * ((i / nx_) & 1) != turn) continue;
            heatWork_.assign(1, i);
            syncTemps(heatWork_);
            list.push_back(i);
        }
        thermal_.resize(kept);
        lastThermal_ += int(list.size());
        if (list.empty()) return;
        const std::uint32_t salt = hash32(seed_ ^ hash32(step_ ^ 0x68656174u));
        const int count = int(list.size());
        activeHeat_.assign(list.size(), 0);
#ifdef _OPENMP
        #pragma omp parallel for schedule(dynamic, 4) if (count >= 16)
#endif
        for (int k = 0; k < count; ++k) activeHeat_[k] = conductRegion(list[k], salt);
        for (int k = 0; k < count; ++k) {
            const int i = list[k];
            Region& r = regions_[i];
            if (activeHeat_[k]) {
                const int rx = i % nx_, ry = i / nx_;
                r.heatWake = 2;
                const auto wake = [&](int x, int y) {
                    if (x >= 0 && y >= 0 && x < nx_ && y < ny_ && regions_[y * nx_ + x].temps) regions_[y * nx_ + x].heatWake = 2;
                };
                wake(rx - 1, ry); wake(rx + 1, ry); wake(rx, ry - 1); wake(rx, ry + 1);
            } else if (--r.heatWake == 0 && std::count(r.temps.get(), r.temps.get() + PIXELS, r.temps[0]) == PIXELS) {
                // Back to one temperature: no array needed.
                r.temperature = r.temps[0];
                r.temps.reset();
            }
        }
    }

    // One turn of a region. Returns 1 when two neighbours differ by HEAT_REST or more.
    std::uint8_t conductRegion(int i, std::uint32_t salt) {
        Region& region = regions_[i];
        const int rx = i % nx_, ry = i / nx_, e = REGION - 1;
        // The regions on the right and below take part when they hold one
        // temperature per pixel (syncTemps gives it to them as soon as an
        // edge differs; until then nothing crosses).
        const auto other = [&](int dx, int dy) -> Region* {
            const int x = rx + dx, y = ry + dy;
            if (x >= nx_ || y >= ny_) return nullptr;
            Region* r = &regions_[y * nx_ + x];
            return r->kind == K_FINE && r->temps ? r : nullptr;
        };
        Region* const right = other(1, 0), *const below = other(0, 1);
        const std::uint8_t* const px = region.pixels.get();
        std::int32_t* const t = region.temps.get();
        bool active = false;
        const std::uint32_t gx0 = std::uint32_t(rx) * REGION, gy0 = std::uint32_t(ry) * REGION;
        const auto exchange = [&](std::int32_t& a, std::int32_t& b, int ma, int mb, std::uint32_t draw) {
            const std::int32_t d = b - a;
            if (!d) return;
            const int k = std::min(CONDUCTION[ma], CONDUCTION[mb]);
            active |= std::abs(d) >= HEAT_REST;
            const std::int32_t f = (d * k + std::int32_t(draw & 15u)) >> 4; // what `a` receives
            a += f;
            b -= f;
        };
        for (int y = 0; y < REGION; ++y) {
            std::uint32_t draws = hash32(salt ^ ((gy0 + std::uint32_t(y)) * 0x9e3779b9u) ^ gx0);
            for (int x = 0; x < REGION; ++x) {
                const int p = y * REGION + x;
                draws = draws * 1664525u + 1013904223u; // two draws of 4 bits from the high bits
                if (x < e) exchange(t[p], t[p + 1], px[p], px[p + 1], draws >> 28);
                else if (right) exchange(t[p], right->temps[y * REGION], px[p], right->pixels[y * REGION], draws >> 28);
                if (y < e) exchange(t[p], t[p + REGION], px[p], px[p + REGION], draws >> 24);
                else if (below) exchange(t[p], below->temps[x], px[p], below->pixels[x], draws >> 24);
            }
        }
        const auto span = std::minmax_element(t, t + PIXELS);
        region.heatSpan = *span.second - *span.first;
        return active;
    }

    template <class F> void forNeighbours(int i, F f) {
        const int rx = i % nx_, ry = i / nx_;
        for (int dy = -1; dy <= 1; ++dy)
            for (int dx = -1; dx <= 1; ++dx) {
                if (!dx && !dy) continue;
                const int x = rx + dx, y = ry + dy;
                if (x >= 0 && y >= 0 && x < nx_ && y < ny_) f(y * nx_ + x);
            }
    }

    void wakeFine(int i, int calm) {
        Region& r = regions_[i];
        if (calm < r.calm) r.calm = std::uint8_t(calm);
        if (!r.inAwake) { r.inAwake = true; awake_.push_back(i); }
    }

    void wakeCoarse(int i) {
        Region& r = regions_[i];
        if (!r.inCoarse) { r.inCoarse = true; coarseList_.push_back(i); }
    }

    // ---- levels of detail ----
    void focusRanges(std::vector<Range>& out, int margin) const {
        out.clear();
        const auto add = [&](std::int64_t x, std::int64_t y, std::int64_t width, std::int64_t height) {
            // Clipped to the world, then to regions (storage = world + 1).
            const std::int64_t wx0 = std::max<std::int64_t>(x, 0), wy0 = std::max<std::int64_t>(y, 0);
            const std::int64_t wx1 = std::min<std::int64_t>(x + width, w_), wy1 = std::min<std::int64_t>(y + height, h_);
            if (wx0 >= wx1 || wy0 >= wy1) return;
            out.push_back(Range{int(std::max<std::int64_t>((wx0 + 1) / REGION - margin, 0)),
                                int(std::max<std::int64_t>((wy0 + 1) / REGION - margin, 0)),
                                int(std::min<std::int64_t>(wx1 / REGION + 1 + margin, nx_)),
                                int(std::min<std::int64_t>(wy1 / REGION + 1 + margin, ny_))});
        };
        switch (focusMode_) {
        case FOCUS_ALL: out.push_back(Range{0, 0, nx_, ny_}); break;
        case FOCUS_CENTRE: add(w_ / 4, h_ / 4, w_ / 2, h_ / 2); break;
        case FOCUS_HOST: for (const sbx_focus& f : hostFocus_) add(f.x, f.y, f.width, f.height); break;
        default: break;
        }
    }

    static bool inside(const std::vector<Range>& ranges, int rx, int ry) {
        for (const Range& r : ranges)
            if (rx >= r.x0 && rx < r.x1 && ry >= r.y0 && ry < r.y1) return true;
        return false;
    }

    void updateLevels() {
        if (focusDirty_) {
            focusDirty_ = false;
            std::vector<Range> visit = keep_; // regions that may have to leave
            focusRanges(want_, MARGIN_IN);
            focusRanges(keep_, MARGIN_OUT);
            visit.insert(visit.end(), want_.begin(), want_.end());
            for (const Range& v : visit)
                for (int ry = v.y0; ry < v.y1; ++ry)
                    for (int rx = v.x0; rx < v.x1; ++rx) {
                        const int i = ry * nx_ + rx;
                        if (regions_[i].kind == K_FINE) {
                            if (!inside(keep_, rx, ry)) demote(i);
                        } else if (inside(want_, rx, ry)) promote(i);
                    }
        }
        // Regions expanded by the brush outside the focus.
        std::vector<int> stray;
        stray.swap(stray_);
        for (int i : stray) {
            regions_[i].inStray = false;
            if (regions_[i].kind == K_FINE && !inside(keep_, i % nx_, i / nx_)) demote(i);
        }
    }

    // ---- fine level ----
    void fineStep() {
        const std::uint32_t stamp = step_ + 1;
        run_.clear();
        const auto add = [&](int i) {
            Region& r = regions_[i];
            if (r.kind != K_FINE || r.stamp == stamp) return;
            r.stamp = stamp;
            run_.push_back(i);
        };
        if (!sleep_) {
            for (int i = 0; i < int(regions_.size()); ++i) add(i);
        } else {
            // Awake regions and their neighbours: a block on the edge of an
            // awake region is owned by the neighbour in one phase out of two.
            for (int i : awake_) {
                if (regions_[i].kind != K_FINE || !regions_[i].inAwake) continue;
                add(i);
                forNeighbours(i, add);
            }
        }
        for (int i : awake_) regions_[i].inAwake = false;
        awake_.clear();

        const int phase = int(step_ & 1u);
        const std::uint32_t salt = hash32(seed_ ^ hash32(step_));
        const int count = int(run_.size());
        // Matter carries its temperature across the edges of regions.
        heatWork_.assign(run_.begin(), run_.end());
        syncTemps(heatWork_);
#ifdef _OPENMP
        #pragma omp parallel for schedule(dynamic, 4) if (count >= 32)
#endif
        for (int k = 0; k < count; ++k) stepRegion(run_[k], phase, salt, stamp);

        const auto settle = [&](int i, bool processed) {
            Region& r = regions_[i];
            const std::uint8_t f = r.flags.exchange(0, std::memory_order_relaxed);
            if (f && r.temps && r.heatSpan >= HEAT_MIX) r.heatWake = 2; // moving pixels can bring different temperatures side by side
            if (f & F_MOVED) r.calm = 0;
            else if (processed && r.calm < 255) ++r.calm;
            if (f) {
                // What changed may free room for the coarse cells around it,
                // or bring matter to the edge of the fine zone.
                wakeCoarse(i);
                bool frontier = false;
                forNeighbours(i, [&](int n) {
                    if (regions_[n].kind != K_FINE) wakeCoarse(n);
                    else frontier |= regions_[n].stamp != stamp;
                });
                // Water that leaves sideways does not keep a region awake, so
                // what it uncovers at the edge of a region that was not
                // processed (a step of water, a grain left without support)
                // would wait for ever: the blocks shared with those regions
                // are tested, and both sides wake if one can fall.
                if (frontier) {
                    const int rx = i % nx_, ry = i / nx_;
                    wakeUnsettledEdges(i);
                    if (rx > 0) wakeUnsettledEdges(i - 1);
                    if (ry > 0) wakeUnsettledEdges(i - nx_);
                    if (rx > 0 && ry > 0) wakeUnsettledEdges(i - nx_ - 1);
                }
            }
            if (r.calm < CALM_LIMIT && !r.inAwake) { r.inAwake = true; awake_.push_back(i); }
        };
        for (int k = 0; k < count; ++k) {
            const int i = run_[k];
            settle(i, true);
            // A block can reach the regions to the right and below.
            const int rx = i % nx_, ry = i / nx_;
            for (int d = 1; d < 4; ++d) {
                const int x = rx + (d & 1), y = ry + (d >> 1);
                if (x >= nx_ || y >= ny_) continue;
                Region& n = regions_[y * nx_ + x];
                if (n.kind == K_FINE && n.stamp != stamp) settle(y * nx_ + x, false);
            }
        }
        lastFine_ = count;
        ++step_;
    }

    void stepRegion(int i, int phase, std::uint32_t stepSalt, std::uint32_t stamp) {
        Region& region = regions_[i];
        std::uint8_t* const px = region.pixels.get();
        const int rx = i % nx_, ry = i / nx_;
        const std::uint32_t gx0 = std::uint32_t(rx) * REGION, gy0 = std::uint32_t(ry) * REGION;
        unsigned flags = 0;
        std::int32_t* const temps = region.temps.get();
        // Blocks entirely inside the region.
        const int last = REGION - 2 * phase;
        for (int y = phase; y < last; y += 2) {
            std::uint8_t *l0 = px + y * REGION, *l1 = l0 + REGION;
            const std::uint32_t salt = rowSalt(stepSalt, gy0 + y);
            for (int x = phase; x < last; x += 2) {
                const unsigned s = l0[x] | l0[x + 1] << 2 | l1[x] << 4 | l1[x + 1] << 6;
                if (INERT[s]) continue;
                const unsigned k = s << 4 | blockDraw(salt, gx0 + x);
                const unsigned r = TABLE[k];
                if (r == s) continue;
                l0[x] = r & 3; l0[x + 1] = (r >> 2) & 3;
                l1[x] = (r >> 4) & 3; l1[x + 1] = std::uint8_t(r >> 6);
                if (temps) { // each pixel keeps its temperature
                    std::int32_t* const t0 = temps + y * REGION + x;
                    const std::int32_t old[4] = {t0[0], t0[1], t0[REGION], t0[REGION + 1]};
                    const unsigned source = SOURCE[k];
                    t0[0] = old[source & 3]; t0[1] = old[(source >> 2) & 3];
                    t0[REGION] = old[(source >> 4) & 3]; t0[REGION + 1] = old[source >> 6];
                }
                flags |= VERTICAL[k] ? F_MOVED | F_CHANGED : F_CHANGED;
            }
        }
        if (phase) {
            // Blocks that straddle regions. A block belongs to the first fine
            // region among those of its four cells (top left, top right,
            // bottom left, bottom right): usually the region of its top-left
            // cell, but a fine region next to a region that is not fine also
            // steps the blocks on its left and top edges. A cell outside the
            // fine regions is a wall. A region that is not processed at this
            // step is only disturbed by a vertical movement, which wakes it;
            // water wandering sideways stops at its edge.
            const auto fine = [&](int dx, int dy) -> Region* {
                const int x = rx + dx, y = ry + dy;
                if (x < 0 || y < 0 || x >= nx_ || y >= ny_) return nullptr;
                Region* r = &regions_[y * nx_ + x];
                return r->kind == K_FINE ? r : nullptr;
            };
            Region* const left = fine(-1, 0), *const right = fine(1, 0), *const up = fine(0, -1), *const below = fine(0, 1);
            const auto block = [&](std::uint8_t* const q[4], Region* const owner[4], std::uint32_t salt, std::uint32_t gx) {
                unsigned s = 0;
                for (int c = 0; c < 4; ++c) s |= unsigned(q[c] ? *q[c] : std::uint8_t(ROCK)) << (2 * c);
                if (INERT[s]) return;
                const unsigned k = s << 4 | blockDraw(salt, gx);
                const unsigned r = TABLE[k];
                if (r == s) return;
                const bool vertical = VERTICAL[k] != 0;
                if (!vertical)
                    for (int c = 0; c < 4; ++c)
                        if (owner[c] && owner[c]->stamp != stamp) return;
                for (int c = 0; c < 4; ++c)
                    if (q[c]) *q[c] = (r >> (2 * c)) & 3;
                // Temperatures follow. A region with one temperature for all
                // its pixels only exchanges pixels at that temperature (see
                // syncTemps), so nothing is written there.
                std::int32_t old[4] = {0, 0, 0, 0};
                bool carried = false;
                for (int c = 0; c < 4; ++c)
                    if (owner[c]) {
                        carried |= owner[c]->temps != nullptr;
                        old[c] = owner[c]->temps ? owner[c]->temps[q[c] - owner[c]->pixels.get()] : owner[c]->temperature;
                    }
                if (carried)
                    for (int c = 0; c < 4; ++c)
                        if (owner[c] && owner[c]->temps) owner[c]->temps[q[c] - owner[c]->pixels.get()] = old[(SOURCE[k] >> (2 * c)) & 3];
                const std::uint8_t f = vertical ? F_MOVED | F_CHANGED : F_CHANGED;
                flags |= f;
                for (int c = 0; c < 4; ++c)
                    if (owner[c] && owner[c] != &region) owner[c]->flags.fetch_or(f, std::memory_order_relaxed);
            };
            const auto at = [](Region* r, int x, int y) -> std::uint8_t* { return r ? r->pixels.get() + y * REGION + x : nullptr; };
            const int e = REGION - 1;
            for (int y = 1; y < e; y += 2) {
                const std::uint32_t salt = rowSalt(stepSalt, gy0 + y);
                { // right edge
                    std::uint8_t* const q[4] = {px + y * REGION + e, at(right, 0, y), px + (y + 1) * REGION + e, at(right, 0, y + 1)};
                    Region* const owner[4] = {&region, right, &region, right};
                    block(q, owner, salt, gx0 + e);
                }
                if (!left) { // left edge, against a wall
                    std::uint8_t* const q[4] = {nullptr, px + y * REGION, nullptr, px + (y + 1) * REGION};
                    Region* const owner[4] = {nullptr, &region, nullptr, &region};
                    block(q, owner, salt, gx0 - 1);
                }
            }
            for (int x = 1; x < e; x += 2) {
                { // bottom edge
                    std::uint8_t* const q[4] = {px + e * REGION + x, px + e * REGION + x + 1, at(below, x, 0), at(below, x + 1, 0)};
                    Region* const owner[4] = {&region, &region, below, below};
                    block(q, owner, rowSalt(stepSalt, gy0 + e), gx0 + x);
                }
                if (!up) { // top edge, under a wall
                    std::uint8_t* const q[4] = {nullptr, nullptr, px + x, px + x + 1};
                    Region* const owner[4] = {nullptr, nullptr, &region, &region};
                    block(q, owner, rowSalt(stepSalt, gy0 - 1), gx0 + x);
                }
            }
            // The four corner blocks that touch this region, each given by the
            // offset of the region of its top-left cell.
            for (int corner = 0; corner < 4; ++corner) {
                const int ox = (corner & 1) - 1, oy = (corner >> 1) - 1;
                Region* const owner[4] = {ox || oy ? fine(ox, oy) : &region, ox + 1 || oy ? fine(ox + 1, oy) : &region,
                                          ox || oy + 1 ? fine(ox, oy + 1) : &region, ox + 1 || oy + 1 ? fine(ox + 1, oy + 1) : &region};
                int first = 0;
                while (!owner[first]) ++first;
                if (owner[first] != &region) continue;
                std::uint8_t* const q[4] = {at(owner[0], e, e), at(owner[1], 0, e), at(owner[2], e, 0), at(owner[3], 0, 0)};
                block(q, owner, rowSalt(stepSalt, gy0 + std::uint32_t(oy * REGION + e)), gx0 + std::uint32_t(ox * REGION + e));
            }
        }
        if (flags) region.flags.fetch_or(std::uint8_t(flags), std::memory_order_relaxed);
    }

    // ---- coarse level ----
    bool validCell(int gx, int gy) const { return gx >= 0 && gy >= 0 && gx < nx_ * CELLS && gy < ny_ * CELLS; }
    int regionOfCell(int gx, int gy) const { return (gy / CELLS) * nx_ + gx / CELLS; }
    bool fineCell(int gx, int gy) const { return validCell(gx, gy) && regions_[regionOfCell(gx, gy)].kind == K_FINE; }
    // Exact pixels (fine, frozen, uniform), as opposed to amounts per cell.
    bool exactCell(int gx, int gy) const { return !validCell(gx, gy) || regions_[regionOfCell(gx, gy)].kind != K_COARSE; }
    // Exact pixels at rest under the pixel rule. Two such cells exchange
    // nothing: amounts per cell cannot tell that their pixels are settled.
    bool restingCell(int gx, int gy) const {
        if (!validCell(gx, gy)) return true;
        const Region& r = regions_[regionOfCell(gx, gy)];
        return r.kind == K_FINE ? r.calm >= CALM_LIMIT : r.kind != K_COARSE;
    }
    // Exact pixels kept outside the fine zone (frozen or uniform).
    bool storedCell(int gx, int gy) const {
        if (!validCell(gx, gy)) return false;
        const std::uint8_t kind = regions_[regionOfCell(gx, gy)].kind;
        return kind == K_FROZEN || kind == K_UNIFORM;
    }

    // Pixel at storage coordinates, for regions that hold exact pixels. The
    // last frozen region read stays decoded.
    std::uint8_t pixelAt(int sx, int sy) const {
        if (sx < 0 || sy < 0 || sx >= nx_ * REGION || sy >= ny_ * REGION) return ROCK;
        const int i = (sy / REGION) * nx_ + sx / REGION;
        const Region& r = regions_[i];
        if (r.kind == K_UNIFORM) return r.uniform;
        if (r.kind == K_FINE) return r.pixels[(sy % REGION) * REGION + sx % REGION];
        if (r.kind != K_FROZEN) return ROCK;
        if (decoded_ != i) {
            if (!decodedPixels_) decodedPixels_.reset(new std::uint8_t[PIXELS]);
            decodeRuns(r.runs, decodedPixels_.get());
            decoded_ = i;
        }
        return decodedPixels_[(sy % REGION) * REGION + sx % REGION];
    }

    // Can a pixel move vertically in a block shared by two cells that both
    // hold exact pixels?
    bool unsettledBetween(int ax, int ay, int bx, int by) const {
        const int x0 = std::min(ax, bx) * CELL - 1, x1 = std::max(ax, bx) * CELL + CELL - 1;
        const int y0 = std::min(ay, by) * CELL - 1, y1 = std::max(ay, by) * CELL + CELL - 1;
        const auto touches = [](int block, int cell) { return block + 1 >= cell * CELL && block < cell * CELL + CELL; };
        for (int y = y0; y <= y1; ++y) {
            if (!((touches(y, ay) && touches(y, by)))) continue;
            for (int x = x0; x <= x1; ++x) {
                if (!(touches(x, ax) && touches(x, bx))) continue;
                // A block that lies inside one cell is not shared.
                const bool inA = x >= ax * CELL && x + 1 < ax * CELL + CELL && y >= ay * CELL && y + 1 < ay * CELL + CELL;
                const bool inB = x >= bx * CELL && x + 1 < bx * CELL + CELL && y >= by * CELL && y + 1 < by * CELL + CELL;
                if (inA || inB) continue;
                if (UNSETTLED[pixelAt(x, y) | pixelAt(x + 1, y) << 2 | pixelAt(x, y + 1) << 4 | pixelAt(x + 1, y + 1) << 6]) return true;
            }
        }
        return false;
    }

    // Is the pair left alone? Two fine cells follow the pixel rule. Two cells
    // at rest exchange nothing. Between stored pixels and a fine cell, where
    // both sides are exact, amounts only move if the pixels at their common
    // border can: sand at rest on a ledge must not leave it because the cell
    // under it has room.
    bool skipPair(int ax, int ay, int bx, int by) const {
        const bool aFine = fineCell(ax, ay), bFine = fineCell(bx, by);
        if ((aFine && bFine) || (restingCell(ax, ay) && restingCell(bx, by))) return true;
        if ((aFine && storedCell(bx, by)) || (bFine && storedCell(ax, ay))) return !unsettledBetween(ax, ay, bx, by);
        return false;
    }

    // A cell that a wall cuts in two (only where pixels are exact).
    bool cutCell(int gx, int gy) const {
        if (!validCell(gx, gy)) return false;
        const std::uint8_t kind = regions_[regionOfCell(gx, gy)].kind;
        if (kind != K_FINE && kind != K_FROZEN) return false;
        const int rock = info(gx, gy).rock;
        return rock != 0 && rock != CELL * CELL && cutBits(cellBits(gx, gy, true));
    }
    // Amounts never pass through a cell cut in two, where they could change
    // sides: the regions of the pair become fine and follow the pixel rule.
    bool cutPair(int ax, int ay, int bx, int by) {
        if (!validCell(bx, by) || (!cutCell(ax, ay) && !cutCell(bx, by))) return false;
        for (const int i : {regionOfCell(ax, ay), regionOfCell(bx, by)}) {
            // Both stay fine until they rest: amounts would ask for the same transfer again.
            regions_[i].cutHeld = true;
            if (regions_[i].kind == K_FINE) continue;
            promote(i);
            if (!regions_[i].inStray) { regions_[i].inStray = true; stray_.push_back(i); }
        }
        return true;
    }

    Info info(int gx, int gy) const {
        Info r;
        if (!validCell(gx, gy)) return r;
        const Region& region = regions_[regionOfCell(gx, gy)];
        const int cx = gx % CELLS, cy = gy % CELLS, c = cy * CELLS + cx;
        if (region.kind == K_UNIFORM) {
            if (region.uniform == ROCK) return r;
            r.rock = 0;
            r.sand = region.uniform == SAND ? CELL * CELL : 0;
            r.water = region.uniform == WATER ? CELL * CELL : 0;
            r.left = r.right = r.up = r.down = 0xff;
        } else if (region.kind == K_FINE && region.summaryTick == basinTick_ && basinTick_) {
            const Summary& s = *region.summary; // counted once for this basin levelling
            r.sand = s.sand[c]; r.water = s.water[c]; r.rock = s.rock[c];
            r.left = s.left[c]; r.right = s.right[c]; r.up = s.up[c]; r.down = s.down[c];
        } else if (region.kind == K_FINE) {
            const std::uint8_t* base = region.pixels.get() + cy * CELL * REGION + cx * CELL;
            int sand = 0, water = 0, rock = 0;
            unsigned left = 0, right = 0, up = 0, down = 0;
            for (int y = 0; y < CELL; ++y) {
                const std::uint8_t* row = base + y * REGION;
                for (int x = 0; x < CELL; ++x) {
                    sand += row[x] == SAND;
                    water += row[x] == WATER;
                    rock += row[x] == ROCK;
                }
                left |= unsigned(row[0] != ROCK) << y;
                right |= unsigned(row[CELL - 1] != ROCK) << y;
            }
            for (int x = 0; x < CELL; ++x) {
                up |= unsigned(base[x] != ROCK) << x;
                down |= unsigned(base[(CELL - 1) * REGION + x] != ROCK) << x;
            }
            r.sand = sand; r.water = water; r.rock = rock;
            r.left = std::uint8_t(left); r.right = std::uint8_t(right); r.up = std::uint8_t(up); r.down = std::uint8_t(down);
        } else {
            const Summary& s = *region.summary;
            r.sand = s.sand[c]; r.water = s.water[c]; r.rock = s.rock[c];
            r.left = s.left[c]; r.right = s.right[c]; r.up = s.up[c]; r.down = s.down[c];
        }
        return r;
    }

    // Turns `amount` pixels of one material of a cell into another (air
    // included): the two halves of a transfer. In a fine region, pixels are
    // chosen from the bottom or from the top of the cell, among the pixels
    // of `among` (bit y * 8 + x). Returns the pixels changed.
    int change(int gx, int gy, int from, int to, int amount, bool bottomFirst, std::uint64_t among = ~std::uint64_t(0)) {
        const int i = regionOfCell(gx, gy);
        makeCoarse(i);
        Region& region = regions_[i];
        const int cx = gx % CELLS, cy = gy % CELLS, c = cy * CELLS + cx;
        if (region.kind == K_FINE) {
            std::uint8_t* base = region.pixels.get() + cy * CELL * REGION + cx * CELL;
            int left = amount;
            for (int k = 0; k < CELL && left; ++k) {
                std::uint8_t* row = base + (bottomFirst ? CELL - 1 - k : k) * REGION;
                const int y = bottomFirst ? CELL - 1 - k : k;
                for (int x = 0; x < CELL && left; ++x)
                    if (row[x] == from && (among >> (y * CELL + x) & 1u)) { row[x] = std::uint8_t(to); --left; }
            }
            amount -= left;
            if (!amount) return 0;
            region.summaryTick = 0;
            wakeFine(i, 0);
        } else {
            Summary& s = *region.summary;
            if (from == SAND) s.sand[c] = std::uint8_t(s.sand[c] - amount);
            if (from == WATER) s.water[c] = std::uint8_t(s.water[c] - amount);
            if (to == SAND) s.sand[c] = std::uint8_t(s.sand[c] + amount);
            if (to == WATER) s.water[c] = std::uint8_t(s.water[c] + amount);
        }
        // The regions that touch this cell may now have something to do.
        wakeCoarse(i);
        const int rx = i % nx_, ry = i / nx_;
        const int dx = cx == 0 ? -1 : cx == CELLS - 1 ? 1 : 0, dy = cy == 0 ? -1 : cy == CELLS - 1 ? 1 : 0;
        const auto wake = [&](int x, int y) {
            if (x >= 0 && y >= 0 && x < nx_ && y < ny_) wakeCoarse(y * nx_ + x);
        };
        if (dx) wake(rx + dx, ry);
        if (dy) wake(rx, ry + dy);
        if (dx && dy) wake(rx + dx, ry + dy);
        return amount;
    }

    // One cell gives matter to its neighbours. Returns the pixels moved.
    int updateCell(int gx, int gy, bool flip) {
        Info a = info(gx, gy);
        if (a.sand + a.water == 0) return 0;
        int moved = 0;
        Info d = info(gx, gy + 1);
        const bool openDown = (a.down & d.up) != 0;
        // cutPair is asked only where something would move: it makes regions fine.
        if (openDown && !skipPair(gx, gy, gx, gy + 1) && ((a.sand > 0 && d.space() + d.water > 0) || (a.water > 0 && d.space() > 0)) &&
            !cutPair(gx, gy, gx, gy + 1)) {
            int m = std::min(a.sand, d.space()); // sand falls
            if (m) {
                change(gx, gy, SAND, AIR, m, true); change(gx, gy + 1, AIR, SAND, m, false);
                a.sand -= m; d.sand += m; moved += m;
            }
            m = std::min(a.sand, d.water); // sand sinks through water
            if (m) {
                change(gx, gy, SAND, WATER, m, true); change(gx, gy + 1, WATER, SAND, m, false);
                a.sand -= m; a.water += m; d.water -= m; d.sand += m; moved += m;
            }
            m = std::min(a.water, d.space()); // water falls
            if (m) {
                change(gx, gy, WATER, AIR, m, true); change(gx, gy + 1, AIR, WATER, m, false);
                a.water -= m; d.water += m; moved += m;
            }
        }
        const bool sandBlocked = !openDown || (d.space() == 0 && d.water == 0);
        const bool waterBlocked = !openDown || d.space() == 0;
        for (int k = 0; k < 2; ++k) {
            const int side = (k == 0) != flip ? -1 : 1;
            const Info e = info(gx + side, gy);
            if (!(side < 0 ? (a.left & e.right) : (a.right & e.left))) continue;
            // Slope: sand leaves diagonally only while this cell holds more
            // than the lower one, which is the 45 degree slope of the pixel
            // rule seen at cell scale. A pile at rest in pixels stays at rest.
            if (a.sand > 0 && sandBlocked && e.space() + e.water > 0) {
                Info g = info(gx + side, gy + 1);
                if ((e.down & g.up) && !skipPair(gx, gy, gx + side, gy + 1) && a.sand - g.sand >= 2 && g.space() + g.water > 0 &&
                    !cutPair(gx, gy, gx + side, gy) && !cutPair(gx, gy, gx + side, gy + 1)) {
                    int quota = (a.sand - g.sand) / 2;
                    int m = std::min(quota, g.space());
                    if (m) {
                        change(gx, gy, SAND, AIR, m, false); change(gx + side, gy + 1, AIR, SAND, m, false);
                        a.sand -= m; g.sand += m; quota -= m; moved += m;
                    }
                    m = std::min(quota, g.water);
                    if (m) {
                        change(gx, gy, SAND, WATER, m, false); change(gx + side, gy + 1, WATER, SAND, m, false);
                        a.sand -= m; a.water += m; moved += m;
                    }
                }
            }
            // Water levels out with the cell beside it.
            const bool border = exactCell(gx, gy) || exactCell(gx + side, gy);
            if (a.water > 0 && waterBlocked && !skipPair(gx, gy, gx + side, gy)) {
                const int difference = a.level() - e.level();
                if (difference >= (border ? int(LEVEL_BORDER) : int(LEVEL_COARSE))) {
                    const int m = std::min({difference / 2, a.water, e.space()});
                    if (m && !cutPair(gx, gy, gx + side, gy)) {
                        change(gx, gy, WATER, AIR, m, false); change(gx + side, gy, AIR, WATER, m, true);
                        a.water -= m; moved += m;
                    }
                }
            }
        }
        return moved;
    }

    // Can this cell be part of a sheet of water resting on something?
    bool sheetCell(int gx, int gy) const {
        if (!validCell(gx, gy) || regions_[regionOfCell(gx, gy)].kind != K_COARSE) return false;
        const Info a = info(gx, gy);
        if (a.space() + a.water == 0) return false;
        const Info d = info(gx, gy + 1);
        return !(a.down & d.up) || d.space() == 0;
    }
    bool openSide(int gx, int gy) const { return (info(gx, gy).right & info(gx + 1, gy).left) != 0; }

    // Levels the water of the run of coarse cells that contains (gx, gy):
    // neighbours in the row, open to each other, where water cannot fall.
    // Cell-to-cell transfers alone leave a slope of one pixel per cell on a
    // large lake and take a time that grows with its area. Runs are cut every
    // SHEET cells, and the cell rule carries water across the cuts. Returns
    // the pixels moved and the last cell of the run in `end`.
    enum { SHEET = 128 };
    int levelSheet(int gx, int gy, int& end) {
        end = gx;
        if (!sheetCell(gx, gy)) return 0;
        int first = gx;
        while (first % SHEET && sheetCell(first - 1, gy) && openSide(first - 1, gy)) --first;
        while ((end + 1) % SHEET && sheetCell(end + 1, gy) && openSide(end, gy)) ++end;
        const int n = end - first + 1;
        if (n < 2) return 0;
        int base[SHEET], water[SHEET], total = 0;
        for (int k = 0; k < n; ++k) {
            const Info c = info(first + k, gy);
            base[k] = c.rock + c.sand;
            water[k] = c.water;
            total += c.water;
        }
        if (!total) return 0;
        // Highest level T that the water can fill everywhere it reaches; the
        // remainder goes to the leftmost cells, so a level sheet is not touched.
        const auto filled = [&](int level) {
            int sum = 0;
            for (int k = 0; k < n; ++k) sum += std::clamp(level - base[k], 0, CELL * CELL - base[k]);
            return sum;
        };
        int level = 0;
        while (level < CELL * CELL && filled(level + 1) <= total) ++level;
        int rest = total - filled(level), moved = 0;
        for (int k = 0; k < n; ++k) {
            int target = std::clamp(level - base[k], 0, CELL * CELL - base[k]);
            if (rest && base[k] <= level && level < CELL * CELL) { ++target; --rest; }
            if (target > water[k]) { change(first + k, gy, AIR, WATER, target - water[k], true); moved += target - water[k]; }
            else if (target < water[k]) change(first + k, gy, WATER, AIR, water[k] - target, false);
        }
        return moved;
    }

    // ---- water levelling by basin ----
    // Pressure passes through cells full of water: the free surfaces above a
    // connected set of full cells tend to the same height, whatever the path
    // between them (a lake, two arms of a siphon). Works on cells at every
    // level; in a fine region it takes and puts pixels. A film of water that
    // runs down a slope has no full cell and is left to the other rules.
    //
    // Two cells are connected only through water pixels that touch: in a cell
    // that also holds rock or sand, the traversal follows the water it
    // entered by (a wall one pixel thick inside a cell separates two basins).
    // A basin is traversed whole, over several updates when it is larger than
    // the budget of one update (basin_), and its surfaces are compared at the
    // end. What changes during a long traversal is seen at the next one.
    enum { BASIN_SLICE = 2048, BASIN_LIMIT = 1 << 18, BASIN_BUDGET = 4096, BASIN_PAIRS = 8, BASIN_STEP = 16, BASIN_MIN_WATER = 16 };
    bool fullCell(const Info& c) const { return c.space() == 0 && c.water >= BASIN_MIN_WATER; }
    // Height of the content of a cell above the bottom of the world, in pixels of one cell (64 per row of cells).
    int altitude(int gy, const Info& c) const { return (ny_ * CELLS - 1 - gy) * (CELL * CELL) + c.level(); }

    // The pixels of a cell that hold water (or, with `open`, anything but
    // rock), one bit per pixel: bit y * 8 + x. Amounts per cell are laid out
    // as materialize does.
    std::uint64_t cellBits(int gx, int gy, bool open) const {
        const Region& r = regions_[regionOfCell(gx, gy)];
        const int cx = gx % CELLS, cy = gy % CELLS, c = cy * CELLS + cx;
        const auto wanted = [open](std::uint8_t m) { return open ? m != ROCK : m == WATER; };
        std::uint64_t bits = 0;
        if (r.kind == K_UNIFORM) return wanted(r.uniform) ? ~std::uint64_t(0) : 0;
        if (r.kind == K_FINE) {
            const std::uint8_t* base = r.pixels.get() + cy * CELL * REGION + cx * CELL;
            for (int y = 0; y < CELL; ++y)
                for (int x = 0; x < CELL; ++x) bits |= std::uint64_t(wanted(base[y * REGION + x])) << (y * CELL + x);
        } else if (r.kind == K_FROZEN) {
            for (int y = 0; y < CELL; ++y)
                for (int x = 0; x < CELL; ++x) bits |= std::uint64_t(wanted(pixelAt(gx * CELL + x, gy * CELL + y))) << (y * CELL + x);
        } else {
            const Summary& s = *r.summary;
            int sand = s.sand[c], water = s.water[c];
            for (int y = CELL - 1; y >= 0; --y)
                for (int x = 0; x < CELL; ++x) {
                    const bool rock = r.rockRows ? ((r.rockRows[cy * CELL + y] >> (cx * CELL + x)) & 1u) != 0 : s.rock[c] != 0;
                    std::uint8_t m = AIR;
                    if (rock) m = ROCK;
                    else if (sand) { m = SAND; --sand; }
                    else if (water) { m = WATER; --water; }
                    bits |= std::uint64_t(wanted(m)) << (y * CELL + x);
                }
        }
        return bits;
    }
    // Water and air change places: water rises in a cell only if its air can
    // reach the surface that the water leaves, through pixels that are not
    // rock, in cells that are not full. A bubble under a ceiling stays, as
    // with the pixel rule. The usual path is tried first: straight up from
    // both surfaces, then across at the highest row that both reach (the
    // open sky). Otherwise a search goes towards the other surface; when it
    // finds no path within AIR_SEARCH cells the transfer waits.
    enum { AIR_SEARCH = 4096, AIR_RUN = 1 << 16, AIR_SEARCHES = 4 };
    bool airEscapes(int gx, int gy, int tx, int ty) {
        if (airOverhead(gx, gy, tx, ty)) return true;
        if (airSearches_ >= AIR_SEARCHES) return false; // enough searches for this basin at this update
        ++airSearches_;
        return airSearch(gx, gy, tx, ty);
    }
    // Moves to the next cell in direction d (up, left, right, down) if the air reached so far passes.
    bool airStep(int& x, int& y, int d, std::uint64_t& reached) {
        const int dx[4] = {0, -1, 1, 0}, dy[4] = {-1, 0, 0, 1};
        const int ox = x + dx[d], oy = y + dy[d];
        const std::uint64_t seeds = across(reached, d);
        if (!seeds || !validCell(ox, oy)) return false;
        const Info o = countedInfo(ox, oy);
        if (o.space() == 0) return false;
        const std::uint64_t found = o.rock ? spread(seeds, cellBits(ox, oy, true)) : ~std::uint64_t(0);
        if (!found) return false;
        x = ox;
        y = oy;
        reached = found;
        return true;
    }
    bool airOverhead(int ax, int ay, int bx, int by) {
        if (std::abs(ax - bx) > AIR_RUN) return false;
        if (airAcross(ax, ay, bx, by, std::min(ay, by))) return true; // two surfaces of one lake
        const auto climb = [&](int x, int y, std::vector<std::uint64_t>& rows) { // the air reached in each row, upwards
            std::uint64_t reached = ~std::uint64_t(0); // a surface cell holds only air and water
            rows.assign(1, reached);
            while (airStep(x, y, 0, reached)) rows.push_back(reached);
            return y;
        };
        const int row = std::max(climb(ax, ay, climbA_), climb(bx, by, climbB_));
        if (row > ay || row > by || row == std::min(ay, by)) return false;
        return airAcross(ax, ay, bx, by, row);
    }
    // The same path with its crossing at a given row.
    bool airAcross(int ax, int ay, int bx, int by, int row) {
        const auto climb = [&](int x, int y, std::uint64_t& reached) {
            reached = ~std::uint64_t(0);
            while (y > row)
                if (!airStep(x, y, 0, reached)) return false;
            return true;
        };
        std::uint64_t reached = 0, arrival = 0;
        if (!climb(ax, ay, reached) || !climb(bx, by, arrival)) return false;
        int x = ax, y = row;
        const int d = bx > ax ? 2 : 1;
        bool clear = reached == ~std::uint64_t(0);
        while (x != bx) {
            // A run of cells without rock already crossed for this basin is not walked again.
            if (clear && row == skyRow_ && x >= skyFirst_ && x <= skyLast_ && (d == 2 ? x < skyLast_ : x > skyFirst_)) {
                x = d == 2 ? std::min(bx, skyLast_) : std::max(bx, skyFirst_);
                continue;
            }
            if (!airStep(x, y, d, reached)) return false;
            clear = clear && reached == ~std::uint64_t(0);
        }
        if (!(reached & arrival)) return false;
        if (clear) {
            const int first = std::min(ax, bx), last = std::max(ax, bx);
            if (row == skyRow_ && first <= skyLast_ && last >= skyFirst_) {
                skyFirst_ = std::min(skyFirst_, first);
                skyLast_ = std::max(skyLast_, last);
            } else {
                skyRow_ = row;
                skyFirst_ = first;
                skyLast_ = last;
            }
        }
        return true;
    }
    bool airSearch(int gx, int gy, int tx, int ty) {
        const int width = nx_ * CELLS;
        const auto distance = [&](int x, int y) { return std::abs(x - tx) + std::abs(y - ty); };
        airSeen_.clear();
        airHeap_.clear();
        const auto later = [](const AirStep& a, const AirStep& b) { return a.distance != b.distance ? a.distance > b.distance : a.cell > b.cell; };
        airSeen_[gy * width + gx] = ~std::uint64_t(0); // a surface cell holds only air and water
        airHeap_.push_back(AirStep{distance(gx, gy), gy * width + gx, ~std::uint64_t(0)});
        while (!airHeap_.empty()) {
            std::pop_heap(airHeap_.begin(), airHeap_.end(), later);
            const AirStep step = airHeap_.back();
            airHeap_.pop_back();
            if (step.distance == 0) return true;
            const int x = step.cell % width, y = step.cell / width;
            const int dx[4] = {0, -1, 1, 0}, dy[4] = {-1, 0, 0, 1};
            for (int d = 0; d < 4; ++d) {
                const int ox = x + dx[d], oy = y + dy[d];
                const std::uint64_t seeds = across(step.reached, d);
                if (!seeds || !validCell(ox, oy)) continue;
                const Info o = countedInfo(ox, oy);
                if (o.space() == 0) continue;
                const std::uint64_t found = o.rock ? spread(seeds, cellBits(ox, oy, true)) : ~std::uint64_t(0);
                if (!found) continue;
                const int key = oy * width + ox;
                const auto known = airSeen_.find(key);
                if (known != airSeen_.end()) {
                    if (!(found & ~known->second)) continue;
                    known->second |= found;
                } else {
                    if (airSeen_.size() >= AIR_SEARCH) return false;
                    airSeen_[key] = found;
                }
                airHeap_.push_back(AirStep{distance(ox, oy), key, found});
                std::push_heap(airHeap_.begin(), airHeap_.end(), later);
            }
        }
        return false;
    }

    struct Surface { int altitude, gx, gy; };
    // The traversal of one basin: the cells full of water reached so far,
    // each with the water pixels it was reached by, and the free surfaces
    // found above them.
    struct Basin {
        std::vector<int> cells;
        std::vector<std::uint64_t> reach;
        std::size_t next = 0;
        std::vector<Surface> surfaces;
        struct Mixed { std::uint64_t water = 0, reached = 0; bool read = false; };
        std::unordered_map<int, Mixed> mixed; // the cells that are not water only: their water, and what was reached of it
        bool active = false;
    };
    bool seeCell(int x, int y) { // true the first time in this round of traversals
        Region& r = regions_[regionOfCell(x, y)];
        if (r.seenTick != basinEpoch_) { r.seenTick = basinEpoch_; r.seen = 0; }
        const std::uint64_t bit = std::uint64_t(1) << ((y % CELLS) * CELLS + x % CELLS);
        if (r.seen & bit) return false;
        r.seen |= bit;
        return true;
    }
    Info countedInfo(int gx, int gy) {
        if (validCell(gx, gy)) countFine(regions_[regionOfCell(gx, gy)]);
        return info(gx, gy);
    }

    bool startBasin(int gx, int gy) {
        if (!seeCell(gx, gy)) return false;
        Basin& b = basin_;
        b.cells.clear();
        b.reach.clear();
        b.surfaces.clear();
        b.mixed.clear();
        b.next = 0;
        std::uint64_t reached = ~std::uint64_t(0);
        const int key = gy * (nx_ * CELLS) + gx;
        if (info(gx, gy).water != CELL * CELL) { // one of its bodies of water
            const std::uint64_t water = cellBits(gx, gy, false);
            reached = spread(water & (~water + 1), water);
            b.mixed[key] = Basin::Mixed{water, reached, true};
        }
        b.cells.push_back(key);
        b.reach.push_back(reached);
        b.active = true;
        return true;
    }

    // Goes on with the traversal within the budget. True when it is complete.
    bool exploreBasin(int& budget) {
        Basin& b = basin_;
        const int width = nx_ * CELLS;
        while (b.next < b.cells.size()) {
            if (budget <= 0) return false;
            --budget;
            const int x = b.cells[b.next] % width, y = b.cells[b.next] / width;
            std::uint64_t reached = b.reach[b.next];
            ++b.next;
            const Info c = countedInfo(x, y);
            if (!fullCell(c)) continue; // it has changed since it was reached
            if (c.water != CELL * CELL) { // read again: the traversal may have waited since it was reached
                const std::uint64_t water = cellBits(x, y, false);
                reached = spread(reached & water, water);
            }
            const int dx[4] = {0, -1, 1, 0}, dy[4] = {-1, 0, 0, 1};
            for (int d = 0; d < 4; ++d) {
                const int ox = x + dx[d], oy = y + dy[d];
                const std::uint64_t seeds = across(reached, d);
                if (!seeds || !validCell(ox, oy)) continue;
                const Info o = countedInfo(ox, oy);
                const int key = oy * width + ox;
                if (!fullCell(o)) {
                    if (d == 0 && o.rock + o.sand == 0) b.surfaces.push_back(Surface{altitude(oy, o), ox, oy}); // free surface above a full cell
                    continue;
                }
                std::uint64_t found = ~std::uint64_t(0);
                if (o.water == CELL * CELL) {
                    if (!seeCell(ox, oy)) continue;
                } else {
                    Basin::Mixed& known = b.mixed[key];
                    if (!known.read) {
                        known.water = cellBits(ox, oy, false);
                        known.read = true;
                    }
                    if (!(seeds & known.water & ~known.reached)) continue; // nothing new enters by this side
                    found = spread(seeds, known.water);
                    known.reached |= found;
                    seeCell(ox, oy);
                }
                if (b.cells.size() >= BASIN_LIMIT) continue; // a larger basin is levelled in parts
                b.cells.push_back(key);
                b.reach.push_back(found);
            }
        }
        return true;
    }

    // The highest surfaces of the basin give to the lowest ones that can take water.
    void settleBasin() {
        Basin& b = basin_;
        b.active = false;
        airSearches_ = 0;
        skyRow_ = -1;
        std::vector<Surface>& surfaces = b.surfaces;
        if (surfaces.size() < 2) return;
        std::sort(surfaces.begin(), surfaces.end(), [](const Surface& a, const Surface& c) {
            return a.altitude != c.altitude ? a.altitude < c.altitude : a.gy != c.gy ? a.gy < c.gy : a.gx < c.gx;
        });
        surfaces.erase(std::unique(surfaces.begin(), surfaces.end(), [](const Surface& a, const Surface& c) { return a.gx == c.gx && a.gy == c.gy; }),
                       surfaces.end());
        const int width = nx_ * CELLS;
        const std::size_t allowed = BASIN_PAIRS * (1 + b.cells.size() / BASIN_SLICE);
        std::size_t low = 0, high = surfaces.size() - 1;
        for (std::size_t pairs = 0; low < high && pairs < allowed; ++pairs, ++low, --high) {
            Surface from = surfaces[high];
            Info a = countedInfo(from.gx, from.gy);
            const int top = altitude(from.gy, a);
            std::uint64_t source = ~std::uint64_t(0);
            if (a.water == 0) { // the surface is the top of the full cell below
                ++from.gy;
                a = countedInfo(from.gx, from.gy);
                const auto known = b.mixed.find(from.gy * width + from.gx);
                if (known != b.mixed.end()) source = known->second.reached;
            }
            // A pocket of air under a ceiling is skipped.
            while (low < high && top - surfaces[low].altitude >= BASIN_STEP &&
                   !airEscapes(surfaces[low].gx, surfaces[low].gy, surfaces[high].gx, surfaces[high].gy)) ++low;
            if (low >= high) break;
            const Surface& to = surfaces[low];
            const Info c = countedInfo(to.gx, to.gy);
            const int difference = top - altitude(to.gy, c);
            if (difference < BASIN_STEP) break;
            int m = std::min({difference / 2, a.water, c.space(), CELL * CELL / 2});
            if (m <= 0) continue;
            m = change(from.gx, from.gy, WATER, AIR, m, false, source);
            if (m > 0) change(to.gx, to.gy, AIR, WATER, m, true);
        }
    }

    // The cells of a fine region are counted once for the whole levelling.
    void countFine(Region& r) {
        if (r.kind != K_FINE || r.summaryTick == basinTick_) return;
        if (!r.summary) r.summary.reset(new Summary);
        summarize(r.pixels.get(), *r.summary);
        r.summaryTick = basinTick_;
    }

    // Levelling works by rounds. A round takes the regions that asked for
    // it since the round before (a large world starts with every region
    // that holds water) and traverses each of their basins once, within a
    // budget of cells per update; a traversal that the budget interrupts
    // goes on at the next update. The regions that a transfer changes ask
    // for the next round, so a basin is traversed again until it rests.
    void levelBasins(const std::vector<int>& list) {
        const auto wait = [&](int i) {
            Region& region = regions_[i];
            if (region.inBasin || region.kind == K_UNIFORM) return; // a uniform region has no surface
            region.inBasin = true;
            basinNext_.push_back(i);
        };
        if (basinAll_) {
            basinAll_ = false;
            for (int i = 0; i < int(regions_.size()); ++i) wait(i);
        }
        for (int i : list) wait(i);
        struct Counted { // info() reads the counts of fine regions only inside this function
            std::uint32_t& tick;
            ~Counted() { tick = 0; }
        } counted{basinTick_};
        basinTick_ = step_ / COARSE_PERIOD + 1;
        int budget = BASIN_BUDGET;
        if (basin_.active) {
            if (!exploreBasin(budget)) return;
            settleBasin();
        }
        while (budget > 0) {
            if (basinHead_ == basinPending_.size()) { // next round
                if (basinNext_.empty()) break;
                basinPending_.clear();
                basinPending_.swap(basinNext_);
                basinHead_ = 0;
                for (int i : basinPending_) regions_[i].inBasin = false;
                ++basinEpoch_;
            }
            const int i = basinPending_[basinHead_];
            if (regions_[i].kind != K_UNIFORM) {
                const int rx = i % nx_, ry = i / nx_;
                budget -= CELLS * CELLS;
                for (int c = 0; c < CELLS * CELLS; ++c) {
                    const int gx = rx * CELLS + c % CELLS, gy = ry * CELLS + c / CELLS;
                    if (!fullCell(countedInfo(gx, gy)) || !startBasin(gx, gy)) continue;
                    if (!exploreBasin(budget)) return; // this region is examined again once the traversal is over
                    settleBasin();
                }
            }
            ++basinHead_;
        }
    }

    void coarseUpdate() {
        decoded_ = -1; // levels may have changed since the last update
        std::vector<int> list;
        list.swap(coarseList_);
        // Bottom rows first, so that a column falls together; the order is
        // fixed, so the result does not depend on how regions were woken.
        std::sort(list.begin(), list.end(), [](int a, int b) { return a > b; });
        for (int i : list) regions_[i].inCoarse = false;
        const bool flip = (step_ / COARSE_PERIOD) & 1u;
        int examined = 0;
        for (int i : list) {
            Region& region = regions_[i];
            if (region.kind == K_UNIFORM && (region.uniform == ROCK || region.uniform == AIR)) continue;
            const int rx = i % nx_, ry = i / nx_;
            const bool fine = region.kind == K_FINE;
            if (fine) {
                bool border = false;
                forNeighbours(i, [&](int n) { border |= regions_[n].kind != K_FINE; });
                if (!border) continue;
            }
            ++examined;
            int moved = 0;
            for (int cy = CELLS - 1; cy >= 0; --cy)
                for (int k = 0; k < CELLS; ++k) {
                    const int cx = flip ? CELLS - 1 - k : k;
                    // Only the edge cells of a fine region can reach a coarse cell.
                    if (fine && cx > 0 && cx < CELLS - 1 && cy > 0 && cy < CELLS - 1) continue;
                    moved += updateCell(rx * CELLS + cx, ry * CELLS + cy, flip);
                }
            if (region.kind == K_COARSE)
                for (int cy = 0; cy < CELLS; ++cy)
                    for (int cx = 0, end = 0; cx < CELLS; cx = end % CELLS + 1) {
                        moved += levelSheet(rx * CELLS + cx, ry * CELLS + cy, end);
                        if (end / CELLS != rx) break; // the run goes on in the next region
                    }
            // An empty coarse region needs no storage.
            if (!moved && region.kind == K_COARSE && !region.inCoarse && !region.rockRows) {
                const Summary& s = *region.summary;
                bool empty = true;
                for (int c = 0; c < CELLS * CELLS && empty; ++c) empty = !s.sand[c] && !s.water[c] && !s.rock[c];
                if (empty) {
                    region.summary.reset();
                    region.kind = K_UNIFORM;
                    region.uniform = AIR;
                }
            }
        }
        if (level_) levelBasins(list);
        lastCoarse_ = examined;
    }

    const int w_, h_, nx_, ny_;
    const std::uint32_t seed_;
    std::uint32_t step_ = 0;
    std::vector<Region> regions_;
    std::vector<int> awake_, run_, coarseList_, stray_, fresh_, basinPending_, basinNext_;
    Basin basin_;
    std::uint32_t basinEpoch_ = 0; // round of levelling (seenTick of the regions)
    std::unordered_map<int, std::uint64_t> airSeen_;
    std::vector<AirStep> airHeap_;
    std::vector<std::uint64_t> climbA_, climbB_;
    int airSearches_ = 0, skyRow_ = -1, skyFirst_ = 0, skyLast_ = 0;
    std::vector<int> thermal_, heatRun_, heatWork_;
    std::vector<std::uint8_t> activeHeat_;
    int lastThermal_ = 0;
    std::size_t basinHead_ = 0;
    std::uint32_t basinTick_ = 0;
    bool basinAll_ = true;
    std::vector<Range> want_, keep_;
    std::vector<sbx_focus> hostFocus_;
    std::vector<std::int64_t> body_; // pixels held by the host's bodies, sorted
    std::vector<std::unique_ptr<Group>> groups_; // bodies near each other, their windows and solvers (occupy)
    std::vector<Plan> plans_;                    // of the call in progress, one per group
    std::unordered_map<int, std::unique_ptr<std::uint8_t[]>> peeked_;
    std::vector<const std::uint8_t*> peekRegions_; // pixels of the regions of the window, null until read
    int peekX_ = 0, peekY_ = 0, peekWidth_ = 0;
    int focusMode_ = FOCUS_ALL;
    bool sleep_ = true, level_ = true, focusDirty_ = true;
    int lastFine_ = 0, lastCoarse_ = 0;
    mutable int decoded_ = -1; // frozen region held in decodedPixels_
    mutable std::unique_ptr<std::uint8_t[]> decodedPixels_;
};

// ---- settings ----
const char* const FOCUS_VALUES[] = {"tout", "centre", "aucun", "hote"};
const char* const FOCUS_LABELS[] = {"TOUT", "CENTRE", "AUCUN", "HOTE"};
const char* const SLEEP_VALUES[] = {"oui", "non"};
const char* const SLEEP_LABELS[] = {"OUI", "NON"};
const SbxReglage SETTINGS[] = {
    {"focus", "ZONE FINE", 4, FOCUS_VALUES, FOCUS_LABELS, 1},
    {"sommeil", "SOMMEIL", 2, SLEEP_VALUES, SLEEP_LABELS, 1},
    {"niveau", "MISE A NIVEAU", 2, SLEEP_VALUES, SLEEP_LABELS, 1},
};
const int PRESET_ALL[] = {FOCUS_ALL, 0, 0}, PRESET_CENTRE[] = {FOCUS_CENTRE, 0, 0}, PRESET_FAR[] = {FOCUS_NONE, 0, 0};
const SbxPrereglage PRESETS[] = {
    {"multi-echelle", "MULTI-ECHELLE", PRESET_ALL},
    {"multi-echelle-centre", "MULTI-ECHELLE CENTRE FIN", PRESET_CENTRE},
    {"multi-echelle-lointain", "MULTI-ECHELLE TOUT GROSSIER", PRESET_FAR},
};

World* build(int width, int height, std::uint32_t seed, sbx_multiscale_source source, void* user,
             const sbx_focus* rects, int count, bool hostFocus, const int* values, const std::int16_t* temperature = nullptr) {
    // Region indices and cell coordinates are ints.
    if (width < 1 || height < 1 || width > (1 << 30) || height > (1 << 30) || !source) return nullptr;
    const std::int64_t nx = (std::int64_t(width) + 2 + REGION - 1) / REGION, ny = (std::int64_t(height) + 2 + REGION - 1) / REGION;
    if (nx * ny > (std::int64_t(1) << 26)) return nullptr;
    buildTables();
    World* world = nullptr;
    try {
        world = new World(width, height, seed, values ? values : PRESET_ALL);
        if (hostFocus) world->setFocus(rects, count);
        world->load(source, user);
        if (temperature) world->loadTemperature(temperature);
        return world;
    } catch (...) { // memory, or more regions than a vector can hold
    }
    delete world;
    return nullptr;
}

void sceneSource(void* user, int x, int y, int width, int height, std::uint8_t* out) {
    const SbxScene* scene = static_cast<const SbxScene*>(user);
    for (int row = 0; row < height; ++row)
        std::memcpy(out + std::size_t(row) * width, scene->materiaux + std::size_t(y + row) * scene->largeur + x, std::size_t(width));
}

// No exception may cross the C contract. After a memory failure inside step
// the world can only be destroyed: a transfer may have been cut in two.
void* create(const SbxScene* scene, const int* values) {
    return build(scene->largeur, scene->hauteur, scene->graine, sceneSource, const_cast<SbxScene*>(scene), nullptr, 0, false, values, scene->temperature);
}
void destroy(void* p) { delete static_cast<World*>(p); }
void advance(void* p, int steps) {
    try {
        static_cast<World*>(p)->step(steps);
    } catch (...) {
    }
}
void deposit(void* p, int x, int y, int radius, int material) {
    try {
        static_cast<World*>(p)->deposit(x, y, radius, material);
    } catch (...) {
    }
}
void materials(void* p, std::uint8_t* out) {
    const World* world = static_cast<World*>(p);
    try {
        world->readRegion(0, 0, world->width(), world->height(), out);
    } catch (...) {
    }
}
int inspect(void* p, int x, int y, SbxPixel* pixel) {
    try {
        return static_cast<World*>(p)->inspect(x, y, pixel);
    } catch (...) {
        return 0;
    }
}
void statistics(void* p, char* text, int size) {
    if (text && size > 0) static_cast<World*>(p)->statistics(text, size);
}
int setting(void* p, int index, int value) { return static_cast<World*>(p)->setting(index, value); }
std::int64_t waterMass(void* p) { return static_cast<World*>(p)->mass(WATER); }
std::int64_t sandMass(void* p) { return static_cast<World*>(p)->mass(SAND); }
void shades(void* p, std::uint8_t* out) { static_cast<World*>(p)->shades(out); }
// All the water is free water, one unit per pixel: sand holds none here.
int waterStorage(void* p, SbxEauSable* out) {
    if (!p || !out) return 0;
    *out = SbxEauSable{static_cast<World*>(p)->mass(WATER), 0, 1};
    return 1;
}
int occupy(void* p, const SbxBande* spans, int count) {
    if (count < 0 || (count > 0 && !spans)) return 0;
    try {
        return static_cast<World*>(p)->occupy(spans, count);
    } catch (...) {
        return 0;
    }
}
void stir(void* p, const SbxContactEau* contacts, int count) {
    try {
        for (int i = 0; i < count; ++i) static_cast<World*>(p)->stir(contacts[i]);
    } catch (...) {
    }
}

} // namespace

extern "C" const SbxMoteur sbx_moteur_multi_echelle = {
    "multi-echelle", "MULTI-ECHELLE", SBX_DETERMINISTE | SBX_ETAT_LOCAL, SBX_TOUS_MATERIAUX,
    SBX_BIT(SBX_EAU) | SBX_BIT(SBX_SABLE) | SBX_BIT(SBX_ROCHE),
    int(sizeof SETTINGS / sizeof SETTINGS[0]), SETTINGS, int(sizeof PRESETS / sizeof PRESETS[0]), PRESETS,
    "regions de 64 ; zone fine : blocs 2x2 du principal sans passes de surface ni de flux, sommeil apres 96 pas sans mouvement vertical ; hors zone : pixels geles au repos, sinon mailles de 8 mises a jour tous les 8 pas ; marges de 1 et 2 regions ; mise a niveau par bassin tous les 8 pas, ecart de 16/64 de maille ; chaleur : conduction tous les 16 pas, 2/16 (air) 6/16 (eau, roche) 4/16 (sable) de l ecart par arete, repos sous 0,01 degre",
    create, destroy, advance, deposit, materials, inspect, statistics, setting, waterMass, nullptr, sandMass, stir, occupy,
    nullptr, shades, waterStorage, nullptr, nullptr, nullptr, nullptr, nullptr,
    nullptr, nullptr, nullptr, nullptr
};

// ---- functions specific to this engine (sandboxer/multiscale.h) ----
extern "C" {

SBX_API int sbx_multiscale_set_focus(sbx_world* world, const sbx_focus* rectangles, int count) {
    if (!world || count < 0 || (count > 0 && !rectangles)) return 0;
    try {
        return reinterpret_cast<World*>(world)->setFocus(rectangles, count);
    } catch (...) {
        return 0;
    }
}

SBX_API sbx_world* sbx_multiscale_world_create(int width, int height, std::uint32_t seed, sbx_multiscale_source source,
                                               void* user, const sbx_focus* rectangles, int count,
                                               const int* setting_values) {
    if (count < 0 || (count > 0 && !rectangles)) return nullptr;
    return reinterpret_cast<sbx_world*>(build(width, height, seed, source, user, rectangles, count, true, setting_values));
}

SBX_API int sbx_multiscale_read_region(sbx_world* world, int x, int y, int width, int height, std::uint8_t* out) {
    if (!world || !out || width < 1 || height < 1) return 0;
    try {
        reinterpret_cast<World*>(world)->readRegion(x, y, width, height, out);
        return 1;
    } catch (...) {
        return 0;
    }
}

SBX_API int sbx_multiscale_read_temperature(sbx_world* world, int x, int y, int width, int height, std::int16_t* out) {
    if (!world || !out || width < 1 || height < 1) return 0;
    reinterpret_cast<World*>(world)->readTemperature(x, y, width, height, out);
    return 1;
}

SBX_API int sbx_multiscale_add_heat(sbx_world* world, int x, int y, int tenths) {
    if (!world) return 0;
    try {
        return reinterpret_cast<World*>(world)->addHeat(x, y, tenths);
    } catch (...) {
        return 0;
    }
}

SBX_API int sbx_multiscale_statistics(sbx_world* world, sbx_multiscale_stats* out) {
    if (!world || !out) return 0;
    *out = reinterpret_cast<World*>(world)->stats();
    return 1;
}

} // extern "C"
