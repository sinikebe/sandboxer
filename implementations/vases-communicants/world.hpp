#pragma once

#include "../cpp-sdl2/world.hpp"

namespace vases {

using sandboxer::Material;
using sandboxer::State;

// Gravity uses the baseline CPU solver. Pressure then redistributes water
// along connected paths in the liquid while carrying each particle's state.
class World {
public:
    World(int width, int height);
    int width() const { return gravity_.width(); }
    int height() const { return gravity_.height(); }
    Material at(int x, int y) const { return gravity_.at(x, y); }
    State state(int x, int y) const { return gravity_.state(x, y); }
    void set(int x, int y, Material material, State state = {}) { gravity_.set(x, y, material, state); }
    const std::vector<Material>& cells() const { return gravity_.cells(); }
    void step();

    void setPressureEnabled(bool enabled) { enabled_ = enabled; }
    bool pressureEnabled() const { return enabled_; }
    std::uint64_t transfers() const { return transfers_; }
    int lastPathLength() const { return lastPathLength_; }

private:
    bool findAndTransfer();
    void movePath(int end, int air);

    sandboxer::World gravity_;
    std::vector<int> parent_;
    std::vector<int> queue_;
    std::vector<std::uint8_t> used_;
    std::vector<Material> resting_;
    bool enabled_ = true;
    std::uint64_t transfers_ = 0;
    int lastPathLength_ = 0;
};

} // namespace vases
