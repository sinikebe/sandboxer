#pragma once

#include "../../common/mouillage_cellule.h"
#include "../../common/volumes_cellules.h"

#include <cstdint>
#include <vector>

namespace vases { class World; }

namespace sandboxer {

// The order of the IDs also gives the relative density in this prototype.
enum class Material : std::uint8_t { Air, Water, Sand, Rock };

// On a water cell this is the free parcel. On a sand cell it is pore water.
// Sensible heat travels with each transferred fraction, including rounding remainders.
struct WaterContent {
    std::uint16_t amount = 0;
    std::int32_t heat = 0;  // sensible heat of this parcel
    double grainHeat = 0.;  // contact heat on the solid matrix
    SbxVitessePore velocity{};
    std::uint8_t inFlight = 0;
    std::uint8_t packing = 0;
};

struct State {
    std::int16_t temperature = 0;
    std::uint8_t humidity = 0;
    WaterContent water{};
};

class World {
public:
    World(int width, int height, bool absorption = false, bool footprints = false);
    static constexpr int waterUnit = 256, poreCapacity = waterUnit / 4;
    int width() const { return width_; }
    int height() const { return height_; }
    Material at(int x, int y) const;
    State state(int x, int y) const;
    void set(int x, int y, Material material, State state = {});
    std::int16_t localTemperature(int x, int y) const;
    std::uint8_t saturation(int cell) const;
    void saturations(std::uint8_t* result) const;
    void waterStorage(std::int64_t& free, std::int64_t& retained) const;
    void step();
    const sbx_wetting_energy& wettingEnergy() const { return wetting_; }
    const sbx_retained_transport_energy& transportEnergy() const { return transport_; }
    void arrival(int from, int to, bool imposed = false);
    int applySandLoads(const SbxAppuiSable* loads, int count, const SbxVolumesCellules* bodies = nullptr,
                       SbxCaseDeCorps occupied = nullptr);
    const SbxEnergieAppui& loadEnergy() const { return loadEnergy_; }
    // A subsequent solver can reserve cells already exchanged by gravity.
    bool copyLastMoveMask(std::vector<std::uint8_t>& mask) const;
    // True when the last step moved at least one particle.
    bool movedLastStep() const { return changed_; }
    const std::vector<Material>& cells() const { return materials_; }

private:
    friend class vases::World;  // the levelling pass moves water and its state directly
    enum class SurfaceActivity : std::uint8_t { Resting, Changed, Flowing };
    struct Span {
        int first;
        int last;
    };
    int index(int x, int y) const;
    void wake(int minX, int minY, int maxX, int maxY, bool freeSurface = true);
    void update(int x, int y, int source);
    bool hasFixedSupport(int cell) const;
    bool bondedLedge(int cell, int dx, int y) const;
    void wetGrain(int x, int y, int source);
    void takeWater(int x, int y, int source, int nx, int ny, int target, int amount);
    void levelRow(int y);
    void exchange(int x, int y, int source, int dx, int dy);
    void sink(int x, int y, int source, int dx);
    bool confined(int cell) const;
    int surfaceSpot(int tx, int ty, int first) const;

    int width_;
    int height_;
    std::vector<Material> materials_;
    std::vector<std::int16_t> temperatures_;
    std::vector<std::uint8_t> humidity_;
    std::vector<WaterContent> water_;  // optional local water, heat and soil state
    bool absorption_, footprints_;
    SbxEnergieAppui loadEnergy_{};
    sbx_wetting_energy wetting_{};
    sbx_retained_transport_energy transport_{};
    std::vector<std::uint8_t> moved_;
    std::vector<Span> active_;
    std::vector<Span> pending_;
    std::vector<SurfaceActivity> surfaceActivity_;
    std::uint32_t tick_ = 0;
    std::uint8_t stamp_ = 0;
    bool changed_ = false;
    // Columns surfaceSpot may still visit this tick (issue #14): a falling
    // cloud of sand and water would otherwise walk the surface thousands of
    // times per tick. When it runs out, displaced water rises as before.
    mutable long surfaceBudget_ = 0;
};

} // namespace sandboxer
