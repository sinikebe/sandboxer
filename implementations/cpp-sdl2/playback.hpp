#pragma once

#include <algorithm>
#include <array>

namespace sandboxer {

class Playback {
public:
    static constexpr int baseStepsPerSecond = 60;

    void adjustSpeed(int direction) {
        selected_ = std::clamp(selected_ + direction, 0, static_cast<int>(speeds_.size()) - 1);
    }

    const char* label() const { return speeds_[selected_].label; }
    bool canSlowDown() const { return selected_ > 0; }
    bool canSpeedUp() const { return selected_ + 1 < static_cast<int>(speeds_.size()); }

    // Keep the fraction of a step between frames. Ignore long window stalls.
    int stepsDue(double elapsedSeconds) {
        const double elapsedTicks = std::clamp(elapsedSeconds * baseStepsPerSecond, 0.0, 4.0);
        const double total = fraction_ + elapsedTicks * speeds_[selected_].factor;
        const int steps = static_cast<int>(total);
        fraction_ = total - steps;
        return steps;
    }

    void clearFraction() { fraction_ = 0.0; }

private:
    struct Speed {
        double factor;
        const char* label;
    };
    static constexpr std::array<Speed, 5> speeds_{{
        {0.5, "X0.5"}, {1, "X1"}, {2, "X2"}, {4, "X4"}, {8, "X8"}
    }};
    int selected_ = 1;
    double fraction_ = 0.0;
};

} // namespace sandboxer
