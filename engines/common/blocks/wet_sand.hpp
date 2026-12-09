#pragma once

#include "sbx_interne.h"
#include "surface.h"

#include <algorithm>
#include <cstdint>
#include <vector>

namespace sbx::blocks {

// A free water pixel holds 64 quanta. A sand pixel can bind 16 of them in
// its pores. Both wet sand and partially filled free pixels keep their exact
// parcel when a block, a body, a surface pass or the brush moves matter.
class WetSand {
    enum { Full = 64, Capacity = 16, Intake = 2 };
    struct Parcel {
        std::int32_t sensible = 0;  // quanta times the native water temperature
        std::uint8_t amount = 0;
    };
    std::vector<Parcel> parcels_;

    void move(int src, int dst, int amount) {
        auto& a = parcels_[src];
        auto& b = parcels_[dst];
        // Keep the division remainder with the donor. The last quantum takes
        // its remaining heat, including for temperatures below zero.
        const int heat = a.sensible * amount / a.amount;
        a.amount -= amount;
        a.sensible -= heat;
        b.amount += amount;
        b.sensible += heat;
    }

    // Only the two sites sharing this face may exchange a parcel. Emptying
    // the last free quantum opens an air pixel for the native flow rule.
    unsigned face(std::uint8_t* material, std::uint32_t* state, int a, int b, bool vertical) {
        const int ma = material[a], mb = material[b];
        int src = a, dst = b, amount = 0;
        if ((ma == EAU && mb == SABLE) || (ma == SABLE && mb == EAU)) {
            if (mb == EAU) std::swap(src, dst);
            amount = std::min({int(Intake), int(parcels_[src].amount), Capacity - parcels_[dst].amount});
        } else if (ma == SABLE && mb == SABLE) {
            // A saturation gradient wets the next grain. Gravity biases a
            // vertical exchange downwards by one quantum of capillary head.
            int difference = parcels_[a].amount - parcels_[b].amount + int(vertical);
            if (difference < 0) { difference = -difference; std::swap(src, dst); }
            amount = std::min({difference / 2, int(Intake), int(parcels_[src].amount),
                               Capacity - parcels_[dst].amount});
        } else if (vertical && ma == EAU && mb == EAU) {
            // Refill a partially drained pixel from immediately above. The
            // volume change reaches the free surface as the lower pores fill.
            amount = std::min(int(parcels_[a].amount), Full - parcels_[b].amount);
        }
        if (amount <= 0) return 0;
        move(src, dst, amount);
        if (material[src] == EAU && !parcels_[src].amount) {
            material[src] = AIR;
            if (state) state[src] = 0;
            return Transferred | Vacated;
        }
        return Transferred;
    }

public:
    enum { Transferred = 1, Vacated = 2 };

    bool active() const { return !parcels_.empty(); }

    void initialize(const grille& g, const SbxScene& s) {
        if (!(s.interactions & SBX_ABSORPTION)) return;
        parcels_.resize(std::size_t(g.ligne) * g.hp);
        for (int y = 0; y < g.h; ++y) {
            for (int x = 0; x < g.w; ++x) {
                const int k = (y + 1) * g.ligne + x + 1;
                if (g.c[k] == EAU) depositWater(k, s.temperature ? s.temperature[y * g.w + x] : 0);
            }
        }
    }

    void depositWater(int k, int temperature) { parcels_[k] = {temperature * Full, Full}; }

    unsigned exchange(std::uint8_t* material, std::uint32_t* state, int k, int stride) {
        // Each phase partitions the world into disjoint 2x2 blocks. In the
        // opposite phase we visit the faces on the other side of each site.
        if (!(parcels_[k].amount | parcels_[k + 1].amount |
              parcels_[k + stride].amount | parcels_[k + stride + 1].amount)) return 0;
        unsigned changed = face(material, state, k, k + stride, true);
        changed |= face(material, state, k + 1, k + stride + 1, true);
        changed |= face(material, state, k, k + 1, false);
        changed |= face(material, state, k + stride, k + stride + 1, false);
        return changed;
    }

    // Capillary contact with a supporting grain can hold a slope. A grain
    // with an empty space below still falls. The middle of the saturation
    // range binds most strongly; at saturation a bridge holds less readily.
    unsigned bonds(int k, int stride, unsigned materials, unsigned draw) const {
        unsigned bonds = 0;
        for (int x = 0; x < 2; ++x) {
            if (((materials >> (2 * x)) & 0x33u) != (SABLE | SABLE << 4)) continue;
            const int amount = std::max(parcels_[k + x].amount, parcels_[k + stride + x].amount);
            const int strength = std::min(2 * amount, 3 * Capacity / 2 - amount);
            if (int(draw) < strength) bonds |= 1u << x;
        }
        return bonds;
    }

    template <class Rule>
    void applyBonds(int k, int stride, unsigned before, unsigned draw, Rule rule,
                    std::uint8_t& after, std::uint8_t& permutation, std::uint8_t& movement) const {
        if (after == before) return;
        const unsigned held = bonds(k, stride, before, draw);
        if (!held) return;
        permutation = rule(before, draw, held);
        after = 0;
        bool vertical = false;
        for (int dst = 0; dst < 4; ++dst) {
            const int src = (permutation >> (2 * dst)) & 3;
            after |= ((before >> (2 * src)) & 3) << (2 * dst);
            vertical |= (src / 2 != dst / 2);
        }
        // Flags shared by both block engines: bits 0/1 mark displaced water,
        // bit 2 wakes the free-surface levelling after vertical movement.
        movement = std::uint8_t(leve_bloc(before, after) | (vertical ? 4 : 0));
    }

    void permute(int k, int stride, unsigned permutation) {
        const Parcel old[] = {parcels_[k], parcels_[k + 1], parcels_[k + stride], parcels_[k + stride + 1]};
        parcels_[k] = old[permutation & 3];
        parcels_[k + 1] = old[(permutation >> 2) & 3];
        parcels_[k + stride] = old[(permutation >> 4) & 3];
        parcels_[k + stride + 1] = old[permutation >> 6];
    }

    void swap(int a, int b) { if (active()) std::swap(parcels_[a], parcels_[b]); }

    void lowerJet(int water, int destination, int top, int stride) {
        if (!active()) return;
        const Parcel air = parcels_[destination];
        parcels_[destination] = parcels_[water];
        for (int k = water; k > top; k -= stride) parcels_[k] = parcels_[k - stride];
        parcels_[top] = air;
    }

    std::uint8_t saturation(int material, int k) const {
        return active() && material == SABLE ? std::uint8_t(parcels_[k].amount * 255 / Capacity) : 0;
    }

    std::int16_t temperature(int material, int k, std::int16_t native) const {
        if (!active() || !parcels_[k].amount) return native;
        const auto& p = parcels_[k];
        if (material == EAU) return std::int16_t(p.sensible / p.amount);
        // The skeleton and the retained water carry their separate sensible
        // heat. The inspector shows the temperature of the wet mixture.
        return std::int16_t((Full * native + p.sensible) / (Full + p.amount));
    }

    SbxEauSable water(const grille& g) const {
        SbxEauSable sum{};
        if (!active()) {
            sum.libre = std::int64_t(std::count(g.c, g.c + std::size_t(g.ligne) * g.hp, EAU)) * Full;
            return sum;
        }
        for (std::size_t i = 0; i < parcels_.size(); ++i) {
            const int n = parcels_[i].amount;
            if (g.c[i] == EAU) sum.libre += n;
            else if (g.c[i] == SABLE) sum.retenue += n;
        }
        return sum;
    }

    void readSaturation(const grille& g, std::uint8_t* out) const {
        if (!active()) { std::fill_n(out, std::size_t(g.w) * g.h, 0); return; }
        for (int y = 0; y < g.h; ++y) {
            const int row = (y + 1) * g.ligne + 1;
            for (int x = 0; x < g.w; ++x)
                out[std::size_t(y) * g.w + x] = saturation(g.c[row + x], row + x);
        }
    }
};

} // namespace sbx::blocks
