#pragma once

#include "packed_world.hpp"

#include <cstdint>
#include <vector>

namespace flux_tuile {

// Margolus handles local grain exchanges on active tiles. A periodic pressure
// pass moves one unit of water from a high free surface to a lower free surface
// of the same four-connected water body. Every transfer is an exact exchange
// with air, including the two cells' local state.
class World {
public:
    World(int width, int height);

    int width() const { return gravity_.width(); }
    int height() const { return gravity_.height(); }
    sandboxer::Material at(int x, int y) const { return gravity_.at(x, y); }
    sandboxer::State state(int x, int y) const { return gravity_.state(x, y); }
    void set(int x, int y, sandboxer::Material material, sandboxer::State state = {});
    const std::vector<sandboxer::Material>& cells() const { return gravity_.cells(); }
    void step();

    bool pressureEnabled() const { return pressureEnabled_; }
    void setPressureEnabled(bool enabled);
    std::uint64_t transfers() const { return transfers_; }
    int lastTransfers() const { return lastTransfers_; }
    double activeTileFraction() const { return gravity_.activeTileFraction(); }

private:
    struct Run {
        int x0;
        int x1;
        int y;
    };

    void pressurePass();
    void localFlux();

    PackedWorld gravity_;
    std::vector<Run> queue_;
    std::vector<int> sources_;
    std::vector<int> destinations_;
    std::vector<std::uint8_t> visited_;
    std::uint8_t visitStamp_ = 0;
    std::vector<std::int8_t> velocity_;
    std::vector<int> flowQueue_;
    std::vector<int> flowNext_;
    std::vector<std::uint8_t> flowMark_;
    std::uint8_t flowStamp_ = 0;
    std::uint64_t transfers_ = 0;
    int lastTransfers_ = 0;
    bool pressureEnabled_ = true;
    int pressureCountdown_ = 8;
    static constexpr int ActivePeriod = 8;
    static constexpr int IdlePeriod = 32;
    static constexpr int FlowDivisor = 8;
    static constexpr int SeedRun = 16;
    static constexpr int InertiaSteps = 3;
};

} // namespace flux_tuile
