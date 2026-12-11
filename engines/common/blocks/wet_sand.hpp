#pragma once

#include <cstddef>

#include "sbx_interne.h"
#include "state_vector.hpp"
#include "surface.h"

#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <limits>
#include <vector>

namespace sbx::blocks {

// The cell rules transport all stacks in exactly the same order as material.
template<class Parcel>
inline void permuteParcels(std::vector<Parcel>& parcels, int k, int stride, unsigned permutation) {
    const Parcel old[] = {parcels[k], parcels[k + 1], parcels[k + stride], parcels[k + stride + 1]};
    parcels[k] = old[permutation & 3];
    parcels[k + 1] = old[(permutation >> 2) & 3];
    parcels[k + stride] = old[(permutation >> 4) & 3];
    parcels[k + stride + 1] = old[permutation >> 6];
}

template<class Parcel>
inline void lowerJetParcels(std::vector<Parcel>& parcels, int water, int destination, int top, int stride) {
    const Parcel air = parcels[destination];
    parcels[destination] = parcels[water];
    for (int k = water; k > top; k -= stride) parcels[k] = parcels[k - stride];
    parcels[top] = air;
}

// A free water pixel holds 64 quanta. A sand pixel can bind 16 of them in
// its pores. Both wet sand and partially filled free pixels keep their exact
// parcel when a block, a body, a surface pass or the brush moves matter.
template<bool VectorTransfers>
class WetSandModel {
public:
    enum { Full = 64, Capacity = 16, Intake = 2, Gravity = 4 };
private:
    struct Parcel {
        std::int64_t sensible = 0;  // 1 unit heats 1 quantum by 1 native temperature unit
        std::uint8_t amount = 0;
        std::int64_t kinetic = 0; // translational energy of water carried by this grain
    };
    using Water = StateVector<Parcel, &Parcel::sensible, &Parcel::amount, &Parcel::kinetic>;
    using Energy = StateVector<Parcel, &Parcel::sensible, &Parcel::kinetic>;
    struct Changes {
        std::int64_t potential = 0, surface = 0, thermal = 0;
    };
    std::vector<Parcel> parcels_;
    bool absorption_ = false;
    // Each tile (or row of blocks for the untiled solver) has a single writer
    // within either phase. Integer sums make the reported work thread independent.
    std::vector<Changes> changes_;

    struct Transport {
        std::int64_t potential = 0, kinetic = 0, thermal = 0, carrier = 0, external = 0;
        std::vector<int> arrivals;
    };
    std::vector<Transport> transport_;

    // Height is measured at cell centres. Free fall increases the actual
    // kinetic stock of the retained parcel. An imposed displacement uses
    // actuator work; the ordinary sand rule never raises a sand skeleton.
    void moveBound(int from, int to, int rowsDown, bool imposed, int region) {
        auto& p = parcels_[from];
        if (!p.amount) return;
        auto& t = transport_[region];
        const std::int64_t dU = -std::int64_t(Gravity) * rowsDown * p.amount;
        t.potential += dU;
        if (imposed) {
            t.external += dU;
        } else {
            const auto before = p.kinetic;
            const auto fromCarrier = std::max<std::int64_t>(0, dU - before);
            p.kinetic += fromCarrier - dU;
            t.carrier += fromCarrier;
            t.kinetic += p.kinetic - before;
        }
        if (p.kinetic) t.arrivals.push_back(to);
    }

    // Filling n quanta leaves (Capacity - n)^2 units of surface energy.
    // On a sand/sand face the minimum of the two quadratics balances the
    // amounts, shifted downhill by Gravity / 2. Truncating toward zero
    // excludes a last quantum whose total energy change would be zero.
    static_assert(Gravity % 2 == 0);
    template<bool Vertical>
    unsigned face(std::uint8_t* material, std::uint32_t* state, int a, int b,
                  Changes& changes) {
        const int ma = material[a], mb = material[b];
        int src = a, dst = b;
        int amount = 0, dSurface = 0;
        if (ma == SABLE && mb == SABLE) {
            const int balance = (int(parcels_[a].amount) - parcels_[b].amount +
                                 (Vertical ? Gravity / 2 : 0)) / 2;
            if (!balance) return 0;
            if (balance < 0) std::swap(src, dst);
            const int from = parcels_[src].amount, to = parcels_[dst].amount;
            amount = std::min({std::abs(balance), int(Intake), from, Capacity - to});
            dSurface = 2 * amount * (to - from + amount);
        } else if ((ma == SABLE && mb == EAU) || (ma == EAU && mb == SABLE)) {
            if (ma == SABLE) std::swap(src, dst);
            // Upward flow stops when the surface energy released by the
            // next quantum would no longer pay its gain in height.
            const int available = Capacity - parcels_[dst].amount;
            const int limit = available - (Vertical && src == b ? Gravity / 2 : 0);
            amount = std::min({int(parcels_[src].amount), int(Intake), limit});
            dSurface = amount * (amount - 2 * available);
        } else if (Vertical && ma == EAU && mb == EAU) {
            amount = std::min(int(parcels_[a].amount), Full - parcels_[b].amount);
        }
        if (amount <= 0) return 0;
        auto& donor = parcels_[src];
        auto& receiver = parcels_[dst];
        const int dPotential = !Vertical ? 0 : (src == a ? -Gravity : Gravity) * amount;
        const auto before = donor.sensible + receiver.sensible;
        // The last quantum takes the residual heat, even below zero.
        const auto heat = donor.sensible * amount / donor.amount;
        // Inter-grain redistribution carries its share of any existing
        // motion; neither diagnostic creates nor destroys kinetic energy.
        const auto carried = donor.kinetic ? donor.kinetic * amount / donor.amount : 0;
        if constexpr (VectorTransfers) {
            Water{{heat, amount, carried}}.transfer(donor, receiver);
            receiver.sensible -= dPotential + dSurface;
        } else {
            donor.kinetic -= carried;
            receiver.kinetic += carried;
            donor.amount -= amount;
            donor.sensible -= heat;
            receiver.amount += amount;
            receiver.sensible += heat - dPotential - dSurface;
        }
        changes.potential += dPotential;
        changes.surface += dSurface;
        changes.thermal += donor.sensible + receiver.sensible - before;
        if (material[src] == EAU && !donor.amount) {
            material[src] = AIR;
            if (state) state[src] = 0;
            return Transferred | Vacated;
        }
        return Transferred;
    }

public:
    enum { Transferred = 1, Vacated = 2 };

    bool active() const { return !parcels_.empty(); }

    void initialize(const grille& g, const SbxScene& s, std::size_t workerRegions, bool cycle = false) {
        absorption_ = (s.interactions & SBX_ABSORPTION) != 0;
        if (!absorption_ && !cycle) return;
        parcels_.resize(std::size_t(g.ligne) * g.hp);
        changes_.resize(workerRegions);
        transport_.resize(workerRegions);
        for (int y = 0; y < g.h; ++y) {
            for (int x = 0; x < g.w; ++x) {
                const int k = (y + 1) * g.ligne + x + 1;
                const int i = y * g.w + x;
                const int t = s.temperature ? s.temperature[i] : 0;
                if (g.c[k] == EAU) depositWater(k, t);
                else if (cycle && s.cycle && s.cycle->retained && g.c[k] == SABLE) {
                    const auto q = std::min<std::uint8_t>(Capacity, s.cycle->retained[i]);
                    parcels_[k] = {q * t, q};
                }
            }
        }
    }

    void depositWater(int k, int temperature) { parcels_[k] = {temperature * Full, Full}; }

    bool absorption() const { return absorption_; }
    int amount(int k) const { return parcels_[k].amount; }
    void addHeat(int k, std::int64_t heat) { parcels_[k].sensible += heat; }
    void receive(int k, int q, std::int64_t heat) {
        if constexpr (VectorTransfers) {
            Water{{heat, q, 0}}.addTo(parcels_[k]);
        } else {
            parcels_[k].amount += static_cast<std::uint8_t>(q);
            addHeat(k, heat);
        }
    }
    // The part removed carries both its sensible heat and its share of any
    // motion. Phase exchange thermalizes the latter at the interface.
    std::int64_t withdraw(int k, int q) {
        auto& p = parcels_[k];
        const auto h = p.sensible * q / p.amount, ke = p.kinetic * q / p.amount;
        if constexpr (VectorTransfers) {
            Water{{h, q, ke}}.takeFrom(p);
        } else {
            p.sensible -= h;
            p.kinetic -= ke;
            p.amount -= static_cast<std::uint8_t>(q);
        }
        return h + ke;
    }

    unsigned exchange(std::uint8_t* material, std::uint32_t* state, int k, int stride, int region) {
        // Each phase partitions the world into disjoint 2x2 blocks. In the
        // opposite phase we visit the faces on the other side of each site.
        // Without a pore in contact, only free water above a partially filled
        // water cell can move. Free parcels never carry grain kinetic energy.
        if (!absorption_ || (material[k] != SABLE && material[k + 1] != SABLE &&
            material[k + stride] != SABLE && material[k + stride + 1] != SABLE)) {
            unsigned changed = 0;
            if (material[k] == EAU && material[k + stride] == EAU && parcels_[k + stride].amount < Full)
                changed = face<true>(material, state, k, k + stride, changes_[region]);
            if (material[k + 1] == EAU && material[k + stride + 1] == EAU && parcels_[k + stride + 1].amount < Full)
                changed |= face<true>(material, state, k + 1, k + stride + 1, changes_[region]);
            return changed;
        }
        const int a = parcels_[k].amount, b = parcels_[k + 1].amount;
        const int c = parcels_[k + stride].amount, d = parcels_[k + stride + 1].amount;
        if (!(a | b | c | d)) return 0;
        auto& changes = changes_[region];
        unsigned changed = face<true>(material, state, k, k + stride, changes);
        changed |= face<true>(material, state, k + 1, k + stride + 1, changes);
        changed |= face<false>(material, state, k, k + 1, changes);
        changed |= face<false>(material, state, k + stride, k + stride + 1, changes);
        // An immobile block can acquire moving bound water by redistribution,
        // or a new support may have appeared since its previous visit.
        for (const int i : {k, k+1, k+stride, k+stride+1})
            if (parcels_[i].kinetic) transport_[region].arrivals.push_back(i);
        return changed;
    }

    void resolveImpacts(const grille& g) { resolveImpacts(g, [](int) {}); }

    template<class Changed>
    void resolveImpacts(const grille& g, const Changed& changed) {
        // Resolve after the parallel permutations and the surface pass. A
        // free-falling stack is not a stationary support. The rock border is
        // part of the native lattice, so the bottom row also lands correctly.
        for (auto& t : transport_) {
            for (const int i : t.arrivals) {
                auto& p = parcels_[i];
                if (!p.kinetic || g.c[i] != SABLE) continue;
                int below = i + g.ligne;
                while (g.c[below] == SABLE) below += g.ligne;
                if (g.c[below] != ROCHE) continue;
                const auto before = p.sensible;
                const auto dissipated = p.kinetic;
                if constexpr (VectorTransfers) {
                    Energy{{dissipated, -dissipated}}.addTo(p);
                } else {
                    p.sensible += dissipated;
                    p.kinetic = 0;
                }
                t.kinetic -= dissipated;
                t.thermal += p.sensible - before;
                changed(i);
            }
            t.arrivals.clear();
        }
    }

    std::int64_t kineticEnergy(int i) const { return parcels_[i].kinetic; }

    std::int64_t mechanicalWork() const {
        std::int64_t work = 0;
        for (const auto& t : transport_) work += t.carrier + t.external;
        return work;
    }

    SbxEnergieTransport transportEnergy() const {
        Transport sum;
        for (const auto& t : transport_) {
            sum.potential += t.potential; sum.kinetic += t.kinetic;
            sum.thermal += t.thermal; sum.carrier += t.carrier; sum.external += t.external;
        }
        return {double(sum.potential), double(sum.kinetic), double(sum.thermal),
                double(sum.carrier), double(sum.external)};
    }

    SbxEnergieMouillage energy() const {
        if (!absorption_) return {};
        Changes sum{};
        for (const auto& c : changes_) {
            sum.potential += c.potential;
            sum.surface += c.surface;
            sum.thermal += c.thermal;
        }
        return {double(sum.potential), 0.0, double(sum.surface), double(sum.thermal)};
    }

    // Capillary contact with a supporting grain can hold a slope. A grain
    // with an empty space below still falls. The middle of the saturation
    // range binds most strongly; at saturation a bridge holds less readily.
    static int bridgeStrength(int amount) { return std::min(2 * amount, 3 * Capacity / 2 - amount); }
    int cohesion(int k) const { return active() ? bridgeStrength(parcels_[k].amount) : 0; }

    unsigned bonds(int k, int stride, unsigned materials, unsigned draw) const {
        unsigned bonds = 0;
        for (int x = 0; x < 2; ++x) {
            if (((materials >> (2 * x)) & 0x33u) != (SABLE | SABLE << 4)) continue;
            const int amount = std::max(parcels_[k + x].amount, parcels_[k + stride + x].amount);
            if (int(draw) < bridgeStrength(amount)) bonds |= 1u << x;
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

    void permute(int k, int stride, unsigned permutation, unsigned materials, int region) {
        if (!active()) return;
        const int cells[]{k, k+1, k+stride, k+stride+1};
        for (int d = 0; d < 4; ++d) {
            const int src = (permutation >> (2*d)) & 3;
            if (((materials >> (2*src)) & 3u) == SABLE && src != d)
                moveBound(cells[src], cells[d], d/2 - src/2, false, region);
        }
        permuteParcels(parcels_, k, stride, permutation);
    }
    void swap(int a, int b) { if (active()) std::swap(parcels_[a], parcels_[b]); }
    void imposedSwap(int a, int b, int materialA, int materialB, int stride) {
        if (!active()) return;
        const int down = b/stride - a/stride;
        if (materialA == SABLE) moveBound(a, b, down, true, 0);
        if (materialB == SABLE) moveBound(b, a, -down, true, 0);
        swap(a, b);
    }

    void lowerJet(int water, int destination, int top, int stride) {
        if (!active()) return;
        for (int k = water - stride; k >= top; k -= stride) moveBound(k, k+stride, 1, false, 0);
        lowerJetParcels(parcels_, water, destination, top, stride);
    }

    int quantityAt(int material, int k) const {
        if (material != EAU && material != SABLE) return 0;
        return active() ? int(parcels_[k].amount) : (material == EAU ? Full : 0);
    }

    std::uint8_t saturation(int material, int k) const {
        return active() && material == SABLE ? std::uint8_t(parcels_[k].amount * 255 / Capacity) : 0;
    }

    std::int64_t sensibleHeat(int k) const { return parcels_[k].sensible; }

    std::int16_t temperature(int material, int k, std::int16_t native, double extraHeat = 0.) const {
        const int n = active() ? parcels_[k].amount : 0;
        if (!n && (material != SABLE || extraHeat == 0.)) return native;
        // The skeleton and retained water carry separate heat. Only the
        // displayed mixture temperature is rounded and limited to the ABI.
        const int skeleton = material == SABLE ? Full : 0;
        const auto heat = double(n ? sensibleHeat(k) : 0) + skeleton * int(native) + extraHeat;
        return std::int16_t(std::clamp(heat / (skeleton + n), double(std::numeric_limits<std::int16_t>::min()),
                                                              double(std::numeric_limits<std::int16_t>::max())));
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

using WetSand = WetSandModel<false>;

} // namespace sbx::blocks
