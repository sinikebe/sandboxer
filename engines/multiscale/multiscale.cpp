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

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <memory>
#include <new>
#include <cmath>
#include <numeric>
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
    std::uint32_t seenTick = 0;               // basin levelling: cells visited at this coarse update
    std::uint64_t seen = 0;
    bool inBasin = false;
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

struct Range { int x0, y0, x1, y1; }; // regions, x1 and y1 excluded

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
    // the pixel rule is kept exact, and any other starts coarse.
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
                } else if (flags[rx]) {
                    coarsen(i, px);
                    wakeCoarse(i);
                } else {
                    compress(i, px);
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
        std::uint8_t m = AIR;
        readRegion(x, y, 1, 1, &m);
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
            if (value == 0 && !level_) basinAll_ = true; // what rested without levelling is examined again
            if (value == 0 || value == 1) level_ = value == 0;
            return level_ ? 0 : 1;
        }
        return -1;
    }

    // Replaces the union of the host's bodies. Matter in the pixels the
    // bodies enter moves to the pixels they leave, then to the nearest air.
    // Returns 0, with nothing changed, when some matter has no place.
    int occupy(const sbx_span* spans, int count) {
        std::vector<std::int64_t> proposed;
        for (int k = 0; k < count; ++k) {
            const sbx_span& b = spans[k];
            if (b.y < 0 || b.y >= h_) continue;
            for (int x = std::max(b.x0, 0); x < std::min(b.x1, w_); ++x) {
                const std::int64_t key = pack(x + 1, b.y + 1);
                const int i = regionOfPixel(x + 1, b.y + 1);
                if (regions_[i].kind != K_FINE) {
                    promote(i);
                    if (!regions_[i].inStray) { regions_[i].inStray = true; stray_.push_back(i); }
                }
                // Native rock stays in the solver; a body keeps what it holds.
                if (*pixel(x + 1, b.y + 1) == ROCK && !std::binary_search(body_.begin(), body_.end(), key)) continue;
                proposed.push_back(key);
            }
        }
        std::sort(proposed.begin(), proposed.end());
        proposed.erase(std::unique(proposed.begin(), proposed.end()), proposed.end());
        if (proposed == body_) return 1;
        std::vector<std::int64_t> entering, leaving;
        std::set_difference(proposed.begin(), proposed.end(), body_.begin(), body_.end(), std::back_inserter(entering));
        std::set_difference(body_.begin(), body_.end(), proposed.begin(), proposed.end(), std::back_inserter(leaving));
        const auto in = [](const std::vector<std::int64_t>& set, std::int64_t key) { return std::binary_search(set.begin(), set.end(), key); };

        // Plan first: nothing is written before every displaced pixel has a
        // place. The pixels the bodies leave take what they enter; what is
        // left over goes to the nearest air reached through water (through
        // sand too when sand is displaced), in one search for all of it.
        std::vector<std::pair<std::int64_t, std::uint8_t>> moves; // destination, material
        std::size_t freed = 0;
        bool sand = false;
        std::vector<std::uint8_t> surplus;
        for (std::int64_t e : entering) {
            const std::uint8_t material = *pixel(unpackX(e), unpackY(e));
            if (material != WATER && material != SAND) continue;
            if (freed < leaving.size()) moves.emplace_back(leaving[freed++], material);
            else { surplus.push_back(material); sand |= material == SAND; }
        }
        if (!surplus.empty()) {
            // Sand first: it takes the nearest places.
            std::sort(surplus.begin(), surplus.end(), std::greater<std::uint8_t>());
            std::unordered_set<std::int64_t> visited(entering.begin(), entering.end());
            std::vector<std::int64_t> queue(entering.begin(), entering.end());
            std::size_t placed = 0;
            for (std::size_t j = 0; j < queue.size() && placed < surplus.size() && queue.size() < BODY_SEARCH; ++j) {
                const int qx = unpackX(queue[j]), qy = unpackY(queue[j]);
                const int dx[4] = {0, -1, 1, 0}, dy[4] = {-1, 0, 0, 1};
                for (int d = 0; d < 4 && placed < surplus.size(); ++d) {
                    const int sx = qx + dx[d], sy = qy + dy[d];
                    const std::uint8_t* q = pixel(sx, sy);
                    if (!q) continue; // outside the fine zone: a wall
                    const std::int64_t key = pack(sx, sy);
                    if (!visited.insert(key).second) continue;
                    if (in(body_, key)) continue; // kept by a body, or already given above
                    if (*q == ROCK || (*q == SAND && !sand)) continue;
                    if (*q == AIR) moves.emplace_back(key, surplus[placed++]);
                    else queue.push_back(key);
                }
            }
            if (placed < surplus.size()) return 0;
        }
        std::vector<int> touched;
        touched.reserve(entering.size() + leaving.size() + moves.size()); // nothing may fail once pixels are written
        const auto touch = [&](std::int64_t key) { touched.push_back(regionOfPixel(unpackX(key), unpackY(key))); };
        for (std::int64_t e : entering) {
            *pixel(unpackX(e), unpackY(e)) = ROCK;
            ++regions_[regionOfPixel(unpackX(e), unpackY(e))].bodies;
            touch(e);
        }
        for (std::int64_t l : leaving) {
            *pixel(unpackX(l), unpackY(l)) = AIR;
            --regions_[regionOfPixel(unpackX(l), unpackY(l))].bodies;
            touch(l);
        }
        for (const auto& move : moves) {
            *pixel(unpackX(move.first), unpackY(move.first)) = move.second;
            touch(move.first);
        }
        std::sort(touched.begin(), touched.end());
        touched.erase(std::unique(touched.begin(), touched.end()), touched.end());
        for (int i : touched) {
            wakeFine(i, 0);
            wakeCoarse(i);
            forNeighbours(i, [&](int n) { if (regions_[n].kind == K_FINE) wakeFine(n, 0); });
        }
        body_.swap(proposed);
        return 1;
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
    enum { BODY_SEARCH = 4096 };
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

    // Makes a region writable by the coarse update.
    void makeCoarse(int i) {
        Region& r = regions_[i];
        if (r.kind == K_COARSE || r.kind == K_FINE) return;
        if (decoded_ == i) decoded_ = -1;
        std::uint8_t px[PIXELS];
        materialize(r, px);
        coarsen(i, px);
    }

    void promote(int i) {
        Region& r = regions_[i];
        if (r.kind == K_FINE) return;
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
        if (r.bodies) { // a body of the host is here: retried at each update
            if (!r.inStray) { r.inStray = true; stray_.push_back(i); }
            return;
        }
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
    // chosen from the bottom or from the top of the cell.
    void change(int gx, int gy, int from, int to, int amount, bool bottomFirst) {
        const int i = regionOfCell(gx, gy);
        makeCoarse(i);
        Region& region = regions_[i];
        const int cx = gx % CELLS, cy = gy % CELLS, c = cy * CELLS + cx;
        if (region.kind == K_FINE) {
            std::uint8_t* base = region.pixels.get() + cy * CELL * REGION + cx * CELL;
            int left = amount;
            for (int k = 0; k < CELL && left; ++k) {
                std::uint8_t* row = base + (bottomFirst ? CELL - 1 - k : k) * REGION;
                for (int x = 0; x < CELL && left; ++x)
                    if (row[x] == from) { row[x] = std::uint8_t(to); --left; }
            }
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
    }

    // One cell gives matter to its neighbours. Returns the pixels moved.
    int updateCell(int gx, int gy, bool flip) {
        Info a = info(gx, gy);
        if (a.sand + a.water == 0) return 0;
        int moved = 0;
        Info d = info(gx, gy + 1);
        const bool openDown = (a.down & d.up) != 0;
        if (openDown && !skipPair(gx, gy, gx, gy + 1)) {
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
                if ((e.down & g.up) && !skipPair(gx, gy, gx + side, gy + 1) && a.sand - g.sand >= 2) {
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
                    if (m) {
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
    enum { BASIN_CELLS = 2048, BASIN_BUDGET = 4096, BASIN_PAIRS = 8, BASIN_STEP = 16, BASIN_MIN_WATER = 16 };
    bool fullCell(const Info& c) const { return c.space() == 0 && c.water >= BASIN_MIN_WATER; }
    // Height of the content of a cell above the bottom of the world, in pixels of one cell (64 per row of cells).
    int altitude(int gy, const Info& c) const { return (ny_ * CELLS - 1 - gy) * (CELL * CELL) + c.level(); }

    // Water rises in a cell only if its air can leave: a path of cells that
    // are not full, open to each other, up to the row of the surface that
    // pushes. A bubble under a ceiling stays, as with the pixel rule.
    bool airEscapes(int gx, int gy, int row) const {
        enum { AIR_SEARCH = 96 };
        int cells[AIR_SEARCH], count = 1;
        cells[0] = gy * (nx_ * CELLS) + gx;
        const int width = nx_ * CELLS;
        for (int j = 0; j < count; ++j) {
            const int x = cells[j] % width, y = cells[j] / width;
            if (y <= row) return true;
            const Info c = info(x, y);
            const int dx[3] = {0, -1, 1}, dy[3] = {-1, 0, 0};
            for (int d = 0; d < 3; ++d) {
                const int ox = x + dx[d], oy = y + dy[d];
                if (!validCell(ox, oy)) continue;
                const Info o = info(ox, oy);
                const bool open = d == 0 ? (c.up & o.down) : d == 1 ? (c.left & o.right) : (c.right & o.left);
                if (!open || o.space() == 0) continue;
                const int key = oy * width + ox;
                if (std::find(cells, cells + count, key) != cells + count) continue;
                if (count == AIR_SEARCH) return true; // a large volume of air: taken as open
                cells[count++] = key;
            }
        }
        return false;
    }

    int levelBasin(int gx, int gy, std::uint32_t tick, int& budget) {
        struct Surface { int altitude, gx, gy; };
        std::vector<int>& queue = basinQueue_;
        std::vector<Surface> surfaces;
        const auto see = [&](int x, int y) { // true the first time
            Region& r = regions_[regionOfCell(x, y)];
            countFine(r);
            if (r.seenTick != tick) { r.seenTick = tick; r.seen = 0; }
            const std::uint64_t bit = std::uint64_t(1) << ((y % CELLS) * CELLS + x % CELLS);
            if (r.seen & bit) return false;
            r.seen |= bit;
            return true;
        };
        if (!see(gx, gy)) return 0;
        const int width = nx_ * CELLS;
        queue.assign(1, gy * width + gx);
        for (std::size_t j = 0; j < queue.size() && int(queue.size()) < BASIN_CELLS; ++j) {
            const int x = queue[j] % width, y = queue[j] / width;
            const Info c = info(x, y);
            const int dx[4] = {0, -1, 1, 0}, dy[4] = {-1, 0, 0, 1};
            for (int d = 0; d < 4; ++d) {
                const int ox = x + dx[d], oy = y + dy[d];
                if (!validCell(ox, oy)) continue;
                const Info o = info(ox, oy);
                const bool open = d == 0 ? (c.up & o.down) : d == 1 ? (c.left & o.right) : d == 2 ? (c.right & o.left) : (c.down & o.up);
                if (!open) continue;
                if (fullCell(o)) {
                    if (see(ox, oy)) queue.push_back(oy * width + ox);
                } else if (d == 0 && o.rock + o.sand == 0) {
                    surfaces.push_back(Surface{altitude(oy, o), ox, oy}); // free surface above a full cell
                }
            }
        }
        budget -= int(queue.size());
        if (surfaces.size() < 2) return 0;
        std::sort(surfaces.begin(), surfaces.end(), [](const Surface& a, const Surface& b) {
            return a.altitude != b.altitude ? a.altitude < b.altitude : a.gy != b.gy ? a.gy < b.gy : a.gx < b.gx;
        });
        surfaces.erase(std::unique(surfaces.begin(), surfaces.end(), [](const Surface& a, const Surface& b) { return a.gx == b.gx && a.gy == b.gy; }),
                       surfaces.end());
        int moved = 0;
        // The highest surfaces give to the lowest ones that can take water.
        std::size_t low = 0, high = surfaces.size() - 1;
        for (int pairs = 0; low < high && pairs < BASIN_PAIRS; ++pairs, ++low, --high) {
            Surface from = surfaces[high];
            Info a = info(from.gx, from.gy);
            const int top = altitude(from.gy, a);
            if (a.water == 0) { // the surface is the top of the full cell below
                ++from.gy;
                a = info(from.gx, from.gy);
            }
            // A pocket of air under a ceiling is skipped.
            while (low < high && top - surfaces[low].altitude >= BASIN_STEP && !airEscapes(surfaces[low].gx, surfaces[low].gy, surfaces[high].gy)) ++low;
            if (low >= high) break;
            const Surface& to = surfaces[low];
            const Info b = info(to.gx, to.gy);
            const int difference = top - altitude(to.gy, b);
            if (difference < BASIN_STEP) break;
            const int m = std::min({difference / 2, a.water, b.space(), CELL * CELL / 2});
            if (m <= 0) continue;
            change(from.gx, from.gy, WATER, AIR, m, false);
            change(to.gx, to.gy, AIR, WATER, m, true);
            moved += m;
        }
        return moved;
    }

    // The cells of a fine region are counted once for the whole levelling.
    void countFine(Region& r) {
        if (r.kind != K_FINE || r.summaryTick == basinTick_) return;
        if (!r.summary) r.summary.reset(new Summary);
        summarize(r.pixels.get(), *r.summary);
        r.summaryTick = basinTick_;
    }

    // The regions examined at this update, then those still waiting from
    // the updates before (a large world starts with every region that holds
    // water), within a budget of cells per update.
    void levelBasins(const std::vector<int>& list) {
        const auto wait = [&](int i) {
            Region& region = regions_[i];
            if (region.inBasin || region.kind == K_UNIFORM) return; // a uniform region has no surface
            region.inBasin = true;
            basinPending_.push_back(i);
        };
        if (basinAll_) {
            basinAll_ = false;
            for (int i = 0; i < int(regions_.size()); ++i) wait(i);
        }
        for (int i : list) wait(i);
        const std::uint32_t tick = step_ / COARSE_PERIOD + 1;
        struct Counted { // info() reads the counts of fine regions only inside this function
            std::uint32_t& tick;
            ~Counted() { tick = 0; }
        } counted{basinTick_};
        basinTick_ = tick;
        int budget = BASIN_BUDGET;
        while (basinHead_ < basinPending_.size() && budget > 0) {
            const int i = basinPending_[basinHead_++];
            regions_[i].inBasin = false;
            if (regions_[i].kind == K_UNIFORM) continue;
            const int rx = i % nx_, ry = i / nx_;
            budget -= CELLS * CELLS;
            countFine(regions_[i]);
            for (int c = 0; c < CELLS * CELLS; ++c) {
                const int gx = rx * CELLS + c % CELLS, gy = ry * CELLS + c / CELLS;
                if (fullCell(info(gx, gy))) levelBasin(gx, gy, tick, budget);
            }
        }
        if (basinHead_ == basinPending_.size()) {
            basinPending_.clear();
            basinHead_ = 0;
        } else if (basinHead_ > 4096) {
            basinPending_.erase(basinPending_.begin(), basinPending_.begin() + std::ptrdiff_t(basinHead_));
            basinHead_ = 0;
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
    std::vector<int> awake_, run_, coarseList_, stray_, basinQueue_, basinPending_;
    std::vector<int> thermal_, heatRun_, heatWork_;
    std::vector<std::uint8_t> activeHeat_;
    int lastThermal_ = 0;
    std::size_t basinHead_ = 0;
    std::uint32_t basinTick_ = 0;
    bool basinAll_ = true;
    std::vector<Range> want_, keep_;
    std::vector<sbx_focus> hostFocus_;
    std::vector<std::int64_t> body_; // pixels held by the host's bodies, sorted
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
