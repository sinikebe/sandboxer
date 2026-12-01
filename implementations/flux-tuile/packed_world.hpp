#pragma once

#include "../cpp-sdl2/world.hpp"

#include <array>
#include <cstdint>
#include <vector>

namespace flux_tuile {

// The local solver stores material, temperature and humidity in one 32-bit
// word. Disjoint 2x2 blocks can be processed in parallel, while sleeping
// 32x32 tiles avoid visiting a settled world.
class PackedWorld {
public:
    PackedWorld(int width, int height);
    int width() const { return width_; }
    int height() const { return height_; }
    sandboxer::Material at(int x, int y) const;
    sandboxer::State state(int x, int y) const;
    sandboxer::Material materialAtIndex(int index) const;
    void set(int x, int y, sandboxer::Material material, sandboxer::State state = {});
    const std::vector<sandboxer::Material>& cells() const;
    void step();
    double activeTileFraction() const;

private:
    static constexpr int TileSize = 32;
    enum class BlockUpdate { Inert, MayMove, Moved };
    struct TileUpdate {
        bool mayMove = false;
        bool moved = false;
        bool verticalEdge = false;
        bool horizontalEdge = false;
        bool corner = false;
    };

    int index(int x, int y) const;
    int paddedIndex(int x, int y) const;
    void wakeCell(int x, int y);
    void wakeOpposite(int tileX, int tileY, int phase, const TileUpdate& change);
    BlockUpdate stepBlock(int x, int y, std::uint32_t salt, std::vector<int>& lifted);
    TileUpdate stepTile(int tileX, int tileY, int phase, std::uint32_t salt, std::vector<int>& lifted);
    int destinationLiftedWater(int x, int y, std::uint32_t salt, int& top, long& budget) const;
    void placeLiftedWater(std::uint32_t tick);

    int width_;
    int height_;
    int stride_;
    int tileColumns_;
    int tileRows_;
    int area_;
    std::vector<std::uint32_t> cells_;
    mutable std::vector<sandboxer::Material> materialView_;
    std::array<std::vector<std::uint8_t>, 2> activeTiles_;
    std::vector<TileUpdate> changes_;
    std::vector<std::vector<int>> liftedByTile_;
    std::vector<int> lifted_;
    int visitedTiles_ = 0;
    std::uint32_t tick_ = 0;
};

} // namespace flux_tuile
