#include "packed_world.hpp"

#include "../../prototypes/claude/c/sim.h"

#include <algorithm>
#include <array>
#include <limits>
#include <stdexcept>

namespace flux_tuile {
namespace {

using sandboxer::Material;
using sandboxer::State;

static_assert(sizeof(State) == 4, "State must contain temperature and humidity");
static_assert(static_cast<int>(Material::Air) == AIR && static_cast<int>(Material::Water) == EAU &&
              static_cast<int>(Material::Sand) == SABLE && static_cast<int>(Material::Rock) == ROCHE);

constexpr std::uint8_t Identity = 0xe4;

std::uint32_t pack(Material material, State state) {
    return static_cast<std::uint32_t>(material) |
           (static_cast<std::uint32_t>(static_cast<std::uint16_t>(state.temperature)) << 2) |
           (static_cast<std::uint32_t>(state.humidity) << 18);
}

State unpackState(std::uint32_t cell) {
    return {static_cast<std::int16_t>((cell >> 2) & 0xffffu),
            static_cast<std::uint8_t>((cell >> 18) & 0xffu)};
}

std::uint8_t permutation(unsigned pattern, unsigned randomness) {
    std::array<std::uint8_t, 4> source{0, 1, 2, 3};
    const auto material = [&](int slot) { return (pattern >> (2 * source[slot])) & 3u; };
    const auto falls = [&](int from, int to) { return coule_dans(material(from), material(to)); };
    if (falls(0, 2)) std::swap(source[0], source[2]);
    if (falls(1, 3)) std::swap(source[1], source[3]);
    if (falls(0, 3) && falls(0, 1)) std::swap(source[0], source[3]);
    else if (falls(1, 2) && falls(1, 0)) std::swap(source[1], source[2]);
    if ((randomness & 3u) && eau_et_air(material(0), material(1))) std::swap(source[0], source[1]);
    if ((randomness & 12u) && eau_et_air(material(2), material(3))) std::swap(source[2], source[3]);
    return source[0] | source[1] << 2 | source[2] << 4 | source[3] << 6;
}

struct Transitions {
    std::array<std::array<std::uint8_t, 16>, 256> permutations{};
    std::array<bool, 256> mayMove{};
    Transitions() {
        for (unsigned pattern = 0; pattern < 256; ++pattern)
            for (unsigned randomness = 0; randomness < 16; ++randomness) {
                const auto p = permutation(pattern, randomness);
                permutations[pattern][randomness] = p;
                mayMove[pattern] |= p != Identity;
            }
    }
};

const Transitions transitions;

int checkedStride(int width, int height) {
    const auto stride = LARGEUR_LIGNE(static_cast<std::int64_t>(width));
    if (width <= 0 || height <= 0 ||
        stride * (static_cast<std::int64_t>(height) + 2) > std::numeric_limits<int>::max())
        throw std::invalid_argument("invalid world dimensions");
    return static_cast<int>(stride);
}

} // namespace

PackedWorld::PackedWorld(int width, int height)
    : width_(width), height_(height), stride_(checkedStride(width, height)),
      tileColumns_(1 + width / TileSize), tileRows_(1 + height / TileSize),
      area_(width * height), cells_(static_cast<std::size_t>(area_) + 1, pack(Material::Air, {})),
      materialView_(area_), changes_(tileColumns_ * tileRows_) {
    cells_.back() = pack(Material::Rock, {});
    for (auto& mask : activeTiles_) mask.resize(changes_.size());
}

int PackedWorld::index(int x, int y) const {
    if (x < 0 || x >= width_ || y < 0 || y >= height_) throw std::out_of_range("cell outside world");
    return y * width_ + x;
}

int PackedWorld::paddedIndex(int x, int y) const {
    if (x == 0 || x > width_ || y == 0 || y > height_) return area_;
    return (y - 1) * width_ + x - 1;
}

Material PackedWorld::materialAtIndex(int index) const {
    return static_cast<Material>(cells_[index] & 3u);
}

Material PackedWorld::at(int x, int y) const { return materialAtIndex(index(x, y)); }
State PackedWorld::state(int x, int y) const { return unpackState(cells_[index(x, y)]); }

const std::vector<Material>& PackedWorld::cells() const {
    for (int i = 0; i < area_; ++i) materialView_[i] = materialAtIndex(i);
    return materialView_;
}

void PackedWorld::wakeCell(int x, int y) {
    for (int phase = 0; phase < 2; ++phase) {
        const int tileX = (x - ((x - phase) & 1)) / TileSize;
        const int tileY = (y - ((y - phase) & 1)) / TileSize;
        activeTiles_[phase][tileY * tileColumns_ + tileX] = 1;
    }
}

void PackedWorld::set(int x, int y, Material material, State state) {
    const int cell = index(x, y);
    if (materialAtIndex(cell) != material) wakeCell(x + 1, y + 1);
    cells_[cell] = pack(material, state);
}

PackedWorld::BlockUpdate PackedWorld::stepBlock(int x, int y, std::uint32_t salt) {
    std::array<int, 4> indices;
    if (x > 0 && x < width_ && y > 0 && y < height_) {
        const int top = (y - 1) * width_ + x - 1;
        indices = {top, top + 1, top + width_, top + width_ + 1};
    } else {
        indices = {paddedIndex(x, y), paddedIndex(x + 1, y),
                   paddedIndex(x, y + 1), paddedIndex(x + 1, y + 1)};
    }
    const std::array<std::uint32_t, 4> before{cells_[indices[0]], cells_[indices[1]],
                                               cells_[indices[2]], cells_[indices[3]]};
    const unsigned pattern = (before[0] & 3u) | ((before[1] & 3u) << 2) |
                             ((before[2] & 3u) << 4) | ((before[3] & 3u) << 6);
    if (!transitions.mayMove[pattern]) return BlockUpdate::Inert;
    const auto anchor = static_cast<std::uint32_t>(y * stride_ + x);
    const std::uint8_t sources = transitions.permutations[pattern][alea_bloc(salt, anchor)];
    if (sources == Identity) return BlockUpdate::MayMove;
    for (unsigned slot = 0; slot < 4; ++slot) {
        const unsigned source = (sources >> (slot * 2)) & 3u;
        if (source != slot) cells_[indices[slot]] = before[source];
    }
    return BlockUpdate::Moved;
}

PackedWorld::TileUpdate PackedWorld::stepTile(int tileX, int tileY, int phase, std::uint32_t salt) {
    const int left = tileX * TileSize, top = tileY * TileSize;
    const int right = std::min(left + TileSize, width_ + 1);
    const int bottom = std::min(top + TileSize, height_ + 1);
    const int edgeX = left + phase * (TileSize - 1);
    const int edgeY = top + phase * (TileSize - 1);
    TileUpdate change;
    for (int y = top + phase; y < bottom; y += 2)
        for (int x = left + phase; x < right; x += 2) {
            const auto update = stepBlock(x, y, salt);
            change.mayMove |= update != BlockUpdate::Inert;
            if (update == BlockUpdate::Moved) {
                change.moved = true;
                change.verticalEdge |= x == edgeX;
                change.horizontalEdge |= y == edgeY;
                change.corner |= x == edgeX && y == edgeY;
            }
        }
    return change;
}

void PackedWorld::wakeOpposite(int tileX, int tileY, int phase, const TileUpdate& change) {
    auto& other = activeTiles_[1 - phase];
    other[tileY * tileColumns_ + tileX] = 1;
    const int offset = 2 * phase - 1;
    const int x = tileX + offset, y = tileY + offset;
    const bool validX = change.verticalEdge && x >= 0 && x < tileColumns_;
    const bool validY = change.horizontalEdge && y >= 0 && y < tileRows_;
    if (validX) other[tileY * tileColumns_ + x] = 1;
    if (validY) other[y * tileColumns_ + tileX] = 1;
    if (validX && validY && change.corner) other[y * tileColumns_ + x] = 1;
}

void PackedWorld::step() {
    const int phase = tick_ & 1u;
    const std::uint32_t salt = sel_du_pas(1, tick_++);
    auto& active = activeTiles_[phase];
    const int tileCount = static_cast<int>(active.size());
#ifdef _OPENMP
    const int activeCount = static_cast<int>(std::count(active.begin(), active.end(), std::uint8_t{1}));
#endif
    int visited = 0;
#ifdef _OPENMP
    #pragma omp parallel for schedule(static) if(activeCount >= 64) reduction(+:visited)
#endif
    for (int tile = 0; tile < tileCount; ++tile) {
        if (!active[tile]) { changes_[tile] = {}; continue; }
        const int tileX = tile % tileColumns_, tileY = tile / tileColumns_;
        const auto change = stepTile(tileX, tileY, phase, salt);
        changes_[tile] = change;
        active[tile] = change.mayMove;
        ++visited;
    }
    for (int tile = 0; tile < tileCount; ++tile)
        if (changes_[tile].moved)
            wakeOpposite(tile % tileColumns_, tile / tileColumns_, phase, changes_[tile]);
    visitedTiles_ = visited;
}

double PackedWorld::activeTileFraction() const {
    return static_cast<double>(visitedTiles_) / (tileColumns_ * tileRows_);
}

} // namespace flux_tuile
