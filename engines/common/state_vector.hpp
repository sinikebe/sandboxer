#pragma once

#include <array>
#include <cstddef>
#include <type_traits>
#include <utility>

namespace sbx {

// Each axis names one additive stock. Keep the native cell layout, including
// narrow bounded stocks such as pore water. The rule has already limited the
// signed delta to what the donor can supply and the receiver can hold.
template<class State, auto... Axes>
struct StateVector {
    using Quantity = std::common_type_t<decltype(std::declval<State&>().*Axes)...>;
    std::array<Quantity, sizeof...(Axes)> values;

    static StateVector read(const State& state) { return {{state.*Axes...}}; }

    void addTo(State& state) const {
        std::size_t i = 0;
        ((state.*Axes += values[i++]), ...);
    }

    void takeFrom(State& state) const {
        std::size_t i = 0;
        ((state.*Axes -= values[i++]), ...);
    }

    void transfer(State& donor, State& receiver) const {
        takeFrom(donor);
        addTo(receiver);
    }
};

} // namespace sbx
