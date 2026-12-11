#pragma once

#include "wet_sand.hpp"

#include <algorithm>
#include <cmath>
#include <vector>

namespace sbx::blocks {

// A lattice grain cannot shrink. Under a foot it pushes a short chain of
// adjacent grains outwards. Each lifted grain travels one row in the short berm outside the sole.
// Hardening and frictional heat stay with the sand that carried the load.
class SandLoads {
    struct Grain {
        double heat = 0;
        unsigned char packing = 0;
    };
    struct Exit {
        int last = 0, destination = 0, direction = 0, distance = 0, rise = 0;
    };
    enum { Reach = 8, MaxPacking = 4, DryMass = 128, Gravity = 4, DryWeight = Gravity * DryMass };
    std::vector<Grain> grains_;
    SbxEnergieAppui energy_{};
    using Work = StateVector<SbxEnergieAppui, &SbxEnergieAppui::external_work,
                             &SbxEnergieAppui::potential, &SbxEnergieAppui::thermal>;

    static bool fluid(int material) { return material == AIR || material == EAU; }

    static Exit outlet(const grille& g, int x, const SbxAppuiSable& foot, int direction) {
        const int start = (foot.y + 1) * g.ligne + x + 1;
        Exit best{};
        for (int d = 1; d <= Reach; ++d) {
            const int nx = x + d * direction, k = start + d * direction;
            if (nx < 0 || nx >= g.w) break;
            const bool outside = nx < foot.x0 || nx >= foot.x1;
            if (fluid(g.c[k])) {
                // Leave the displaced grain on the adjoining bed or ledge.
                if (outside && !fluid(g.c[k + g.ligne])) return {k - direction, k, direction, d, 0};
                break;
            }
            if (g.c[k] != SABLE) break;
            if (!outside) continue;
            for (int rise = 1; rise <= MaxPacking && rise <= foot.y; ++rise) {
                const int above = k - rise * g.ligne;
                if (fluid(g.c[above])) {
                    if (!best.distance || 2 * rise + d < 2 * best.rise + best.distance)
                        best = {k, above, direction, d, rise};
                    break;
                }
                if (g.c[above] != SABLE) break;
            }
        }
        return best;
    }

    template<bool VectorTransfers, class Changed, class Swap, class Heat, class MakeRoom>
    void indent(grille& g, std::uint32_t* state, WetSandModel<VectorTransfers>& water, int x, const SbxAppuiSable& foot,
                const Changed& changed, const Swap& move, const Heat& heat, const MakeRoom& makeRoom) {
        const int k = (foot.y + 1) * g.ligne + x + 1;
        const int bearing = g.c[k + g.ligne] == SABLE ? k + g.ligne : k;
        const int packing = std::max(grains_[k].packing, grains_[bearing].packing);
        if (packing >= MaxPacking) return;
        const int left = x - foot.x0, right = foot.x1 - 1 - x;
        int preferred = foot.sens;
        if (!preferred) {
            const bool nearerLeft = left < right || (left == right && (x + foot.y) % 2);
            preferred = nearerLeft ? -1 : 1;
        }
        // Pressure is the weight of an h-row column per support pixel.
        // One displaced surface pixel lets the support settle by one row.
        const double work = double(foot.pression) * g.h * DryWeight;
        for (int direction : {preferred, -preferred}) {
            const Exit exit = outlet(g, x, foot, direction);
            if (!exit.distance) continue;
            const int displaced = water.quantityAt(g.c[exit.destination], exit.destination);
            int potential = 0;
            for (int i = 0; i < exit.rise; ++i) {
                const int grain = exit.last - i * g.ligne;
                potential += Gravity * (DryMass + water.quantityAt(SABLE, grain) - displaced);
            }
            // Coulomb-like yield increases with packing and the number of
            // contacts sheared. Capillary bridges add resistance when wet.
            const int friction = 64 * (1 + packing + exit.distance + exit.rise) + water.cohesion(k) * 4;
            if (work < potential + friction) continue;
            // The grain chain is still impermeable here. Reserve the gas
            // outlet before doing work or changing a grain's packing.
            if (!makeRoom(exit.destination)) continue;

            // Store the irreversible work on the bearing skeleton. If it is
            // the bottom grain, it carries that heat when it enters the berm.
            Grain& support = grains_[bearing];
            const double before = support.heat;
            support.packing = static_cast<unsigned char>(packing + 1);
            support.heat += work - potential;
            heat(bearing, before, support.heat);
            if constexpr (VectorTransfers) {
                Work{{work, double(potential), support.heat - before}}.addTo(energy_);
            } else {
                energy_.thermal += support.heat - before;
                energy_.external_work += work;
                energy_.potential += potential;
            }

            // Pull the vacancy back towards the foot, swapping neighbours at
            // each face. Water in the receiving cell follows the reverse path.
            int vacancy = exit.destination;
            const auto fill = [&](int from) {
                move(from, vacancy);
                std::swap(g.c[from], g.c[vacancy]);
                if (state) std::swap(state[from], state[vacancy]);
                water.imposedSwap(from, vacancy, g.c[vacancy], g.c[from], g.ligne);
                std::swap(grains_[from], grains_[vacancy]);
                changed(vacancy);
                vacancy = from;
            };
            for (int i = 0; i < exit.rise; ++i) fill(vacancy + g.ligne);
            while (vacancy != k) fill(vacancy - exit.direction);
            changed(k);
            return;
        }
    }

public:
    void initialize(const grille& g, const SbxScene& s) {
        if (s.interactions & SBX_EMPREINTES) grains_.resize(std::size_t(g.ligne) * g.hp);
    }

    bool active() const { return !grains_.empty(); }
    const SbxEnergieAppui& energy() const { return energy_; }
    double grainHeat(int k) const { return active() ? grains_[k].heat : 0.; }

    template<bool VectorTransfers, class Body, class Changed, class Swap, class Heat, class MakeRoom>
    int apply(grille& g, std::uint32_t* state, WetSandModel<VectorTransfers>& water, const SbxAppuiSable* feet, int count,
              const Body& occupied, const Changed& changed, const Swap& move, const Heat& heat, const MakeRoom& makeRoom) {
        if (!active() || !feet) return 0;
        int accepted = 0;
        for (int i = 0; i < count; ++i) {
            const auto& foot = feet[i];
            if (foot.x0 < 0 || foot.x1 > g.w || foot.x0 >= foot.x1 || foot.y < 0 || foot.y >= g.h ||
                foot.sens < -1 || foot.sens > 1 || !std::isfinite(foot.pression) || foot.pression <= 0) continue;
            bool supported = false;
            for (int x = foot.x0; x < foot.x1; ++x) {
                const int k = (foot.y + 1) * g.ligne + x + 1;
                if (g.c[k] != SABLE) continue;
                if (foot.y && !fluid(g.c[k - g.ligne]) && !occupied(x, foot.y - 1)) continue;
                // A free-falling stack is not a bearing bed. The native rock
                // border also supports sand on the last row of the world.
                int bottom = k + g.ligne;
                while (g.c[bottom] == SABLE) bottom += g.ligne;
                if (g.c[bottom] != ROCHE) continue;
                supported = true;
                indent(g, state, water, x, foot, changed, move, heat, makeRoom);
            }
            accepted += supported;
        }
        return accepted;
    }

    template<bool VectorTransfers, class Body, class Changed>
    int apply(grille& g, std::uint32_t* state, WetSandModel<VectorTransfers>& water, const SbxAppuiSable* feet, int count,
              const Body& occupied, const Changed& changed) {
        return apply(g, state, water, feet, count, occupied, changed,
                     [](int, int) {}, [](int, double, double) {}, [](int) { return true; });
    }

    void permute(int k, int stride, unsigned permutation) {
        if (active()) permuteParcels(grains_, k, stride, permutation);
    }
    void swap(int a, int b) { if (active()) std::swap(grains_[a], grains_[b]); }
    void lowerJet(int water, int destination, int top, int stride) {
        if (active()) lowerJetParcels(grains_, water, destination, top, stride);
    }
};
}
