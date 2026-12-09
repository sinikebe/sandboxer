#pragma once

#include "../cpp-sdl2/world.hpp"

namespace vases {

using sandboxer::Material;
using sandboxer::State;

// Gravity uses the baseline CPU solver. A levelling pass then moves water
// from the high surfaces of each connected body of water to its lower free
// spots (communicating vessels), at a rate set by the size of the surface.
class World {
public:
    // How a transfer is carried out:
    //   Sheets  the water particle of the high surface jumps to the low spot
    //           with its temperature and humidity;
    //   Chain   every particle on a connected path through the water moves one
    //           cell toward the low spot and keeps its state (the flow goes
    //           through the liquid, as in a pipe).
    enum class Levelling : std::uint8_t { None, Sheets, Chain };
    // One pass every kPeriod steps moves at most surface * kPeriod / kRateDivisor
    // particles per body of water (at least one): the same rate as the
    // « union » pass of the Margolus engine.
    static constexpr int kPeriod = 4, kRateDivisor = 8;

    World(int width, int height, bool absorption = false, bool footprints = false);
    int width() const { return gravity_.width(); }
    int height() const { return gravity_.height(); }
    Material at(int x, int y) const { return gravity_.at(x, y); }
    State state(int x, int y) const { return gravity_.state(x, y); }
    const sandboxer::World& gravity() const { return gravity_; }
    void set(int x, int y, Material material, State state = {}) {
        gravity_.set(x, y, material, state);
        calm_ = false;
    }
    int applySandLoads(const SbxAppuiSable* loads, int n, const SbxVolumesCellules* bodies, SbxCaseDeCorps occupied) {
        const double before = gravity_.loadEnergy().external_work;
        const int accepted = gravity_.applySandLoads(loads,n,bodies,occupied);
        if (gravity_.loadEnergy().external_work > before) calm_ = false;
        return accepted;
    }
    void moveToAir(int src, int dst) {
        const int x = src % width(), y = src / width(), nx = dst % width(), ny = dst / width();
        const auto air = state(nx, ny);
        set(nx, ny, at(x, y), state(x, y));
        set(x, y, Material::Air, air);
        gravity_.arrival(src, dst, true);
    }
    const std::vector<Material>& cells() const { return gravity_.cells(); }
    void step();

    void setLevelling(Levelling mode) { mode_ = mode; calm_ = false; }
    Levelling levelling() const { return mode_; }
    void setPressureEnabled(bool enabled) { setLevelling(enabled ? Levelling::Chain : Levelling::None); }
    bool pressureEnabled() const { return mode_ != Levelling::None; }
    std::uint64_t transfers() const { return transfers_; }
    int lastPathLength() const { return lastPathLength_; }

private:
    struct Candidate {
        std::uint64_t key;  // row and tie-breaker
        int cell;
        int from;           // receivers: the water cell the new water touches
    };
    int levelPass(bool& blocked);
    bool moveChain(int donor, int from, int air);
    void moveSheet(int donor, int air);

    sandboxer::World gravity_;
    std::vector<int> parent_;
    std::vector<int> depth_;
    std::vector<int> queue_;
    std::vector<int> rows_;
    std::vector<int> visited_;
    std::vector<int> path_;
    std::vector<int> down_;
    std::vector<std::uint32_t> seen_;
    std::vector<Candidate> donors_;
    std::vector<Candidate> receivers_;
    Levelling mode_ = Levelling::Chain;
    bool calm_ = false;
    std::uint32_t tick_ = 0;
    std::uint32_t pass_ = 0;
    std::uint32_t body_ = 0;  // one mark of seen_ per body of water
    std::uint64_t transfers_ = 0;
    int lastPathLength_ = 0;
};

} // namespace vases
