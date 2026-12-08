#pragma once

#include <cstdint>
#include <vector>

namespace vases { class World; }

namespace sandboxer {

// The order of the IDs also gives the relative density in this prototype.
enum class Material : std::uint8_t { Air, Water, Sand, Rock };

struct State {
    std::int16_t temperature = 0;
    std::uint8_t humidity = 0;
};

class World {
public:
    World(int width, int height);
    int width() const { return width_; }
    int height() const { return height_; }
    Material at(int x, int y) const;
    State state(int x, int y) const;
    void set(int x, int y, Material material, State state = {});
    void step();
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
    void wake(int minX, int minY, int maxX, int maxY);
    void update(int x, int y, int source);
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
