#pragma once

#include "../cpp-sdl2/world.hpp"

#include <array>
#include <cstdint>
#include <vector>

namespace margolus {

class World {
public:
    World(int width, int height);
    int width() const { return width_; }
    int height() const { return height_; }
    sandboxer::Material at(int x, int y) const;
    sandboxer::State state(int x, int y) const;
    void set(int x, int y, sandboxer::Material material, sandboxer::State state = {});
    const std::vector<sandboxer::Material>& cells() const { return materials_; }
    void step();
    void setTiled(bool tiled);
    bool tiled() const { return tiled_; }

    // Fraction of tiles visited in the last step, including inactive blocks it examined.
    double activeTileFraction() const;

private:
    static constexpr int TileSize = 32;

    enum class BlockUpdate { Inert, MayMove, Moved };

    struct TileUpdate {
        bool mayMove = false;
        bool moved = false;
        bool movedAtVerticalEdge = false;
        bool movedAtHorizontalEdge = false;
        bool movedAtCorner = false;
    };

    int index(int x, int y) const;
    int paddedIndex(int x, int y) const;
    void wakeCell(int x, int y);
    void wakeOppositeTiles(int tileX, int tileY, int phase, const TileUpdate& change);

    BlockUpdate stepBlock(int x, int y, std::uint32_t salt);
    void placeLiftedWater(std::uint32_t tick);
    template <bool TrackTiles>
    TileUpdate stepTile(int tileX, int tileY, int phase, std::uint32_t salt);

    int width_;
    int height_;
    int stride_;
    int tileColumns_;
    int tileRows_;
    std::vector<sandboxer::Material> materials_;
    std::vector<sandboxer::State> states_;
    std::array<std::vector<std::uint8_t>, 2> activeTiles_;
    std::vector<int> lifted_;  // cells where water took a grain's place this step
    int visitedTiles_ = 0;
    std::uint32_t tick_ = 0;
    bool tiled_ = true;
};

} // namespace margolus
