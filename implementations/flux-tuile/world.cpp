#include "world.hpp"

#include <algorithm>
#include <cstddef>
#include <functional>

namespace flux_tuile {

using sandboxer::Material;
using sandboxer::State;

World::World(int width, int height)
    : gravity_(width, height), visited_(static_cast<std::size_t>(width) * height),
      velocity_(visited_.size()), flowMark_(visited_.size()) {}

void World::set(int x, int y, Material material, State state) {
    gravity_.set(x, y, material, state);
    pressureCountdown_ = std::min(pressureCountdown_, ActivePeriod);
}

void World::setPressureEnabled(bool enabled) {
    pressureEnabled_ = enabled;
    if (enabled) pressureCountdown_ = 1;
    else flowQueue_.clear();
}

void World::localFlux() {
    if (++flowStamp_ == 0) {
        std::fill(flowMark_.begin(), flowMark_.end(), 0);
        ++flowStamp_;
    }
    flowNext_.clear();
    const int w = width(), h = height();
    for (const int cell : flowQueue_) {
        const int speed = velocity_[cell];
        if (!speed || gravity_.materialAtIndex(cell) != Material::Water) continue;
        velocity_[cell] = 0;
        const int direction = speed > 0 ? 1 : -1;
        const int x = cell % w, y = cell / w;
        if (x + direction < 0 || x + direction >= w) continue;
        const int target = cell + direction;
        const auto there = gravity_.materialAtIndex(target);
        if (there == Material::Air) {
            if (y + 1 < h && gravity_.materialAtIndex(target + w) == Material::Air) continue;
            const State water = gravity_.state(x, y);
            const State air = gravity_.state(x + direction, y);
            gravity_.set(x, y, Material::Air, air);
            gravity_.set(x + direction, y, Material::Water, water);
        } else if (there != Material::Water) continue;

        const int remaining = speed - direction;
        if (remaining) {
            velocity_[target] = static_cast<std::int8_t>(remaining);
            if (flowMark_[target] != flowStamp_) {
                flowMark_[target] = flowStamp_;
                flowNext_.push_back(target);
            }
        }
    }
    flowQueue_.swap(flowNext_);
}

void World::pressurePass() {
    const int w = width(), h = height();
    const auto& materials = gravity_.cells();
    if (++visitStamp_ == 0) {
        std::fill(visited_.begin(), visited_.end(), 0);
        ++visitStamp_;
    }
    lastTransfers_ = 0;

    // A long run seeds a pressurised body. Small, isolated droplets remain in
    // the local solver. Flooding from a seed still follows one-pixel necks, so
    // a large basin connected through a narrow channel stays one component.
    auto addRun = [&](int x, int y) {
        const int row = y * w;
        int left = x, right = x + 1;
        while (left > 0 && materials[row + left - 1] == Material::Water &&
               visited_[row + left - 1] != visitStamp_) --left;
        while (right < w && materials[row + right] == Material::Water &&
               visited_[row + right] != visitStamp_) ++right;
        for (int current = left; current < right; ++current) {
            const int cell = row + current;
            visited_[cell] = visitStamp_;
            if (y == 0 || materials[cell - w] == Material::Air) {
                sources_.push_back(cell);
                if (y > 0) destinations_.push_back(cell - w);
            }
        }
        queue_.push_back({left, right, y});
        return right;
    };

    for (int y = 0; y < h; ++y) {
        const int row = y * w;
        for (int x = 0; x < w;) {
            if (materials[row + x] != Material::Water || visited_[row + x] == visitStamp_) {
                ++x;
                continue;
            }
            int end = x + 1;
            while (end < w && materials[row + end] == Material::Water &&
                   visited_[row + end] != visitStamp_) ++end;
            if (end - x < SeedRun) { x = end; continue; }

            queue_.clear();
            sources_.clear();
            destinations_.clear();
            addRun(x, y);
            for (std::size_t cursor = 0; cursor < queue_.size(); ++cursor) {
                const Run run = queue_[cursor];
                for (int direction : {-1, 1}) {
                    const int neighbourY = run.y + direction;
                    if (neighbourY < 0 || neighbourY >= h) continue;
                    const int neighbourRow = neighbourY * w;
                    for (int neighbourX = run.x0; neighbourX < run.x1;) {
                        if (materials[neighbourRow + neighbourX] == Material::Water &&
                            visited_[neighbourRow + neighbourX] != visitStamp_)
                            neighbourX = addRun(neighbourX, neighbourY);
                        else ++neighbourX;
                    }
                }
            }

            std::sort(sources_.begin(), sources_.end());
            std::sort(destinations_.begin(), destinations_.end(), std::greater<int>{});
            int budget = std::max(1, static_cast<int>(sources_.size()) * ActivePeriod / FlowDivisor);
            for (std::size_t i = 0, j = 0; i < sources_.size() && j < destinations_.size() && budget > 0;) {
                const int from = sources_[i++], to = destinations_[j++];
                if (to / w <= from / w) break;
                if (gravity_.materialAtIndex(from) != Material::Water ||
                    gravity_.materialAtIndex(to) != Material::Air) continue;
                const State water = gravity_.state(from % w, from / w);
                const State air = gravity_.state(to % w, to / w);
                gravity_.set(from % w, from / w, Material::Air, air);
                gravity_.set(to % w, to / w, Material::Water, water);
                const int horizontal = to % w - from % w;
                if (horizontal) {
                    velocity_[to] = static_cast<std::int8_t>(horizontal > 0 ? InertiaSteps : -InertiaSteps);
                    flowQueue_.push_back(to);
                }
                --budget;
                ++lastTransfers_;
            }
            x = end;
        }
    }
    transfers_ += static_cast<std::uint64_t>(lastTransfers_);
}

void World::step() {
    if (pressureEnabled_ && !flowQueue_.empty()) localFlux();
    gravity_.step();
    if (pressureEnabled_ && --pressureCountdown_ <= 0) {
        pressurePass();
        pressureCountdown_ = lastTransfers_ ? ActivePeriod : IdlePeriod;
    }
}

} // namespace flux_tuile
