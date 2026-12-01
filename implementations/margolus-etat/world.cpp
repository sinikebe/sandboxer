#include "world.hpp"

#include "../../prototypes/claude/c/surface.h"

#include <algorithm>
#include <limits>
#include <stdexcept>

namespace margolus {
namespace {

using sandboxer::Material;
using sandboxer::State;

static_assert(static_cast<int>(Material::Air) == AIR);
static_assert(static_cast<int>(Material::Water) == EAU);
static_assert(static_cast<int>(Material::Sand) == SABLE);
static_assert(static_cast<int>(Material::Rock) == ROCHE);

constexpr std::uint8_t Identity = 0xe4;

int checkedStride(int width, int height) {
    const auto stride = LARGEUR_LIGNE(static_cast<std::int64_t>(width));
    if (width <= 0 || height <= 0 ||
        stride * (static_cast<std::int64_t>(height) + 2) > std::numeric_limits<int>::max()) {
        throw std::invalid_argument("invalid world dimensions");
    }
    return static_cast<int>(stride);
}

// Keep track of which input pixel occupies each slot while applying the
// exchanges of regle_bloc. The material grid alone cannot recover that order.
std::uint8_t sourcePermutation(unsigned pattern, unsigned randomness) {
    std::array<std::uint8_t, 4> sources{0, 1, 2, 3};
    const auto material = [&](int slot) { return (pattern >> (2 * sources[slot])) & 3u; };
    const auto falls = [&](int from, int to) { return coule_dans(material(from), material(to)); };
    if (falls(0, 2)) std::swap(sources[0], sources[2]);
    if (falls(1, 3)) std::swap(sources[1], sources[3]);
    if (falls(0, 3) && falls(0, 1)) std::swap(sources[0], sources[3]);
    else if (falls(1, 2) && falls(1, 0)) std::swap(sources[1], sources[2]);
    if ((randomness & 3u) && eau_et_air(material(0), material(1))) std::swap(sources[0], sources[1]);
    if ((randomness & 12u) && eau_et_air(material(2), material(3))) std::swap(sources[2], sources[3]);
    return sources[0] | sources[1] << 2 | sources[2] << 4 | sources[3] << 6;
}

struct Transitions {
    std::array<std::array<std::uint8_t, 16>, 256> permutations{};
    std::array<bool, 256> mayMove{};

    Transitions() {
        for (unsigned pattern = 0; pattern < permutations.size(); ++pattern) {
            for (unsigned randomness = 0; randomness < permutations[pattern].size(); ++randomness) {
                const auto permutation = sourcePermutation(pattern, randomness);
                permutations[pattern][randomness] = permutation;
                mayMove[pattern] |= permutation != Identity;
            }
        }
    }
};

const Transitions transitions;

} // namespace

World::World(int width, int height)
    : width_(width), height_(height), stride_(checkedStride(width, height)),
      tileColumns_(1 + width / TileSize), tileRows_(1 + height / TileSize),
      materials_(width * height, Material::Air), states_(materials_.size() + 1) {
    // The last state slot represents the fixed rock padding. An air-only
    // world with rock borders starts inert in both phases.
    for (auto& phase : activeTiles_) phase.resize(tileRows_ * tileColumns_);
}

int World::index(int x, int y) const {
    if (x < 0 || x >= width_ || y < 0 || y >= height_) {
        throw std::out_of_range("cell outside world");
    }
    return y * width_ + x;
}

int World::paddedIndex(int x, int y) const {
    if (x == 0 || x > width_ || y == 0 || y > height_) {
        return static_cast<int>(materials_.size());
    }
    return (y - 1) * width_ + x - 1;
}

Material World::at(int x, int y) const {
    return materials_[index(x, y)];
}

State World::state(int x, int y) const {
    return states_[index(x, y)];
}

void World::set(int x, int y, Material material, State state) {
    const int cell = index(x, y);
    if (material > Material::Rock) throw std::invalid_argument("invalid material");
    if (tiled_ && materials_[cell] != material) wakeCell(x + 1, y + 1);
    materials_[cell] = material;
    states_[cell] = state;
}

void World::wakeCell(int x, int y) {
    for (int phase = 0; phase < 2; ++phase) {
        const int tileX = (x - ((x - phase) & 1)) / TileSize;
        const int tileY = (y - ((y - phase) & 1)) / TileSize;
        activeTiles_[phase][tileY * tileColumns_ + tileX] = true;
    }
}

void World::setTiled(bool tiled) {
    if (tiled && !tiled_) {
        for (auto& phase : activeTiles_) std::fill(phase.begin(), phase.end(), true);
    }
    tiled_ = tiled;
}

double World::activeTileFraction() const {
    return static_cast<double>(visitedTiles_) / (tileRows_ * tileColumns_);
}

World::BlockUpdate World::stepBlock(int x, int y, std::uint32_t salt) {
    std::array<int, 4> cells;
    unsigned pattern;
    if (x > 0 && x < width_ && y > 0 && y < height_) {
        const int top = (y - 1) * width_ + x - 1;
        const int bottom = top + width_;
        cells = {top, top + 1, bottom, bottom + 1};
        pattern = static_cast<unsigned>(materials_[top]) |
                  static_cast<unsigned>(materials_[top + 1]) << 2 |
                  static_cast<unsigned>(materials_[bottom]) << 4 |
                  static_cast<unsigned>(materials_[bottom + 1]) << 6;
    } else {
        cells = {paddedIndex(x, y), paddedIndex(x + 1, y),
                 paddedIndex(x, y + 1), paddedIndex(x + 1, y + 1)};
        const auto material = [&](int slot) {
            return cells[slot] == static_cast<int>(materials_.size())
                ? static_cast<unsigned>(Material::Rock) : static_cast<unsigned>(materials_[cells[slot]]);
        };
        pattern = material(0) | material(1) << 2 | material(2) << 4 | material(3) << 6;
    }
    if (!transitions.mayMove[pattern]) return BlockUpdate::Inert;

    const auto anchor = static_cast<std::uint32_t>(y * stride_ + x);
    const auto permutation = transitions.permutations[pattern][alea_bloc(salt, anchor)];
    if (permutation == Identity) return BlockUpdate::MayMove;

    const std::array<State, 4> before{
        states_[cells[0]], states_[cells[1]], states_[cells[2]], states_[cells[3]],
    };
    for (unsigned slot = 0; slot < cells.size(); ++slot) {
        const unsigned source = (permutation >> (2 * slot)) & 3u;
        if (source == slot) continue;
        const int target = cells[slot];
        materials_[target] = static_cast<Material>((pattern >> (2 * source)) & 3u);
        states_[target] = before[source];
        // Water lifted into a grain's place in the top row (issue #14).
        if (slot < 2 && ((pattern >> (2 * slot)) & 3u) == SABLE && ((pattern >> (2 * source)) & 3u) == EAU &&
            target < static_cast<int>(materials_.size()))
            lifted_.push_back(target);
    }
    return BlockUpdate::Moved;
}

template <bool TrackTiles>
World::TileUpdate World::stepTile(int tileX, int tileY, int phase, std::uint32_t salt) {
    const int left = tileX * TileSize;
    const int top = tileY * TileSize;
    // Anchors beyond width_ or height_ touch only fixed rock padding.
    const int right = std::min(left + TileSize, width_ + 1);
    const int bottom = std::min(top + TileSize, height_ + 1);
    const int edgeX = left + phase * (TileSize - 1);
    const int edgeY = top + phase * (TileSize - 1);
    TileUpdate change;
    for (int y = top + phase; y < bottom; y += 2) {
        for (int x = left + phase; x < right; x += 2) {
            const auto result = stepBlock(x, y, salt);
            if constexpr (TrackTiles) {
                change.mayMove |= result != BlockUpdate::Inert;
                if (result == BlockUpdate::Moved) {
                    change.moved = true;
                    change.movedAtVerticalEdge |= x == edgeX;
                    change.movedAtHorizontalEdge |= y == edgeY;
                    change.movedAtCorner |= x == edgeX && y == edgeY;
                }
            }
        }
    }
    return change;
}

void World::wakeOppositeTiles(int tileX, int tileY, int phase, const TileUpdate& change) {
    auto& opposite = activeTiles_[1 - phase];
    opposite[tileY * tileColumns_ + tileX] = true;
    // The opposite phase's anchors are one cell away. Only the tile with
    // an anchor on the crossed side, or both sides at a corner, needs waking.
    const int offset = 2 * phase - 1;
    const int adjacentX = tileX + offset;
    const int adjacentY = tileY + offset;
    const bool wakeX = change.movedAtVerticalEdge && adjacentX >= 0 && adjacentX < tileColumns_;
    const bool wakeY = change.movedAtHorizontalEdge && adjacentY >= 0 && adjacentY < tileRows_;
    if (wakeX) opposite[tileY * tileColumns_ + adjacentX] = true;
    if (wakeY) opposite[adjacentY * tileColumns_ + tileX] = true;
    if (wakeX && wakeY && change.movedAtCorner) opposite[adjacentY * tileColumns_ + adjacentX] = true;
}

// Sand entering water from a stream lifts the water into the air; send it to the
// lowest point of the surface nearby instead (surface.h, same order and result
// as the C engine).
void World::placeLiftedWater(std::uint32_t tick) {
    // Too many cases for a stream (a falling cloud): skip, as surface.h does.
    if (lifted_.empty() || static_cast<long>(lifted_.size()) * CAS_PAR_COLONNE > width_) {
        lifted_.clear();
        return;
    }
    std::sort(lifted_.begin(), lifted_.end());
    const std::uint32_t salt = sel_surface(1, tick);
    const auto* cells = reinterpret_cast<const std::uint8_t*>(materials_.data());
    long budget = static_cast<long>(BUDGET_SURFACE) * width_;
    for (int cell : lifted_) {
        const int x = cell % width_, y = cell / width_;
        int top;
        const int to = destination_eau_soulevee(cells, width_, width_, height_, x, y, salt, &top, &budget);
        if (to < 0) continue;
        // The water goes to the surface, the stream above it drops one cell and
        // the air from the surface takes the top of the stream.
        const State water = states_[cell], air = states_[to];
        materials_[to] = Material::Water;
        states_[to] = water;
        for (int r = y; r > top; --r) {
            materials_[r * width_ + x] = materials_[(r - 1) * width_ + x];
            states_[r * width_ + x] = states_[(r - 1) * width_ + x];
        }
        materials_[top * width_ + x] = Material::Air;
        states_[top * width_ + x] = air;
        if (tiled_) {
            for (int r = top; r <= y; ++r) wakeCell(x + 1, r + 1);
            wakeCell(to % width_ + 1, to / width_ + 1);
        }
    }
    lifted_.clear();
}

void World::step() {
    const int phase = tick_ & 1u;
    const std::uint32_t tick = tick_;
    const std::uint32_t salt = sel_du_pas(1, tick_++);
    auto& current = activeTiles_[phase];
    visitedTiles_ = 0;
    for (int tileY = 0; tileY < tileRows_; ++tileY) {
        for (int tileX = 0; tileX < tileColumns_; ++tileX) {
            const int tile = tileY * tileColumns_ + tileX;
            if (tiled_) {
                if (!current[tile]) continue;
                const auto change = stepTile<true>(tileX, tileY, phase, salt);
                // A move that happened, or could have happened with a different
                // draw, keeps this phase awake until all its blocks are inert.
                current[tile] = change.mayMove;
                if (change.moved) wakeOppositeTiles(tileX, tileY, phase, change);
            } else {
                stepTile<false>(tileX, tileY, phase, salt);
            }
            ++visitedTiles_;
        }
    }
    placeLiftedWater(tick);
}

} // namespace margolus
