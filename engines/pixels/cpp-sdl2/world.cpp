#include "world.hpp"
#include "../../common/transport_pore.h"
#include "../../common/appui_grains.h"

#include <algorithm>
#include <limits>
#include <stdexcept>

namespace sandboxer {
namespace {

int checkedArea(int width, int height) {
    if (width <= 0 || height <= 0 ||
        width > (std::numeric_limits<int>::max() - 2) / height) {
        throw std::invalid_argument("invalid world dimensions");
    }
    return width * height;
}

// Repeatable left/right tie-breaker, independent of traversal direction.
int preferredSide(int index, std::uint32_t tick) {
    std::uint32_t bits = static_cast<std::uint32_t>(index) + tick * 0x9e3779b9u;
    bits ^= bits >> 16;
    bits *= 0x85ebca6bu;
    return (bits >> 31) ? 1 : -1;
}

} // namespace

World::World(int width, int height, bool absorption, bool footprints)
    : width_(width), height_(height),
      materials_(checkedArea(width, height), Material::Air),
      temperatures_(materials_.size()), humidity_(materials_.size()), water_(absorption || footprints ? materials_.size() : 0),
      absorption_(absorption), footprints_(footprints),
      moved_(materials_.size()), active_(height, Span{width, -1}),
      pending_(active_), surfaceActivity_(height, SurfaceActivity::Resting) {}

int World::index(int x, int y) const {
    if (x < 0 || x >= width_ || y < 0 || y >= height_) {
        throw std::out_of_range("cell outside world");
    }
    return y * width_ + x;
}

Material World::at(int x, int y) const {
    return materials_[index(x, y)];
}

State World::state(int x, int y) const {
    const auto cell = index(x, y);
    return {temperatures_[cell], humidity_[cell], water_.empty() ? WaterContent{} : water_[cell]};
}

void World::set(int x, int y, Material material, State state) {
    const auto cell = index(x, y);
    materials_[cell] = material;
    temperatures_[cell] = state.temperature;
    humidity_[cell] = state.humidity;
    if (!water_.empty()) {
        water_[cell] = state.water;
        if (material == Material::Water && !state.water.amount)
            water_[cell] = {waterUnit, state.temperature * waterUnit};
        if (material == Material::Air || material == Material::Rock) water_[cell] = {};
    }
    wake(x, y, x, y);
}

std::int16_t World::localTemperature(int x, int y) const {
    const int cell = index(x, y);
    if (water_.empty()) return temperatures_[cell];
    const auto& water = water_[cell];
    if (materials_[cell] == Material::Water) return std::int16_t(water.heat / water.amount);
    if (materials_[cell] != Material::Sand) return temperatures_[cell];
    // Two units of dry sand mass per unit of water at equal volume. The dry
    // grain and its pore water each keep their own sensible-heat inventory.
    constexpr int dryMass = 2 * waterUnit;
    const double temperature = (dryMass * temperatures_[cell] + water.heat + water.grainHeat) / (dryMass + water.amount);
    return std::int16_t(std::clamp(temperature, -32768., 32767.));
}

std::uint8_t World::saturation(int cell) const {
    if (water_.empty() || materials_[cell] != Material::Sand) return 0;
    return std::uint8_t(water_[cell].amount * 255 / poreCapacity);
}

void World::saturations(std::uint8_t* result) const {
    if (water_.empty()) { std::fill_n(result, materials_.size(), 0); return; }
    for (std::size_t i = 0; i < materials_.size(); ++i) result[i] = saturation(int(i));
}

void World::waterStorage(std::int64_t& free, std::int64_t& retained) const {
    retained = 0;
    if (water_.empty()) {
        free = std::int64_t(std::count(materials_.begin(), materials_.end(), Material::Water)) * waterUnit;
        return;
    }
    free = 0;
    for (std::size_t i = 0; i < materials_.size(); ++i) {
        if (materials_[i] == Material::Sand) retained += water_[i].amount;
        else if (materials_[i] == Material::Water) free += water_[i].amount;
    }
}

void World::wake(int minX, int minY, int maxX, int maxY, bool freeSurface) {
    // A change can enable a move at either endpoint or any immediate neighbour.
    const int left = std::max(0, minX - 1);
    const int right = std::min(width_ - 1, maxX + 1);
    const int top = std::max(0, minY - 1);
    const int bottom = std::min(height_ - 1, maxY + 1);
    for (int row = top; row <= bottom; ++row) {
        if (freeSurface) surfaceActivity_[row] = std::max(surfaceActivity_[row], SurfaceActivity::Changed);
        auto& span = pending_[row];
        span.first = std::min(span.first, left);
        span.last = std::max(span.last, right);
    }
}

// The automaton advances sand at most one row per step. A wet grain carries
// an impact velocity between those positions. For dry grains and free water
// the existing contact model reads the direction of the last local hop.
void World::arrival(int from, int to, bool imposed) {
    if (water_.empty()) return;
    const int dx = to % width_ - from % width_, dy = to / width_ - from / width_;
    auto& w = water_[to];
    if (materials_[to] == Material::Sand && w.amount) {
        sbx_deplacer_eau_portee(w.amount,dx,dy,1.,tick_,imposed,&w.velocity,&w.inFlight,&w.grainHeat,&transport_);
        return;
    }
    w.inFlight = 0;
    w.velocity = {double((dx > 0) - (dx < 0)), double((dy > 0) - (dy < 0)), tick_};
}

bool World::bondedLedge(int cell, int dx, int y) const {
    const int below=cell+width_;
    return absorption_ && materials_[below]==Material::Sand &&
           water_[cell].amount>=poreCapacity/4 && water_[below].amount>=poreCapacity/4 &&
           (y+2==height_ || materials_[below+dx+width_]>=Material::Sand);
}

// A support must reach bedrock or the floor. A grain beneath a falling one
// can have been delayed by a movement stamp or can still slide off a ledge.
// This automaton has no subcell grain/grain catch-up collision.
bool World::hasFixedSupport(int cell) const {
    const int x=cell%width_;
    for (int y=cell/width_; y+1<height_; ++y,cell+=width_) {
        const int below=cell+width_;
        if (materials_[below]<Material::Sand) return false;
        for (int dx : {-1,1}) {
            if (x+dx<0 || x+dx>=width_ || materials_[below+dx]>=Material::Sand) continue;
            if (materials_[below]==Material::Rock && materials_[cell+dx]==Material::Rock) continue;
            if (!bondedLedge(cell,dx,y)) return false;
        }
        if (materials_[below]==Material::Rock) return true;
    }
    return true;
}

int World::applySandLoads(const SbxAppuiSable* loads, int count, const SbxVolumesCellules* bodies, SbxCaseDeCorps occupied) {
    if (!footprints_ || !loads || count <= 0) return 0;
    const SbxLitGrains bed{this, width_, height_, 1., 2. * waterUnit,
        [](void* p, int i) { return int(static_cast<World*>(p)->materials_[i]); },
        [](void* p, int i) {
            auto& w = *static_cast<World*>(p);
            return double(w.water_[i].amount + (w.materials_[i] == Material::Sand ? 2 * waterUnit : 0));
        },
        [](void* p, int i) { return double(static_cast<World*>(p)->water_[i].amount) / poreCapacity; },
        [](void* p, int i) { return unsigned(static_cast<World*>(p)->water_[i].packing); },
        [](void* p, const int* path, int n) {
            auto& w = *static_cast<World*>(p);
            for (int k=n-1; k>0; --k) {
                int a = path[k-1], b = path[k];
                std::swap(w.materials_[a], w.materials_[b]);
                std::swap(w.water_[a], w.water_[b]);
                std::swap(w.humidity_[a], w.humidity_[b]);
                std::swap(w.temperatures_[a], w.temperatures_[b]);
            }
            const int a = path[0], b = path[n-1];
            w.wake(std::min(a%w.width_,b%w.width_), b/w.width_, std::max(a%w.width_,b%w.width_), a/w.width_);
        },
        [](void* p, int i, unsigned layer, double heat) {
            auto& state = static_cast<World*>(p)->water_[i];
            state.packing = std::max(state.packing,std::uint8_t(layer));
            state.grainHeat += heat;
        }, bodies, occupied};
    int accepted = 0;
    for (int i=0; i<count; ++i) accepted += sbx_appui_grains(&bed, loads[i], &loadEnergy_);
    return accepted;
}

void World::exchange(int x, int y, int source, int dx, int dy) {
    const int target = source + dy * width_ + dx;
    std::swap(materials_[source], materials_[target]);
    std::swap(temperatures_[source], temperatures_[target]);
    std::swap(humidity_[source], humidity_[target]);
    if (!water_.empty()) {
        std::swap(water_[source], water_[target]);
        arrival(source, target);
        if (materials_[source] != Material::Air) arrival(target, source);
    }
    // The particle that moved is done for this step. The cell it left stays
    // free when it now holds air: the particle above may fall into it in the
    // same step, so a body of water or sand falls as one piece instead of
    // leaving one row of air out of two (issue #44).
    moved_[target] = stamp_;
    if (materials_[source] != Material::Air) moved_[source] = stamp_;
    changed_ = true;
    wake(std::min(x, x + dx), y, std::max(x, x + dx), y + dy);
}

// Water with no air on one side of its row within a few cells, skipping sand
// and water: a sealed column or a hole in a pile, not a stream in the air.
bool World::confined(int cell) const {
    const int x = cell % width_;
    for (int s : {-1, 1}) {
        bool air = false;
        for (int d = 1; d <= 8; ++d) {
            const int nx = x + s * d;
            if (nx < 0 || nx >= width_) break;
            const auto m = materials_[cell + s * d];
            if (m == Material::Air) { air = true; break; }
            if (m == Material::Rock) break;
        }
        if (!air) return true;
    }
    return false;
}

// Lowest free cell on the surface of the water body around column tx, where
// the water a grain displaces at (tx, ty) goes (issue #14). Real water spreads
// the displaced volume over its whole surface at once; here it lands on the
// lowest point of the surface within kSurfaceReach columns, the nearest one on
// a tie, so a steady stream raises the pool layer by layer instead of piling
// a cone around the stream. The walk follows the top water row column by
// column and crosses at most three columns of sand (the stream itself).
// Returns -1 when the water has no surface nearby (enclosed water).
int World::surfaceSpot(int tx, int ty, int first) const {
    constexpr int kSurfaceReach = 512, kStreamSand = 16;
    if (surfaceBudget_ <= 0) return -1;
    const auto at = [&](int c, int r) { return materials_[r * width_ + c]; };
    int top = ty;
    while (top > 0 && at(tx, top - 1) == Material::Water) --top;
    int best = -1, bestRow = -1;
    int row[2] = {top, top}, sand[2] = {0, 0};
    bool open[2] = {true, true};
    for (int d = 1; d <= kSurfaceReach && (open[0] || open[1]); ++d) {
        for (int k = 0; k < 2; ++k) {
            if (!open[k]) continue;
            if (--surfaceBudget_ < 0) return -1;
            const int s = k == 0 ? first : -first;
            const int c = tx + s * d;
            if (c < 0 || c >= width_) { open[k] = false; continue; }
            int r = row[k];
            const auto m = at(c, r);
            if (m == Material::Sand) {
                // Stream or grain inside the water: cross it, keep the row.
                if (++sand[k] > kStreamSand) open[k] = false;
                continue;
            }
            sand[k] = 0;
            if (m == Material::Water) {
                while (r > 0 && at(c, r - 1) == Material::Water) --r;
            } else if (m == Material::Air) {
                // Down to the water, through the rows of a stream that falls
                // in bands (at most kStreamSand cells of sand); else the shore.
                int crossed = 0;
                while (r + 1 < height_ && (at(c, r + 1) == Material::Air ||
                                           (at(c, r + 1) == Material::Sand && ++crossed <= kStreamSand))) ++r;
                if (r + 1 >= height_ || at(c, r + 1) != Material::Water) { open[k] = false; continue; }  // shore
                ++r;
            } else {
                open[k] = false;  // rock
                continue;
            }
            row[k] = r;
            if (r > 0 && at(c, r - 1) == Material::Air && moved_[(r - 1) * width_ + c] != stamp_ && r > bestRow) {
                bestRow = r;
                best = (r - 1) * width_ + c;
            }
        }
    }
    return best;
}

// Sand entering water (issue #14). When the cell the grain leaves still touches
// the water body, the water rises into it. Otherwise that cell is in the air,
// for instance inside a falling stream: lifting the water there would let the
// next grain lift it again, step after step, up the whole stream. The water
// goes instead to the lowest point of its surface nearby (surfaceSpot), or else
// to a free cell beside the one it leaves or beside the grain. With no free cell, confined water rises as before; water caught in a
// stream waits for this step.
void World::sink(int x, int y, int source, int dx) {
    const int target = source + width_ + dx;
    const auto water = [&](int cell) { return materials_[cell] == Material::Water; };
    // Under water the grain's column above it reaches water before air (sand
    // pile, stream inside the pool): there the freed cell must refill with
    // water, not leave an air bubble. A wide brush pours a dense stream, many
    // cells of sand above the surface: 64 cells of sand count as a stream
    // (the scan stops there, each cell being on another row of memory).
    bool underWater = false;
    for (int r = y - 1; r >= 0 && r >= y - 64; --r) {
        const auto m = materials_[r * width_ + x];
        if (m == Material::Air) break;
        if (m != Material::Sand) { underWater = true; break; }
    }
    if (underWater) {
        exchange(x, y, source, dx, 1);
        return;
    }
    // The lowest point of the surface first, if it is not above the grain:
    // even with water beside the grain (a wide stream lets water into its
    // gaps), raising that water would let the next grains carry it up.
    const int tx = x + dx;
    const int side = preferredSide(target, tick_);
    int aside = surfaceSpot(tx, y + 1, side);
    if (aside >= 0 && aside / width_ < y) aside = -1;
    if (aside < 0 && ((x > 0 && water(source - 1)) || (x + 1 < width_ && water(source + 1)))) {
        exchange(x, y, source, dx, 1);
        return;
    }
    if (aside < 0) for (int cell : {target, source}) {
        const int cx = cell == target ? tx : x;
        for (int s : {side, -side}) {
            if (cx + s < 0 || cx + s >= width_ || cell + s == source || cell + s == target) continue;
            if (materials_[cell + s] == Material::Air && moved_[cell + s] != stamp_) {
                aside = cell + s;
                break;
            }
        }
        if (aside >= 0) break;
    }
    if (aside < 0) {
        if (confined(target)) {
            // A sealed column or a hole in a sand pile: the water can only
            // rise into the freed cell.
            exchange(x, y, source, dx, 1);
        } else {
            wake(x, y, x, y);  // inside a stream: try again next step
        }
        return;
    }
    // Rotate the three cells; each keeps its temperature and humidity.
    const int ax = aside % width_, ay = aside / width_;
    materials_[aside] = Material::Water;
    std::swap(temperatures_[aside], temperatures_[target]);
    std::swap(humidity_[aside], humidity_[target]);
    materials_[target] = Material::Sand;
    std::swap(temperatures_[target], temperatures_[source]);
    std::swap(humidity_[target], humidity_[source]);
    if (!water_.empty()) {
        std::swap(water_[aside], water_[target]);
        std::swap(water_[target], water_[source]);
        arrival(target, aside);
        arrival(source, target);
    }
    materials_[source] = Material::Air;
    moved_[aside] = moved_[target] = moved_[source] = stamp_;
    changed_ = true;
    wake(std::min(x, tx) - 1, y, std::max(x, tx) + 1, y + 1);
    wake(ax, ay, ax, ay);
    surfaceActivity_[ay] = SurfaceActivity::Flowing;
}

// Transfer a known positive amount between two contacting cells. A water
// parcel becomes air only after its last quantum has actually been removed.
void World::takeWater(int x, int y, int source, int nx, int ny, int target, int amount) {
    auto& from = water_[source];
    auto& to = water_[target];
    const bool freeSurface = materials_[source] == Material::Water || materials_[target] == Material::Water;
    if (materials_[target] == Material::Sand) {
        constexpr double gravity = 1.;  // lattice cell / gravity step squared
        to.velocity = sbx_vitesse_pore(to.velocity, tick_);
        const auto e = sbx_mouillage_contact(materials_[source] == Material::Water, from.amount, to.amount,
                poreCapacity, amount, ny - y, gravity, sbx_vitesse_pore(from.velocity, tick_), &to.velocity);
        to.grainHeat += e.thermal;
        sbx_ajouter_mouillage(&wetting_, e);
    }
    const auto heat = std::int32_t(std::int64_t(from.heat) * amount / from.amount);
    from.amount -= amount;
    from.heat -= heat;
    to.amount += amount;
    to.heat += heat;
    if (materials_[source] == Material::Water && !from.amount) {
        materials_[source] = Material::Air;
        temperatures_[source] = 0;
        humidity_[source] = 0;
    }
    // Redistribution inside a bed can change a grain's cohesion; it need
    // not restart the free-water surface or the communicating-vessels scan.
    changed_ |= freeSurface;
    wake(std::min(x, nx), std::min(y, ny), std::max(x, nx), std::max(y, ny), freeSurface);
}

void World::wetGrain(int x, int y, int grain) {
    constexpr int rate = waterUnit / 32;
    int budget = rate;
    const int first = preferredSide(grain, tick_);
    const int dx[] = {0, first, -first, 0}, dy[] = {-1, 0, 0, 1};
    for (int face = 0; face < 4 && budget > 0; ++face) {
        const int nx = x + dx[face], ny = y + dy[face];
        if (nx < 0 || nx >= width_ || ny < 0 || ny >= height_) continue;
        const int other = grain + dx[face] + dy[face] * width_;
        const bool free = materials_[other] == Material::Water;
        if (!free && materials_[other] != Material::Sand) continue;
        const int amount = sbx_debit_pore(free, water_[other].amount, water_[grain].amount,
                                          poreCapacity, y - ny, budget);
        if (amount > 0) {
            takeWater(nx, ny, other, x, y, grain, amount);
            budget -= amount;
        }
    }
}

void World::update(int x, int y, int source) {
    const auto material = materials_[source];
    if (material == Material::Air || material == Material::Rock || moved_[source] == stamp_) {
        return;
    }
    if (absorption_ && material == Material::Sand) wetGrain(x, y, source);
    if (y + 1 < height_) {
        const int below = source + width_;
        if (absorption_ && material == Material::Water && materials_[below] == Material::Water) {
            const int amount = std::min(int(water_[source].amount), waterUnit - water_[below].amount);
            if (amount > 0) {
                takeWater(x, y, source, x, y + 1, below, amount);
                if (!water_[source].amount) return;
            }
        }
        if (materials_[below] < material && moved_[below] != stamp_) {
            if (material == Material::Sand && materials_[below] == Material::Water) sink(x, y, source, 0);
            else exchange(x, y, source, 0, 1);
            return;
        }
        const int side = preferredSide(source, tick_);
        for (int dx : {side, -side}) {
            if (x + dx < 0 || x + dx >= width_) {
                continue;
            }
            // Two touching wall corners seal a diagonal gap.
            if (materials_[below] == Material::Rock && materials_[source + dx] == Material::Rock) continue;
            if (materials_[below + dx] < material && moved_[below + dx] != stamp_) {
                // A wet grain bonded to the wet grain directly under it can
                // hold a one-cell ledge. A steeper face still avalanches.
                if (material == Material::Sand && bondedLedge(source,dx,y)) continue;
                if (material == Material::Sand && materials_[below + dx] == Material::Water) sink(x, y, source, dx);
                else exchange(x, y, source, dx, 1);
                return;
            }
        }
    }
    if (material == Material::Sand && !water_.empty() && water_[source].inFlight && hasFixedSupport(source)) {
        auto& grain=water_[source];
        sbx_arreter_eau_portee(grain.amount,&grain.velocity,&grain.inFlight,&grain.grainHeat,&transport_);
    }
}

// Follow a free surface horizontally only when it leads to a lower cell.
// Walk one pixel toward the nearest drop. Flat water remains at rest.
void World::levelRow(int y) {
    const int row = y * width_;
    for (int x = 0; x < width_; ++x) {
        const int source = row + x;
        if (materials_[source] != Material::Water || moved_[source] == stamp_) continue;
        if (materials_[source + width_] == Material::Air) continue;
        if (y > 0 && materials_[source - width_] != Material::Air) continue;

        const int first = preferredSide(source, tick_);
        int bestDirection = 0;
        int bestDistance = width_;
        for (int direction : {first, -first}) {
            for (int distance = 1; distance < bestDistance; ++distance) {
                const int next = x + distance * direction;
                if (next < 0 || next >= width_) break;
                const int terrace = row + next;
                if (materials_[terrace] != Material::Air || moved_[terrace] == stamp_) break;
                const int drop = terrace + width_;
                if (materials_[drop] == Material::Air && moved_[drop] != stamp_) {
                    bestDirection = direction;
                    bestDistance = distance;
                    break;
                }
            }
        }
        if (bestDirection != 0) {
            exchange(x, y, source, bestDirection, bestDistance == 1 ? 1 : 0);
            surfaceActivity_[y] = SurfaceActivity::Flowing;
        }
    }
}

bool World::copyLastMoveMask(std::vector<std::uint8_t>& mask) const {
    mask.resize(moved_.size());
    bool any = false;
    for (std::size_t i = 0; i < mask.size(); ++i) {
        mask[i] = stamp_ != 0 && moved_[i] == stamp_;
        any |= mask[i] != 0;
    }
    return any;
}

void World::step() {
    ++tick_;
    changed_ = false;
    surfaceBudget_ = 16L * width_;
    if (++stamp_ == 0) {
        std::fill(moved_.begin(), moved_.end(), 0);
        ++stamp_;
    }
    active_.swap(pending_);
    std::fill(pending_.begin(), pending_.end(), Span{width_, -1});
    // Recheck flowing terraces each tick. Stagger newly disturbed rows across
    // four ticks to amortise scans, and leave stable rows asleep.
    for (int y = 0; y < height_ - 1; ++y) {
        const auto activity = surfaceActivity_[y];
        if (activity == SurfaceActivity::Flowing ||
            (activity == SurfaceActivity::Changed && y % 4 == static_cast<int>(tick_ % 4))) {
            surfaceActivity_[y] = SurfaceActivity::Resting;
            levelRow(y);
        }
    }
    for (int y = height_ - 1; y >= 0; --y) {
        const auto span = active_[y];
        if (span.first > span.last) {
            continue;
        }
        const int row = y * width_;
        if ((tick_ + y) % 2 == 0) {
            for (int x = span.first; x <= span.last; ++x) {
                update(x, y, row + x);
            }
        } else {
            for (int x = span.last; x >= span.first; --x) {
                update(x, y, row + x);
            }
        }
    }
}

} // namespace sandboxer
