#include "world.hpp"

#include <algorithm>
#include <array>
#include <cstring>

namespace vases {

World::World(int width, int height)
    : gravity_(width, height), parent_(cells().size()), used_(cells().size()) {
    queue_.reserve(cells().size());
}

void World::movePath(int end, int air) {
    const int w = width();
    const State displacedAir = state(air % w, air / w);
    int target = air;
    lastPathLength_ = 0;
    while (true) {
        // Walk backwards. Each water particle takes its neighbour's vacated
        // cell; its temperature and humidity stay with it throughout.
        set(target % w, target / w, Material::Water, state(end % w, end / w));
        used_[target] = 1;
        ++lastPathLength_;
        target = end;
        if (parent_[end] == end) break;
        end = parent_[end];
    }
    set(target % w, target / w, Material::Air, displacedAir);
    used_[target] = 1;
    ++transfers_;
}

bool World::findAndTransfer() {
    const auto& grid = cells();
    const int w = width();
    const int h = height();
    std::fill(parent_.begin(), parent_.end(), -1);
    // Row order selects the highest exposed donor in each remaining component.
    for (int y = 0; y < h - 1; ++y) {
        for (int x = 0; x < w; ++x) {
            const int donor = y * w + x;
            if (grid[donor] != Material::Water || used_[donor] || parent_[donor] >= 0) continue;
            if (y > 0 && grid[donor - w] != Material::Air) continue;

            queue_.clear();
            queue_.push_back(donor);
            parent_[donor] = donor;
            int bestEnd = -1;
            int bestAir = -1;
            int bestY = y;
            for (std::size_t cursor = 0; cursor < queue_.size(); ++cursor) {
                const int current = queue_[cursor];
                const int cy = current / w;
                const int cx = current % w;
                const std::array<int, 4> neighbours = {
                    cy + 1 < h ? current + w : -1, cx + 1 < w ? current + 1 : -1,
                    cx > 0 ? current - 1 : -1, cy > 0 ? current - w : -1
                };
                for (int next : neighbours) {
                    if (next < 0 || used_[next]) continue;
                    if (grid[next] == Material::Water && parent_[next] < 0) {
                        parent_[next] = current;
                        queue_.push_back(next);
                    } else if (grid[next] == Material::Air && next / w > bestY &&
                               (next / w == h - 1 || grid[next + w] != Material::Air)) {
                        // The new water cell is strictly lower than the donor.
                        // Above a receiving column this requires a two-pixel
                        // surface difference, so equal levels remain stable.
                        bestEnd = current;
                        bestAir = next;
                        bestY = next / w;
                    }
                }
            }
            if (bestAir >= 0) {
                movePath(bestEnd, bestAir);
                return true;
            }
        }
    }
    return false;
}

void World::step() {
    gravity_.step();
    lastPathLength_ = 0;
    if (!enabled_) return;
    const auto& grid = cells();
    if (!resting_.empty() && std::memcmp(resting_.data(), grid.data(), grid.size()) == 0) return;

    const bool gravityMoved = gravity_.copyLastMoveMask(used_);
    constexpr int transferBudget = 8;
    for (int i = 0; i < transferBudget; ++i) {
        if (!findAndTransfer()) {
            // Reservations expire next step. Cache only a failed search on
            // the entire grid with no cells blocked by either solver.
            if (i == 0 && !gravityMoved) resting_ = grid;
            break;
        }
        resting_.clear();
    }
}

} // namespace vases
