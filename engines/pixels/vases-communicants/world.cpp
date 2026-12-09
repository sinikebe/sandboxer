#include "world.hpp"

#include <algorithm>
#include <cstring>

namespace vases {
namespace {

// Repeatable tie-breaker between candidates of the same row: no side is favoured.
std::uint32_t mix(std::uint32_t cell, std::uint32_t pass) {
    std::uint32_t bits = cell * 0x9e3779b9u + pass * 0x85ebca6bu;
    bits ^= bits >> 15;
    bits *= 0x2c1b3c6du;
    bits ^= bits >> 12;
    return bits;
}

} // namespace

World::World(int width, int height, bool absorption, bool footprints)
    : gravity_(width, height, absorption, footprints), parent_(cells().size(), -1), depth_(cells().size()), seen_(cells().size()) {
    queue_.resize(cells().size());
    rows_.resize(cells().size());
}

// The donor particle takes the place of the air, with its state.
void World::moveSheet(int donor, int air) {
    auto& g = gravity_;
    const int w = width();
    std::swap(g.materials_[donor], g.materials_[air]);
    std::swap(g.temperatures_[donor], g.temperatures_[air]);
    std::swap(g.humidity_[donor], g.humidity_[air]);
    if (!g.water_.empty()) {
        std::swap(g.water_[donor], g.water_[air]);
        g.arrival(donor, air);
    }
    g.wake(donor % w, donor / w, donor % w, donor / w);
    g.wake(air % w, air / w, air % w, air / w);
    lastPathLength_ = 1;
}

// Every particle on the path donor -> ... -> from moves one cell toward `air`
// and keeps its temperature and humidity. The path follows the search tree of
// the body of water: up from both ends to their common ancestor. Returns false,
// with nothing changed, when an earlier transfer of this pass cut the path.
bool World::moveChain(int donor, int from, int air) {
    auto& g = gravity_;
    const int w = width();
    const auto water = [&](int cell) { return g.materials_[cell] == Material::Water; };
    path_.clear();
    int a = donor, b = from;
    std::vector<int>& up = path_;
    std::vector<int>& down = down_;
    down.clear();
    while (a != b) {
        if (!water(a) || !water(b)) return false;
        if (depth_[a] >= depth_[b]) {
            up.push_back(a);
            if (parent_[a] == a) return false;
            a = parent_[a];
        } else {
            down.push_back(b);
            if (parent_[b] == b) return false;
            b = parent_[b];
        }
    }
    if (!water(a)) return false;
    up.push_back(a);
    for (auto it = down.rbegin(); it != down.rend(); ++it) up.push_back(*it);

    // Walk backwards from the air cell: each particle takes the next cell.
    const std::int16_t airTemperature = g.temperatures_[air];
    const std::uint8_t airHumidity = g.humidity_[air];
    int target = air;
    for (auto it = path_.rbegin(); it != path_.rend(); ++it) {
        g.temperatures_[target] = g.temperatures_[*it];
        g.humidity_[target] = g.humidity_[*it];
        if (!g.water_.empty()) {
            g.water_[target] = g.water_[*it];
            g.arrival(*it, target);
        }
        target = *it;
    }
    g.materials_[air] = Material::Water;
    g.materials_[donor] = Material::Air;
    g.temperatures_[donor] = airTemperature;
    g.humidity_[donor] = airHumidity;
    if (!g.water_.empty()) g.water_[donor] = {};
    g.wake(donor % w, donor / w, donor % w, donor / w);
    g.wake(air % w, air / w, air % w, air / w);
    // The new water cell joins the tree; the donor leaves it. The cells that
    // hung from the donor hang from another neighbour nearer the root, when
    // there is one; otherwise their branch is cut until the next pass.
    parent_[air] = from;
    depth_[air] = depth_[from] + 1;
    visited_.push_back(air);
    const int h = height();
    const int dx = donor % w, dy = donor / w;
    const int around[4] = {dy > 0 ? donor - w : -1, dx > 0 ? donor - 1 : -1, dx + 1 < w ? donor + 1 : -1,
                           dy + 1 < h ? donor + w : -1};
    for (int child : around) {
        if (child < 0 || !water(child) || parent_[child] != donor || child == air) continue;
        const int cx = child % w, cy = child / w;
        const int next[4] = {cy + 1 < h ? child + w : -1, cx > 0 ? child - 1 : -1, cx + 1 < w ? child + 1 : -1,
                             cy > 0 ? child - w : -1};
        for (int n : next)
            if (n >= 0 && n != donor && water(n) && parent_[n] >= 0 && depth_[n] < depth_[child] && n != air) {
                parent_[child] = n;
                break;
            }
    }
    lastPathLength_ = static_cast<int>(path_.size());
    return true;
}

// One levelling pass over every connected body of water (4 neighbours).
// Returns the number of transfers; `blocked` is set when a transfer that was
// due could not be made in this pass.
int World::levelPass(bool& blocked) {
    auto& g = gravity_;
    const auto& grid = g.materials_;
    const int w = width();
    const int h = height();
    const bool chain = mode_ == Levelling::Chain;
    // parent_ is -1 everywhere between passes: only the cells of this pass are reset.
    visited_.clear();
    if (++pass_ == 0) ++pass_;
    int moved = 0;
    // One queue for the whole pass: each body of water takes the next slice.
    int* const queue = queue_.data();
    int* const rows = rows_.data();
    std::size_t tail = 0;
    // Bottom-up: the search of a body starts at its lowest cell, so the cells
    // of its free surface are mostly leaves of the tree.
    const auto* bytes = reinterpret_cast<const unsigned char*>(grid.data());
    for (int row = h - 1; row >= 0; --row)
    for (int x = 0; x < w; ++x) {
        int root = row * w + x;
        if (grid[root] != Material::Water) {
            // Jump to the next water cell of the row.
            const void* found = std::memchr(bytes + root, static_cast<int>(Material::Water), static_cast<std::size_t>(w - x));
            if (!found) break;
            root = static_cast<int>(static_cast<const unsigned char*>(found) - bytes);
            x = root - row * w;
        }
        if (parent_[root] >= 0) continue;
        std::size_t cursor = tail;
        rows[tail] = row;
        donors_.clear();
        receivers_.clear();
        queue[tail++] = root;
        parent_[root] = root;
        depth_[root] = 0;
        int highestDonor = h, lowestReceiver = -1;
        // A free cell is listed once per body. Two bodies can share one: the
        // mark must not last the whole pass, or a body that cannot pour into
        // the cell would reserve it against one that can.
        if (++body_ == 0) {
            std::fill(seen_.begin(), seen_.end(), 0);
            ++body_;
        }
        const auto receiver = [&](int air, int row, int from) {
            if (seen_[air] == body_) return;
            seen_[air] = body_;
            // Lowest first.
            receivers_.push_back({(static_cast<std::uint64_t>(h - row) << 32) | mix(air, pass_), air, from});
            lowestReceiver = std::max(lowestReceiver, row);
        };
        for (; cursor < tail; ++cursor) {
            const int current = queue[cursor];
            const int cy = rows[cursor];  // kept beside the queue: no division per cell
            const int cx = current - cy * w;
            const int next[4] = {cy > 0 ? current - w : -1, cx > 0 ? current - 1 : -1,
                                 cx + 1 < w ? current + 1 : -1, cy + 1 < h ? current + w : -1};
            static constexpr int rowStep[4] = {-1, 0, 0, 1};
            for (int k = 0; k < 4; ++k) {
                const int cell = next[k];
                if (cell < 0) continue;
                const Material m = grid[cell];
                if (m == Material::Water) {
                    if (parent_[cell] < 0) {
                        parent_[cell] = current;
                        depth_[cell] = depth_[current] + 1;
                        rows[tail] = cy + rowStep[k];
                        queue[tail++] = cell;
                    }
                } else if (m == Material::Air) {
                    if (k == 0) {
                        // Free surface: this water can leave, the air above it can fill.
                        donors_.push_back({(static_cast<std::uint64_t>(cy) << 32) | mix(current, pass_), current, current});
                        highestDonor = std::min(highestDonor, cy);
                        receiver(cell, cy - 1, current);
                    } else if (k != 3 && (cy + 1 >= h || grid[cell + w] != Material::Air)) {
                        // Air beside the water, resting on something (the
                        // case of water below it is covered by k == 0).
                        if (cy + 1 >= h || grid[cell + w] != Material::Water) receiver(cell, cy, current);
                    }
                }
            }
            if (cy == 0) {
                donors_.push_back({mix(current, pass_), current, current});
                highestDonor = 0;
            }
        }
        if (donors_.empty() || lowestReceiver <= highestDonor) continue;
        std::size_t limit = std::max<std::size_t>(1, donors_.size() * kPeriod / kRateDivisor);
        limit = std::min({limit, donors_.size(), receivers_.size()});
        const auto byKey = [](const Candidate& a, const Candidate& b) { return a.key < b.key; };
        std::partial_sort(donors_.begin(), donors_.begin() + limit, donors_.end(), byKey);
        std::partial_sort(receivers_.begin(), receivers_.begin() + limit, receivers_.end(), byKey);
        for (std::size_t k = 0; k < limit; ++k) {
            const int donor = donors_[k].cell, air = receivers_[k].cell, from = receivers_[k].from;
            if (air / w <= donor / w) break;  // the new water cell must be strictly lower
            // Earlier transfers of this pass may have used these cells.
            if (grid[donor] != Material::Water || grid[air] != Material::Air || grid[from] != Material::Water ||
                (donor >= w && grid[donor - w] != Material::Air)) {
                blocked = true;
                continue;
            }
            if (chain) {
                if (!moveChain(donor, from, air)) { blocked = true; continue; }
            } else {
                moveSheet(donor, air);
            }
            ++moved;
        }
    }
    for (std::size_t k = 0; k < tail; ++k) parent_[queue[k]] = -1;
    for (int cell : visited_) parent_[cell] = -1;
    transfers_ += static_cast<std::uint64_t>(moved);
    return moved;
}

void World::step() {
    gravity_.step();
    ++tick_;
    lastPathLength_ = 0;
    if (mode_ == Levelling::None) return;
    // At rest the pass is suspended: a pass that moved nothing will move
    // nothing either until a particle moves or the world is edited.
    if (gravity_.movedLastStep()) calm_ = false;
    if (calm_ || tick_ % kPeriod != 0) return;
    bool blocked = false;
    calm_ = levelPass(blocked) == 0 && !blocked;
}

} // namespace vases
