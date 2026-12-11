#pragma once

#include "air_regions.hpp"

#include <algorithm>
#include <cstdint>
#include <set>
#include <vector>

namespace sbx::principal {

// Only awake tiles are traversed. A change can insert the next tile while a
// row is being visited. The ordered set keeps the dense solver's pixel order.
class ClimateTiles {
public:
    static constexpr int Side = 32;

    void initialize(int width, int height) {
        width_ = width;
        height_ = height;
        columns_ = (width + Side - 1) / Side;
        rows_ = (height + Side - 1) / Side;
        awake_.assign(columns_ * rows_, true);
        lastVisit_.resize(awake_.size());
        for (int id = 0; id < total(); ++id) active_.insert(active_.end(), id);
    }

    void wake(int left, int top, int right, int bottom) {
        if (allAwake()) return;
        const int x0 = std::max(0, left) / Side, y0 = std::max(0, top) / Side;
        const int x1 = std::min(width_ - 1, right) / Side, y1 = std::min(height_ - 1, bottom) / Side;
        for (int ty = y0; ty <= y1; ++ty) for (int tx = x0; tx <= x1; ++tx) {
            const int id = ty * columns_ + tx;
            if (!awake_[id]) { awake_[id] = true; active_.insert(id); }
        }
    }

    template<class Quiet, class Span, class Dense>
    void visit(unsigned step, int period, const Quiet& quiet, const Span& span, const Dense& dense) {
        ++pass_;
        visited_ = 0;
        denseVisited_ = 0;
        // A tile sleeps only after a proof of equilibrium for every site. An
        // unlucky random draw or a slow pore is never evidence of equilibrium.
        if (step % 32 == 0) {
            for (auto it = active_.begin(); it != active_.end();) {
                const int id = *it, x = id % columns_ * Side, y = id / columns_ * Side;
                countVisit(id);
                if (quiet(x, y, std::min(x + Side, width_), std::min(y + Side, height_))) {
                    awake_[id] = false;
                    it = active_.erase(it);
                } else ++it;
            }
        }
        // A handful of quiet tiles would send the whole storm through the
        // serial sparse traversal. Visit those equilibrium cells too. The next
        // sleep check still examines every tile and can switch back to sparse.
        const int asleep = total() - int(active_.size());
        if (total() >= 256 && asleep > 0 && asleep <= total() / 20) {
            for (int id = 0; id < total(); ++id) {
                if (!awake_[id]) {
                    awake_[id] = true;
                    active_.insert(id);
                }
            }
        }
        const int first = period - 1 - int(step % period);
        if (allAwake()) {
            // A storm visits whole rows without consulting an index per tile.
            const int updated = first < height_ ? ((height_ - 1 - first) / Side + 1) * columns_ : 0;
            visited_ = denseVisited_ = updated;
            // The physical pass covers this prefix. A sleep check may also
            // have visited tiles in a short last band with no scheduled row.
            if (step % 32 == 0) {
                for (int id = updated; id < total(); ++id)
                    if (lastVisit_[id] == pass_) ++visited_;
            }
            if (first < height_) dense(first);
            return;
        }
        for (auto band = active_.begin(); band != active_.end();) {
            const int ty = *band / columns_, start = ty * columns_, end = start + columns_;
            for (int y = ty * Side + first; y < std::min((ty + 1) * Side, height_); y += period) {
                const bool backwards = ((step / period) + y) & 1;
                auto it = active_.lower_bound(backwards ? end : start);
                while (backwards ? it != active_.begin() : it != active_.end()) {
                    if (backwards) --it;
                    const int id = *it;
                    if (id < start || id >= end) break;
                    countVisit(id);
                    const int tx = id - start, x = tx * Side;
                    span(x, std::min(x + Side, width_), y, backwards, bordersSleep(tx, ty));
                    if (!backwards) ++it;
                }
            }
            band = active_.lower_bound(end);
        }
    }

    // Gas mixes once per 16 steps. Partition shifts permit transport across
    // window borders. Gather before running: a changed edge can wake a tile.
    void windows(unsigned step, int side, std::vector<AirWindow>& jobs) {
        jobs.clear();
        if (active_.empty()) return;
        const unsigned epoch = step / 16;
        const int sx = (epoch & 1u) ? side / 2 : 0;
        const int sy = ((epoch ^ (epoch >> 1)) & 1u) ? side / 2 : 0;
        const int phase = int(step & 15u);
        auto gather = [&](int xmin, int ymin, int xmax, int ymax, int owner) {
            const int lastX = (xmax - 1 + sx) / side;
            for (int by = (ymin + sy) / side; by <= (ymax - 1 + sy) / side; ++by) {
                int bx = (xmin + sx) / side;
                bx += (phase - (3 * by + bx)) & 15;
                for (; bx <= lastX; bx += 16) {
                    const int x = bx * side - sx, y = by * side - sy;
                    const AirWindow region{std::max(0, x), std::max(0, y),
                                           std::min(width_, x + side), std::min(height_, y + side)};
                    int first = -1;
                    for (int ty = region.y0 / Side; ty <= (region.y1 - 1) / Side; ++ty)
                        for (int tx = region.x0 / Side; tx <= (region.x1 - 1) / Side; ++tx) {
                            const int id = ty * columns_ + tx;
                            if (awake_[id] && first < 0) first = id;
                            if (id >= denseVisited_) countVisit(id);
                        }
                    if (owner < 0 || first == owner) jobs.push_back(region);
                }
            }
        };
        if (allAwake()) { gather(0, 0, width_, height_, -1); return; }
        for (const int id : active_) {
            const int x = (id % columns_) * Side, y = (id / columns_) * Side;
            gather(x, y, std::min(width_, x + Side), std::min(height_, y + Side), id);
        }
        std::sort(jobs.begin(), jobs.end(), [](const AirWindow& a, const AirWindow& b) {
            return a.y0 == b.y0 ? a.x0 < b.x0 : a.y0 < b.y0;
        });
    }

    bool allAwake() const { return int(active_.size()) == total(); }
    int visited() const { return visited_; }
    int total() const { return int(awake_.size()); }

private:
    void countVisit(int id) {
        if (lastVisit_[id] != pass_) {
            lastVisit_[id] = pass_;
            ++visited_;
        }
    }

    bool bordersSleep(int tx, int ty) const {
        if (allAwake()) return false;
        for (int y = std::max(0, ty - 1); y <= std::min(rows_ - 1, ty + 1); ++y)
            for (int x = std::max(0, tx - 1); x <= std::min(columns_ - 1, tx + 1); ++x)
                if (!awake_[y * columns_ + x]) return true;
        return false;
    }

    int width_ = 0, height_ = 0, columns_ = 0, rows_ = 0, visited_ = 0, denseVisited_ = 0;
    std::set<int> active_;
    std::vector<std::uint8_t> awake_;
    std::vector<std::uint64_t> lastVisit_;
    std::uint64_t pass_ = 0;
};

} // namespace sbx::principal
