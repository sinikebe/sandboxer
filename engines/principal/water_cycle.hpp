#pragma once

#include "blocks/wet_sand.hpp"
#include "climate_tiles.hpp"
#include "volumes.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <limits>
#include <utility>
#include <vector>

namespace sbx::principal {

// One resolved gas volume is one AIR pixel. Liquid in contact with a wall
// sits on the air side of the face, so films on opposite sides never meet.
class WaterCycle {
    using I = std::int64_t;
    using WetSand = blocks::WetSand;
    enum { Full = WetSand::Full, Pores = WetSand::Capacity, G = WetSand::Gravity,
           Latent = 480, DryAir = 64, RainSize = 4, Period = 4, AbsoluteZero = -2732 };
    struct Cell {
        I heat = 0, kinetic = 0;
        I dry = 0, vapor = 0, drops = 0, film = 0;
        int skeleton = 0, filmFace = 0; // offset of the wetted face in the lattice
        I mobile() const { return dry + vapor + drops + film; }
        I water() const { return vapor + drops + film; }
    };
    struct Packet {
        I dry = 0, vapor = 0, drops = 0, film = 0;
        I water() const { return vapor + drops + film; }
        I mass() const { return dry + water(); }
    };
    enum class Motion { Passive, Imposed, Falling };
    enum class Source { Vapor, Drops, Film };
    grille& g_;
    WetSand& liquid_;
    std::vector<Cell> cells_;
    ClimateTiles tiles_;
    sbx_cycle_budget events_{};
    int zoneSide_ = 0;
    bool open_ = false;
    int outsideT_ = 0, outsideVapor_ = 0;
    // Scratch touched only by occupancy. The proposal and its gas routes are
    // validated before the host's volume or any parcel changes.
    std::vector<signed char> preview_;
    std::vector<int> touched_, queue_;
    std::vector<std::pair<int, int>> ventRoutes_;
    std::vector<std::pair<int, int>> waterSearch_;
    std::vector<unsigned> seen_;
    unsigned visit_ = 0;
    std::vector<std::uint8_t> savedOutlet_;
    std::vector<int> savedOutlets_;
    int alternativeOutlet_ = -1;
    enum { Bubble = 4, Outside = -2 }; // displaced liquid interface; open top reservoir
    std::vector<int> pressedBubbles_;
    struct PhaseFlux {
        I evaporated_free = 0, evaporated_retained = 0, evaporated_drops = 0;
        I condensed = 0, dew = 0, rain_deposited = 0;
        void addTo(sbx_cycle_budget& budget) const {
            budget.evaporated_free += evaporated_free;
            budget.evaporated_retained += evaporated_retained;
            budget.evaporated_drops += evaporated_drops;
            budget.condensed += condensed;
            budget.dew += dew;
            budget.rain_deposited += rain_deposited;
        }
    };
    struct RowGroup {
        PhaseFlux phase;
        std::vector<int> changed, pressed;
    };
    std::vector<RowGroup> rowGroups_;

    static int temperatureWord(I value) {
        return int(std::clamp<I>(value, INT16_MIN, INT16_MAX));
    }
    static std::uint32_t quantityWord(I q) {
        return std::uint32_t(std::min<I>(q, UINT32_MAX));
    }
    // Equilibrium vapor quanta in a pixel of accessible gas, independent of
    // how many dry-air quanta compression has put there. Values at 10 °C
    // intervals approximate the increase of saturation with temperature.
    static int saturation(int t) {
        static constexpr auto table = [] {
            constexpr int curve[] = {1, 2, 3, 5, 9, 16, 28, 48, 80, 128, 198, 300};
            std::array<std::uint16_t, 1100> values{};
            for (int i = 0; i < int(values.size()); ++i) {
                const int band = i / 100;
                values[i] = curve[band] + ((curve[band + 1] - curve[band]) * (i % 100) + 50) / 100;
            }
            return values;
        }();
        if (t <= -300) return 1;
        if (t >= 800) return 300 + (t - 800);
        return table[t + 300];
    }
    int index(int x, int y) const { return (y + 1) * g_.ligne + x + 1; }
    I capacity(int k) const { return cells_[k].skeleton + cells_[k].mobile() + liquid_.amount(k); }
    I heat(int k) const { return cells_[k].heat + liquid_.sensibleHeat(k); }
    // For 0 <= n < 2^24 and 1 <= d <= 256, rounding 2^32/d upward
    // adds less than 1/d to n/d. Its integer part is therefore exact.
    static I quotient(I n, I d) {
        static constexpr auto reciprocal = [] {
            std::array<I, 257> values{};
            for (int i = 1; i < int(values.size()); ++i) values[i] = ((I(1) << 32) + i - 1) / i;
            return values;
        }();
        if (std::uint64_t(n) < (1u << 24) && std::uint64_t(d) <= 256) return (n * reciprocal[d]) >> 32;
        return n / d;
    }
    int temperature(int k) const {
        const I cap = capacity(k);
        return cap ? temperatureWord(quotient(heat(k), cap)) : 0;
    }
    static I conductionTemperature(I sensible, I cap) {
        return quotient(sensible - AbsoluteZero * cap, cap);
    }
    static int liquidEquilibrium(int material, int amount, int equilibrium) {
        return material == SABLE ? equilibrium * (Pores + amount) / (2 * Pores) : equilibrium;
    }
    static I share(I total, I amount, I all) {
        if (!amount) return 0;
        if (amount == all) return total;
        if (total >= INT32_MIN && total <= INT32_MAX && amount <= INT32_MAX)
            return quotient(total * amount, all);
        // The last quantum takes the residual. Split off the integer part so
        // a large enthalpy times a small transported amount cannot overflow.
        return (total / all) * amount + ((total % all) * amount) / all;
    }
    // A cold or densely compressed zone can exceed 32-bit intermediates.
    // The usual case takes one multiply/divide. The slow path computes the
    // same rational share bit by bit without a wider compiler-specific type.
    static I zoneShare(I total, I amount, I all) {
        if (!amount || !total) return 0;
        if (amount == all) return total;
        if (total >= INT32_MIN && total <= INT32_MAX && amount <= INT32_MAX) return total * amount / all;
        const I quotient = total / all, residue = std::abs(total % all);
        I part = 0;
        if (residue <= INT64_MAX / amount) part = residue * amount / all;
        else {
            I rem = 0;
            for (std::uint64_t bit = std::uint64_t(1) << 62; bit; bit >>= 1) {
                part *= 2;
                if (rem >= all - rem) { rem -= all - rem; ++part; }
                else rem += rem;
                if ((std::uint64_t(amount) & bit) == 0) continue;
                if (rem >= all - residue) { rem -= all - residue; ++part; }
                else rem += residue;
            }
        }
        return quotient * amount + (total < 0 ? -part : part);
    }

    void addHeat(int k, I q) {
        const int liquid = liquid_.amount(k);
        if (!liquid) { cells_[k].heat += q; return; }
        const I cap = capacity(k);
        I inWater = share(q, liquid, cap);
        if (q < 0 && cap > liquid) {
            // The skeleton and its mobile pore water can have different
            // temperatures. Neither can lend heat below absolute zero.
            const I waterReserve = liquid_.sensibleHeat(k) - I(AbsoluteZero) * liquid;
            const I otherReserve = cells_[k].heat - AbsoluteZero * (cap - liquid);
            inWater = -std::clamp<I>(-inWater, std::max<I>(0, -q - otherReserve), waterReserve);
        }
        if (inWater) liquid_.addHeat(k, inWater);
        cells_[k].heat += q - inWater;
    }
    I available(int k) const { return std::max<I>(0, heat(k) - AbsoluteZero * capacity(k)); }
    static int surface(int q) { return (Pores - q) * (Pores - q); }
    I height(int k) const { return I(G) * (g_.h - k / g_.ligne); }
    I movedPotential(int from, int to, I water) const {
        return I(G) * (from / g_.ligne - to / g_.ligne) * water;
    }

    // Sensible heat and falling kinetic energy are carried with the packet.
    // Passive gas transport pays the water's gain in height from local heat.
    // A falling drop stores up to G per quantum kinetically; drag dissipates
    // the rest locally. A body can instead do prescribed mechanical work.
    bool move(int from, int to, const Packet& p, int rowsUp, Motion mode = Motion::Passive) {
        const I mass = p.mass();
        if (!mass) return true;
        auto& a = cells_[from];
        auto& b = cells_[to];
        const I sensible = share(a.heat, mass, a.mobile());
        const I kin = share(a.kinetic, p.drops, a.drops);
        const I du = I(G) * rowsUp * p.water();
        I fromHeat = 0;
        if (mode == Motion::Passive && du > 0) {
            // First use the sensible reserve arriving with the packet and
            // that of the receiving gas. The donor can supply the rest.
            const I carried = sensible - AbsoluteZero * mass;
            fromHeat = std::max<I>(0, du - carried - available(to));
            if (fromHeat > available(from) - carried) return false;
        }
        if (p.film && !b.film) b.filmFace = a.filmFace;
        a.heat -= sensible; a.kinetic -= kin;
        a.dry -= p.dry; a.vapor -= p.vapor; a.drops -= p.drops; a.film -= p.film;
        b.heat += sensible; b.kinetic += kin;
        b.dry += p.dry; b.vapor += p.vapor; b.drops += p.drops; b.film += p.film;
        if (mode == Motion::Imposed) {
            events_.external_work += du;
        } else if (mode == Motion::Falling) {
            const I stored = std::min(-du / 2, std::max<I>(0, G * b.drops - b.kinetic));
            b.kinetic += stored;
            b.heat += -du - stored;
        } else {
            a.heat -= fromHeat;
            b.heat += fromHeat - du;
        }
        return true;
    }

    I nativePotential(int k, int rowsDown) const {
        if (!rowsDown) return 0;
        // Retained water has its own native free-fall/impact ledger. Free
        // liquid and airborne/deposited water travel with their pixels.
        const I q = cells_[k].water() + (g_.c[k] == EAU ? liquid_.amount(k) : 0);
        return -I(G) * rowsDown * q;
    }
    bool canRise(int k, int rowsDown) const {
        return rowsDown >= 0 || nativePotential(k, rowsDown) <= available(k);
    }
    void nativeMove(int k, int rowsDown, bool imposed) {
        const I du = nativePotential(k, rowsDown);
        if (!du) return;
        if (imposed) events_.external_work += du;
        else addHeat(k, -du);
    }

    bool emptyInto(int k, int dest, Motion mode) {
        const auto& a = cells_[k];
        return move(k, dest, {a.dry, a.vapor, a.drops, a.film}, k / g_.ligne - dest / g_.ligne, mode);
    }

    bool exhaust(int k, const Packet& p, Motion mode) {
        auto& a = cells_[k];
        const I mass = p.mass(), h = share(a.heat, mass, a.mobile());
        const I ke = share(a.kinetic, p.drops, a.drops);
        const I dz = I(G) * (k / g_.ligne - 1) * p.water();
        if (mode != Motion::Imposed && dz > h - AbsoluteZero * mass) return false;
        const I work = mode == Motion::Imposed ? dz : 0;
        events_.external_work += work;
        events_.boundary_air_out += p.dry; events_.boundary_water_out += p.water();
        events_.boundary_energy_out += h - AbsoluteZero * mass + ke + Latent * p.vapor + height(k) * p.water() + work;
        a.dry -= p.dry; a.vapor -= p.vapor; a.drops -= p.drops; a.film -= p.film;
        a.heat -= h; a.kinetic -= ke;
        return true;
    }

    bool ventPacket(int k, const Packet& packet, Motion mode) {
        if (!packet.mass()) return true;
        const int L = g_.ligne;
        for (const int d : {1, -1, L, -L})
            if (g_.c[k + d] == AIR && move(k, k + d, packet, (d == -L) - (d == L), mode)) return true;
        return open_ && k / L == 1 && exhaust(k, packet, mode);
    }
    bool ventSpace(int k, Motion mode) {
        const auto& a = cells_[k];
        return ventPacket(k, {a.dry, a.vapor, a.drops, a.film}, mode);
    }

    // Compress the gas into its old connected pocket before moving a grain.
    // The vacant cell behind it only starts filling in a later gas pass.
    // Neighbors outside the block are stationary during this transaction.
    bool ventBlock(const int cells[4], const int after[4], int L) {
        constexpr int inside[4][4] = {{1,-1,2,-1}, {-1,0,3,-1}, {3,-1,-1,0}, {-1,2,-1,1}};
        const int offsets[] = {1, -1, L, -L};
        int outlet[4] = {-1, -1, -1, -1};
        I delivered[4]{};
        for (int i = 0; i < 4; ++i) {
            const int src = cells[i];
            if (g_.c[src] != AIR || after[i] == AIR || !cells_[src].mobile()) continue;
            int queue[4]{i}, end = 1, seen = 1 << i;
            for (int p = 0; p < end && outlet[i] < 0; ++p) {
                const int slot = queue[p];
                for (int d = 0; d < 4; ++d) {
                    const int j = inside[slot][d], dest = cells[slot] + offsets[d];
                    if (g_.c[dest] != AIR) continue;
                    if (j >= 0 && after[j] != AIR) {
                        if (!(seen & (1 << j))) { queue[end++] = j; seen |= 1 << j; }
                        continue;
                    }
                    // Multiple packets can reach the same pixel. Reserve
                    // its sensible heat only once before committing them.
                    const I gain = available(src) - movedPotential(src, dest, cells_[src].water());
                    if (gain < 0) {
                        I reserve = available(dest);
                        for (int n = 0; n < i; ++n) if (outlet[n] == dest) reserve += delivered[n];
                        if (reserve + gain < 0) continue;
                    }
                    outlet[i] = dest; delivered[i] = gain;
                    break;
                }
            }
            if (outlet[i] < 0 && open_) {
                for (int p = 0; p < end; ++p) if (cells[queue[p]] / L == 1 &&
                    I(G) * (src / L - 1) * cells_[src].water() <= available(src)) outlet[i] = Outside;
            }
            if (outlet[i] == -1) return false;
        }
        for (int i = 0; i < 4; ++i) {
            if (outlet[i] >= 0) emptyInto(cells[i], outlet[i], Motion::Passive);
            else if (outlet[i] == Outside) {
                const auto& a = cells_[cells[i]];
                exhaust(cells[i], {a.dry, a.vapor, a.drops, a.film}, Motion::Passive);
            }
        }
        return true;
    }

    void beginSearch() {
        if (++visit_ == 0) { std::fill(seen_.begin(), seen_.end(), 0); ++visit_; }
    }

    template<class After>
    std::pair<int,int> pushLiquidInterface(const After& after, bool body = true) {
        // A body can press a trapped bubble against mobile water. The gas
        // displaces the contacting water pixel, whose liquid goes to a free
        // surface of the same four-connected basin. Rock, grains and the
        // initial and proposed body interiors transmit no such displacement.
        if (seen_.empty()) seen_.resize(cells_.size());
        beginSearch();
        waterSearch_.clear();
        const int L = g_.ligne;
        const int offsets[] = {-L, 1, -1, L};
        const auto water = [&](int k) { return g_.c[k] == EAU && after(k) == EAU; };
        for (const int gas : queue_) for (const int d : offsets) {
            const int j = gas + d;
            if (water(j) && seen_[j] != visit_) {
                seen_[j] = visit_; waterSearch_.emplace_back(j, j);
            }
        }
        for (std::size_t p = 0; p < waterSearch_.size(); ++p) {
            const auto [current, origin] = waterSearch_[p];
            for (const int d : offsets) {
                const int j = current + d;
                if (seen_[j] == visit_) continue;
                seen_[j] = visit_;
                if (water(j)) { waterSearch_.emplace_back(j, origin); continue; }
                if (after(j) != AIR || (body && (preview_[j] == Bubble || (!savedOutlet_.empty() && savedOutlet_[j])))) continue;
                if (g_.c[j] != AIR || !cells_[j].mobile() || (open_ && j / L == 1)) return {origin, j};
                // This other free surface must itself be able to release its
                // gas. Prefer a communicating headspace over a second bubble.
                for (const int f : offsets) {
                    if (g_.c[j + f] == AIR && after(j + f) == AIR) return {origin, j};
                }
            }
        }
        return {-1, -1};
    }

    // A proposed body can cover every pixel of an old gas pocket. Reserving
    // different destinations for the displaced grains cannot vent that pocket
    // if its entire boundary is solid or covered by the body as well. Any
    // uncovered old water is a possible relief interface; the full solver
    // determines whether that water can actually reach a free surface.
    template<class GridIndex>
    bool sealsGasPocket(const std::vector<int>& entries, const GridIndex& at) {
        beginSearch();
        const int stride = g_.ligne;
        for (const int p : entries) {
            const int start = at(p);
            if (g_.c[start] != AIR || !cells_[start].mobile() || seen_[start] == visit_) continue;
            bool hasOutlet = false;
            queue_.assign(1, start);
            seen_[start] = visit_;
            for (std::size_t next = 0; next < queue_.size(); ++next) {
                const int k = queue_[next];
                if (open_ && k / stride == 1) hasOutlet = true;
                for (const int d : {1, -1, stride, -stride}) {
                    const int j = k + d;
                    if (g_.c[j] != AIR && g_.c[j] != EAU) continue;
                    // Among old gas and water pixels, only a new body entry
                    // can become rock in the preview, for every material plan.
                    if (preview_[j] != ROCHE) hasOutlet = true;
                    else if (g_.c[j] == AIR && seen_[j] != visit_) {
                        seen_[j] = visit_;
                        queue_.push_back(j);
                    }
                }
            }
            if (!hasOutlet) return true;
        }
        return false;
    }

    // Stochastic rounding only of an odd *spatial flux*. Equal states
    // exchange nothing. A single quantum can diffuse through a long narrow
    // connection instead of being stranded by integer division.
    static I mixingAmount(I difference, unsigned draw) {
        return difference / 4 + ((draw & 3u) < unsigned(difference % 4));
    }
    void gasFace(int a, int b, unsigned draw, int rowsDown) {
        const I dryDifference = cells_[a].dry - cells_[b].dry;
        if (dryDifference) {
            const int src = dryDifference > 0 ? a : b, dst = src == a ? b : a;
            const auto& gas = cells_[src];
            const I n = mixingAmount(std::abs(dryDifference), draw);
            if (n) move(src, dst, {n, share(gas.vapor, n, gas.dry), share(gas.drops, n, gas.dry), 0},
                        src == a ? -rowsDown : rowsDown);
        }
        const I difference = cells_[a].vapor - cells_[b].vapor;
        if (difference) {
            const int src = difference > 0 ? a : b, dst = src == a ? b : a;
            const I n = mixingAmount(std::abs(difference), draw >> 2);
            if (n) move(src, dst, {0, n, 0, 0}, src == a ? -rowsDown : rowsDown);
        }
        // Two fine clouds occupying neighboring gas volumes occasionally
        // coalesce. A lone sub-threshold drop has no settling velocity.
        if (cells_[a].drops && cells_[b].drops && (draw & 15u) == 0) {
            const int src = cells_[a].drops < cells_[b].drops ? a : b, dst = src == a ? b : a;
            if (cells_[src].drops < RainSize)
                move(src, dst, {0, 0, cells_[src].drops, 0}, src == a ? -rowsDown : rowsDown);
        }
    }

    static I conductiveHeat(I ha, I ca, I hb, I cb) {
        if (!ca || !cb || (ca == cb && ha == hb)) return 0;
        // Divide on an absolute scale. Truncating a negative Celsius value
        // would round a donor only one energy unit above the floor UP by a
        // whole temperature tick and could withdraw more heat than it has.
        const I ta = conductionTemperature(ha, ca), tb = conductionTemperature(hb, cb);
        // Exchange below the equalization limit. A fractional remainder of
        // at most one displayed temperature unit is the conduction deadband.
        return (ta - tb) * std::min(ca, cb) / 16;
    }

    void face(int a, int b, unsigned draw, int rowsDown) {
        if (g_.c[a] == AIR && g_.c[b] == AIR) {
            gasFace(a, b, draw, rowsDown);
            // Films and drops live in the gas cell. Native liquid parcels
            // and solid skeletons belong to water, sand or rock pixels.
            auto& left = cells_[a];
            auto& right = cells_[b];
            const I q = conductiveHeat(left.heat, left.mobile(), right.heat, right.mobile());
            if (q) { left.heat -= q; right.heat += q; }
            return;
        }
        const I q = conductiveHeat(heat(a), capacity(a), heat(b), capacity(b));
        if (q) { addHeat(a, -q); addHeat(b, q); }
    }

    void evaporateSurface(int air, int src, int equilibrium, PhaseFlux& phase) {
        const I deficit = equilibrium - cells_[air].vapor;
        if (deficit <= 0) return;
        const bool pore = g_.c[src] == SABLE;
        const int initial = liquid_.amount(src);
        const int rate = pore ? (initial <= Pores / 2 ? 1 : 2) : 4;
        int q = int(std::min<I>({initial, rate, (deficit + 3) / 4}));
        I cost = 0;
        const I supply = available(src) + available(air);
        while (q) {
            const int ds = pore ? surface(initial - q) - surface(initial) : 0;
            cost = q * Latent + ds + movedPotential(src, air, q);
            if (cost <= supply) break;
            --q;
        }
        if (!q) return;
        const I h = liquid_.withdraw(src, q);
        cells_[air].vapor += q;
        cells_[air].heat += h;
        // A disappearing free cell has no residual heat capacity. Its last
        // quantum and the contacting air can together pay for vaporization.
        const I fromSource = std::min(cost, available(src));
        addHeat(src, -fromSource);
        addHeat(air, fromSource - cost);
        if (pore) phase.evaporated_retained += q;
        else phase.evaporated_free += q;
    }

    // Film occupies the gas side of the contacted face. Pore uptake and
    // filling a native partial water pixel transfer a share to its center.
    void deposit(int air, int target, I q, Source source, PhaseFlux& phase) {
        if (!q) return;
        auto& a = cells_[air];
        const I sensible = share(a.heat, q, a.mobile());
        a.heat -= sensible;
        I released = 0;
        if (source == Source::Vapor) {
            a.vapor -= q;
            phase.condensed += q;
            phase.dew += q;
            released = q * Latent;
        } else if (source == Source::Drops) {
            released = share(a.kinetic, q, a.drops);
            a.kinetic -= released;
            a.drops -= q;
            phase.rain_deposited += q;
        } else {
            a.film -= q;
        }
        const int mat = g_.c[target], initial = liquid_.amount(target);
        int space = 0;
        if (mat == EAU) space = Full - initial;
        if (mat == SABLE && liquid_.absorption()) space = std::min<int>(WetSand::Intake, Pores - initial);
        const int into = int(std::min<I>(q, space));
        const I h = share(sensible, into, q);
        if (into) {
            const int ds = mat == SABLE ? surface(initial + into) - surface(initial) : 0;
            liquid_.receive(target, into, h - ds - movedPotential(air, target, into));
        }
        if (q > into && (!a.film || source == Source::Film)) a.filmFace = target - air;
        a.film += q - into;
        a.heat += sensible - h;
        if (released) addHeat(capacity(target) ? target : air, released);
    }

    void cloud(int k, PhaseFlux& phase) {
        auto& a = cells_[k];
        if (!(a.vapor || a.drops)) return;
        const I mass = a.mobile();
        const int eq = saturation(temperatureWord(quotient(a.heat, mass)));
        if (a.vapor > eq) {
            const I q = std::min<I>(8, (a.vapor - eq + 1) / 2);
            a.vapor -= q; a.drops += q; a.heat += q * Latent;
            phase.condensed += q;
        } else if (a.vapor < eq && a.drops) {
            const I reserve = std::max<I>(0, a.heat - AbsoluteZero * mass);
            const I limit = std::min<I>({eq - a.vapor, 1 + (eq - a.vapor) / 16, reserve / Latent});
            const I fromDrops = std::min(limit, a.drops);
            const I ke = share(a.kinetic, fromDrops, a.drops);
            a.kinetic -= ke; a.drops -= fromDrops;
            a.vapor += fromDrops;
            a.heat += ke - Latent * fromDrops;
            phase.evaporated_drops += fromDrops;
        }
        if (a.drops < RainSize && a.kinetic) {
            a.heat += a.kinetic;
            a.kinetic = 0;
        }
    }

    int filmSurface(int k) const {
        const auto& a = cells_[k];
        if (!a.film) return -1;
        const auto contact = [&](int j) { return g_.c[j] != AIR && capacity(j); };
        if (a.filmFace && contact(k + a.filmFace)) return k + a.filmFace;
        for (const int d : {g_.ligne, 1, -1, -g_.ligne})
            if (contact(k + d)) return k + d;
        return k; // unsupported runoff travels at its local liquid/gas temperature
    }

    void evaporateFilm(int air, int support, int eq, PhaseFlux& phase) {
        auto& a = cells_[air];
        if (a.vapor >= eq) return;
        const I supply = available(air) + (support == air ? 0 : available(support));
        const I q = std::min<I>({a.film, (eq - a.vapor + 3) / 4, 4, supply / Latent});
        if (!q) return;
        a.film -= q; a.vapor += q;
        const I wallHeat = support == air ? 0 : std::min<I>(q * Latent, available(support));
        if (wallHeat) addHeat(support, -wallHeat);
        a.heat -= q * Latent - wallHeat;
        phase.evaporated_free += q;
    }

    template<class Changed>
    void interfaces(int air, int neighbor, int support, unsigned visit, PhaseFlux& phase, const Changed& changed) {
        const int mat = g_.c[neighbor];
        if (mat == AIR || !capacity(neighbor)) return;
        const int eq = saturation(temperature(neighbor));
        if (cells_[air].vapor > eq) {
            const I q = std::min<I>(4, (cells_[air].vapor - eq + 2) / 3);
            deposit(air, neighbor, q, Source::Vapor, phase);
            if (mat == SABLE || mat == EAU) changed(neighbor);
        } else if (neighbor == support && cells_[air].film) {
            evaporateFilm(air, neighbor, eq, phase);
        } else if (mat == EAU || (mat == SABLE && liquid_.amount(neighbor))) {
            const int before = liquid_.amount(neighbor);
            // Bound water has a lower equilibrium vapor pressure as the
            // accessible reservoir empties. The narrowing wet connection
            // supplies up to two quanta every two visits above half-full.
            // The final eight quanta leave singly every 4, 8 or 16 visits.
            if (mat == SABLE) {
                const unsigned period = before == 1 ? 16u : before <= Pores / 4 ? 8u : before <= Pores / 2 ? 4u : 2u;
                const unsigned offset = hash32(unsigned(neighbor) ^ (unsigned(air) * 2654435761u));
                if ((visit + offset) & (period - 1)) return;
            }
            const int eqLiquid = liquidEquilibrium(mat, before, eq);
            evaporateSurface(air, neighbor, eqLiquid, phase);
            if (before != liquid_.amount(neighbor)) {
                if (mat == EAU && !liquid_.amount(neighbor)) g_.c[neighbor] = AIR;
                changed(neighbor);
            }
        }
    }

    template<class Changed>
    void fallDrops(int k, PhaseFlux& phase, const Changed& changed) {
        auto& a = cells_[k];
        const int below = k + g_.ligne;
        if (g_.c[below] == AIR) move(k, below, {0, 0, a.drops, 0}, -1, Motion::Falling);
        else { deposit(k, below, a.drops, Source::Drops, phase); changed(k); }
    }

    template<class Changed>
    void runoff(int k, PhaseFlux& phase, const Changed& changed, bool falling) {
        auto& a = cells_[k];
        const int below = k + g_.ligne;
        if (falling) fallDrops(k, phase, changed);
        if (!a.film) return;
        if (g_.c[below] == AIR) {
            move(k, below, {0, 0, 0, a.film}, -1);
            return;
        }
        deposit(k, below, a.film, Source::Film, phase);
        if (!a.film) { changed(below); return; }
        // A coating below one full liquid pixel leaves the entire gas face
        // accessible. Only a full parcel may displace the gas of this site.
        if (a.film < Full) return;
        if (!ventPacket(k, {a.dry, a.vapor, a.drops, a.film - Full}, Motion::Passive)) return;
        liquid_.receive(k, Full, a.heat);
        a.film = 0; a.heat = 0;
        g_.c[k] = EAU;
        changed(k);
    }

    void boundary(int k, unsigned draw) {
        auto& a = cells_[k];
        const auto portion = [](I n, unsigned bits) { return n / 8 + ((bits & 7u) < unsigned(n % 8)); };
        const Packet out{portion(a.dry, draw), portion(a.vapor, draw >> 3), portion(a.drops, draw >> 6), 0};
        const I h = share(a.heat, out.mass(), a.mobile()), ke = share(a.kinetic, out.drops, a.drops);
        a.heat -= h; a.kinetic -= ke;
        a.dry -= out.dry; a.vapor -= out.vapor; a.drops -= out.drops;
        const I energyOut = h - AbsoluteZero * out.mass() + ke + Latent * out.vapor + height(k) * out.water();
        const I inDry = DryAir / 8, inVapor = portion(outsideVapor_, draw >> 9);
        a.dry += inDry; a.vapor += inVapor;
        a.heat += outsideT_ * (inDry + inVapor);
        const I energyIn = (outsideT_ - AbsoluteZero) * (inDry + inVapor) + (Latent + height(k)) * inVapor;
        events_.boundary_water_in += inVapor; events_.boundary_water_out += out.water();
        events_.boundary_air_in += inDry; events_.boundary_air_out += out.dry;
        events_.boundary_energy_in += energyIn; events_.boundary_energy_out += energyOut;
    }

    template<class Swap, class Changed>
    void shiftBubble(int gas, int water, int outlet, const Swap& swapWater, const Changed& changed) {
        // A rising bubble exchanges places with the water above it. If a
        // grain presses it down, the liquid displaced at its front comes
        // out at an accessible surface of that same basin.
        const I duGas = movedPotential(gas, water, cells_[gas].water());
        const I duLiquid = movedPotential(water, outlet, liquid_.amount(water));
        const I gasRest = available(gas) - duGas, liquidRest = available(water) - duLiquid;
        if (gasRest + liquidRest < 0) return;
        if (outlet != gas && !ventSpace(outlet, Motion::Passive)) return;
        // Downward motion of either parcel can finance the other's rise.
        // The signed transfer keeps each final sensible stock nonnegative.
        const I toGas = std::max<I>(0, -gasRest) - std::max<I>(0, -liquidRest);
        cells_[gas].heat += toGas - duGas;
        liquid_.addHeat(water, -toGas - duLiquid);
        // A pressed bubble can select an outlet on a distant free surface.
        wake(gas); wake(water); wake(outlet);
        cells_[water] = cells_[gas];
        cells_[gas] = {};
        swapWater(water, outlet);
        changed(water);
        if (outlet != gas) changed(outlet);
        changed(gas);
    }

    bool isolatedGas(int k) const {
        return g_.c[k] == AIR && cells_[k].mobile() &&
               g_.c[k-1] != AIR && g_.c[k+1] != AIR && g_.c[k-g_.ligne] != AIR && g_.c[k+g_.ligne] != AIR;
    }

    bool pressedBySand(int k) const {
        return g_.c[k-g_.ligne] == SABLE && (g_.c[k-1] == EAU || g_.c[k+1] == EAU || g_.c[k+g_.ligne] == EAU);
    }

    // Sufficient conditions for this visit to be a no-op for *every* draw,
    // in either row direction. Anything uncertain stays awake. Physical
    // transfers are always done by the original face/interface routines.
    bool mayChange(int k, bool openBoundary) const {
        const auto& a = cells_[k];
        const bool gas = g_.c[k] == AIR;
        if (gas && (openBoundary || a.drops || a.film || a.kinetic ||
                    (a.vapor && a.vapor > saturation(temperature(k))))) return true;
        const I cap = capacity(k), t = cap ? conductionTemperature(heat(k), cap) : 0;
        for (const int d : {1, -1, g_.ligne, -g_.ligne}) {
            const int j = k + d, mat = g_.c[j];
            if (gas && mat == AIR && (a.dry != cells_[j].dry || a.vapor != cells_[j].vapor)) return true;
            const I other = capacity(j);
            if (!other) continue;
            if (cap && t != conductionTemperature(heat(j), other)) return true;
            if (!gas || mat == AIR) continue;
            const int amount = liquid_.amount(j);
            if (a.vapor || amount) {
                const int eq = saturation(temperature(j));
                if (a.vapor > eq) return true;
                const int liquidEq = liquidEquilibrium(mat, amount, eq);
                if (amount && a.vapor < liquidEq) return true;
            }
        }
        // A trapped gas pocket can move even at thermal and vapor equilibrium.
        return gas && isolatedGas(k) && (g_.c[k-g_.ligne] == EAU || pressedBySand(k));
    }

    bool quietTile(int x0, int y0, int x1, int y1) const {
        for (int y = y0; y < y1; ++y) {
            int k = index(x0, y);
            for (int x = x0; x < x1; ++x, ++k) if (mayChange(k, open_ && !y)) return false;
        }
        return true;
    }

    // Only the air and its suspended mist mix. A deposited film and a drop
    // already in flight stay at their native site with their sensible heat.
    bool mixRegion(const int* sites, int count, unsigned salt, PhaseFlux& phase,
                   std::vector<int>& rain) {
        I dry = 0, vapor = 0, mist = 0, sensible = 0, initialPotential = 0;
        const int baseRow = sites[0] / g_.ligne;
        struct Parcel { I fixedHeat, falling, dry, vapor, mist; int level; };
        std::array<Parcel, AirWindow::MaxSide * AirWindow::MaxSide> parcels;
        for (int i = 0; i < count; ++i) {
            const int k = sites[i];
            const Cell& a = cells_[k];
            Parcel& p = parcels[i];
            p.falling = a.kinetic ? a.drops : 0;
            const I fixed = a.film + p.falling;
            p.fixedHeat = fixed ? share(a.heat, fixed, a.mobile()) : 0;
            p.level = baseRow - k / g_.ligne;
            dry += a.dry;
            vapor += a.vapor;
            mist += a.drops - p.falling;
            sensible += a.heat - p.fixedHeat;
            initialPotential += I(G) * p.level * (a.vapor + a.drops - p.falling);
        }
        const I mass = dry + vapor + mist;
        if (!mass) return false;
        const I equilibrium = I(count) * saturation(temperatureWord(quotient(sensible, mass)));
        const I oldMist = mist;
        // A finite conversion rate lets the heat released by condensation
        // change the next equilibrium. Mist must survive a visit before rain.
        I condensed = 0;
        if (vapor > equilibrium) {
            condensed = std::min<I>(2 * count, (vapor - equilibrium + 3) / 4);
        } else if (vapor < equilibrium && mist) {
            condensed = -std::min<I>({mist, I(2 * count), (equilibrium - vapor + 3) / 4,
                                       (sensible - AbsoluteZero * mass) / Latent});
        }
        mist += condensed;
        vapor -= condensed;
        const bool mature = std::min(oldMist, mist) >= I(RainSize) * count;
        // Integer remainders are spread across the connected component.
        // Each split sums exactly to its input, including a one-quantum trace.
        struct Share {
            I base;
            int extra, cursor, count;
            I next() {
                cursor += extra;
                if (cursor < count) return base;
                cursor -= count;
                return base + 1;
            }
        };
        auto split = [&](I stock, unsigned offset) {
            return Share{stock / count, int(stock % count), int(offset % unsigned(count)), count};
        };
        auto mixDry = split(dry, salt), mixVapor = split(vapor, salt >> 8), mixMist = split(mist, salt >> 16);
        I finalPotential = 0;
        for (int i = 0; i < count; ++i) {
            auto& p = parcels[i];
            p.dry = mixDry.next(); p.vapor = mixVapor.next(); p.mist = mixMist.next();
            finalPotential += I(G) * p.level * (p.vapor + p.mist);
        }
        sensible += Latent * condensed + initialPotential - finalPotential;
        // A very cold parcel cannot finance mixing its water uphill.
        if (sensible < AbsoluteZero * mass) return false;
        const I t = sensible / mass;
        I remainder = sensible % mass, remainingMass = mass;
        bool changed = false;
        for (int i = 0; i < count; ++i) {
            const int k = sites[i];
            const auto& p = parcels[i];
            auto& a = cells_[k];
            const I localMass = p.dry + p.vapor + p.mist;
            const I tail = zoneShare(remainder, localMass, remainingMass);
            remainder -= tail; remainingMass -= localMass;
            const I heat = p.fixedHeat + t * localMass + tail, drops = p.falling + p.mist;
            changed |= a.heat != heat || a.drops != drops || a.vapor != p.vapor || a.dry != p.dry;
            // A falling drop collects the mist mixed into its own pixel.
            a.heat = heat; a.dry = p.dry; a.vapor = p.vapor; a.drops = drops;
            if (mature && !p.falling && p.mist >= RainSize && (hash32(salt ^ unsigned(k)) & 3u) == 0)
                rain.push_back(k);
        }
        if (condensed > 0) phase.condensed += condensed;
        else phase.evaporated_drops -= condensed;
        return changed;
    }

    struct ZoneResult {
        PhaseFlux phase;
        bool mixed = false;
        std::vector<int> rain;
    };
    std::vector<AirWindow> windows_;
    std::vector<ZoneResult> weather_;
    std::vector<int> emissions_;

    template<class Changed>
    void mixAtmosphere(unsigned step, unsigned salt, const Changed& changed) {
        tiles_.windows(step, zoneSide_, windows_);
        if (windows_.empty()) return;
        weather_.resize(windows_.size());
        const int jobs = int(windows_.size());
#ifdef _OPENMP
        const int workers = std::min(sbx_fils(), std::max(1, jobs * zoneSide_ * zoneSide_ / 8192));
        #pragma omp parallel for schedule(static) if(workers > 1) num_threads(workers)
#endif
        for (int j = 0; j < jobs; ++j) {
            auto& result = weather_[j];
            result.mixed = false;
            result.phase = {};
            result.rain.clear();
            windows_[j].components(g_.ligne, [&](int k) { return g_.c[k] == AIR; },
                [&](const int* sites, int n) {
                    result.mixed |= mixRegion(sites, n, hash32(salt ^ unsigned(sites[0])), result.phase, result.rain);
                });
        }
        emissions_.clear();
        for (int j = 0; j < jobs; ++j) {
            auto& result = weather_[j];
            if (result.mixed && !tiles_.allAwake()) {
                const auto& w = windows_[j];
                tiles_.wake(w.x0-2, w.y0-2, w.x1+1, w.y1+1);
            }
            emissions_.insert(emissions_.end(), result.rain.begin(), result.rain.end());
            result.phase.addTo(events_);
        }
        // Visiting the bottom first, including across windows, prevents a
        // newly arrived drop from being emitted a second time in one step.
        std::sort(emissions_.rbegin(), emissions_.rend());
        PhaseFlux rain;
        for (int k : emissions_) {
            wake(k);
            fallDrops(k, rain, changed);
        }
        rain.addTo(events_);
    }

    void evaporateRain(int k, PhaseFlux& phase) {
        auto& a = cells_[k];
        const I deficit = saturation(temperature(k)) - a.vapor;
        if (deficit <= 0) return;
        const I q = std::min<I>({a.drops, (deficit + 7) / 8, available(k) / Latent});
        if (!q) return;
        const I ke = share(a.kinetic, q, a.drops);
        a.kinetic -= ke; a.drops -= q; a.vapor += q;
        a.heat += ke - Latent * q;
        phase.evaporated_drops += q;
    }

    template<class Row, class Changed>
    void denseRows(int first, unsigned step, const Row& row, PhaseFlux& phase, const Changed& changed) {
        const auto serial = [&](int y) {
            row(0, g_.w, y, ((step / Period) + y) & 1, false, phase, pressedBubbles_, changed);
        };
#ifdef _OPENMP
        // The reservoir and its gross boundary ledger belong to the top row.
        if (open_ && first == 0) { serial(0); first += Period; }
        if (first >= g_.h) return;
        const int rows = 1 + (g_.h - 1 - first) / Period;
        constexpr int RowsPerGroup = 4;
        const int groups = (rows + RowsPerGroup - 1) / RowsPerGroup;
        const int workers = int(std::min<I>({sbx_fils(), groups, I(rows) * g_.w / 4096}));
        if (workers > 1) {
            // These rows read and write only y-1..y+1. Local bubble swaps stay
            // in that strip. Distant outlets are searched after all rows finish.
            static_assert(Period >= 3, "concurrent climate strips must be disjoint");
            rowGroups_.resize(groups);
            #pragma omp parallel for schedule(dynamic, 1) num_threads(workers)
            for (int group = 0; group < groups; ++group) {
                auto& result = rowGroups_[group];
                result.phase = {};
                result.changed.clear();
                result.pressed.clear();
                const int end = std::min(rows, (group + 1) * RowsPerGroup);
                for (int i = group * RowsPerGroup; i < end; ++i) {
                    const int y = first + i * Period;
                    row(0, g_.w, y, ((step / Period) + y) & 1, false, result.phase, result.pressed,
                        [&](int k) { result.changed.push_back(k); });
                }
            }
            for (const auto& result : rowGroups_) {
                result.phase.addTo(events_);
                for (int k : result.changed) changed(k);
                pressedBubbles_.insert(pressedBubbles_.end(), result.pressed.begin(), result.pressed.end());
            }
            return;
        }
#endif
        for (int y = first; y < g_.h; y += Period) serial(y);
    }

public:
    WaterCycle(grille& g, WetSand& water) : g_(g), liquid_(water) {}
    bool active() const { return !cells_.empty(); }

    int visitedTiles() const { return tiles_.visited(); }
    int totalTiles() const { return tiles_.total(); }

    // One visit writes at most one face away, and another visit can read the
    // changed face from one pixel further. Nonlocal liquid outlets wake both ends.
    void wake(int k) {
        if (tiles_.allAwake()) return;
        const int x = k % g_.ligne - 1, y = k / g_.ligne - 1;
        tiles_.wake(x-2, y-2, x+2, y+2);
    }
    void wakeBlock(int k) {
        if (tiles_.allAwake()) return;
        const int x = k % g_.ligne - 1, y = k / g_.ligne - 1;
        tiles_.wake(x-2, y-2, x+3, y+3);
    }

    static bool validSetup(const SbxScene& s) {
        if (!(s.interactions & SBX_CYCLE_EAU)) return true;
        if (s.cycle && s.cycle->open_top && s.cycle->ambient_temperature < AbsoluteZero) return false;
        const auto n = std::size_t(s.largeur) * s.hauteur;
        return !s.temperature || std::none_of(s.temperature, s.temperature + n,
                                              [](int t) { return t < AbsoluteZero; });
    }

    void initialize(const SbxScene& s, int zoneSide = 0) {
        zoneSide_ = zoneSide;
        if (!(s.interactions & SBX_CYCLE_EAU)) return;
        cells_.resize(std::size_t(g_.ligne) * g_.hp);
        tiles_.initialize(g_.w, g_.h);
        const auto* setup = s.cycle;
        open_ = setup && setup->open_top;
        if (open_) {
            outsideT_ = setup->ambient_temperature;
            outsideVapor_ = (saturation(outsideT_) * setup->ambient_humidity + 127) / 255;
        }
        for (int y = 0; y < g_.h; ++y) for (int x = 0; x < g_.w; ++x) {
            const int k = index(x, y), i = y * g_.w + x, t = s.temperature ? s.temperature[i] : 0;
            auto& a = cells_[k];
            if (g_.c[k] == AIR) {
                a.dry = DryAir;
                a.vapor = setup && setup->vapor ? setup->vapor[i] :
                    (saturation(t) * (s.humidite ? s.humidite[i] : 0) + 127) / 255;
                a.drops = setup && setup->condensate ? setup->condensate[i] : 0;
            }
            if (g_.c[k] == SABLE) a.skeleton = Full;
            if (g_.c[k] == ROCHE) a.skeleton = 2 * Full;
            a.heat = (a.mobile() + a.skeleton) * t;
        }
    }

    template<class Changed, class Swap>
    void step(unsigned step, unsigned salt, const Changed& changed, const Swap& swapWater) {
        if (zoneSide_) stepMode<true>(step, salt, changed, swapWater);
        else stepMode<false>(step, salt, changed, swapWater);
    }
private:
    template<bool Zonal, class Changed, class Swap>
    void stepMode(unsigned step, unsigned salt, const Changed& changed, const Swap& swapWater) {
        // A row's four faces, gravity and phase exchanges are visited every
        // four steps. Stagger the rows to bound the work of one native step.
        pressedBubbles_.clear();
        const auto row = [&](int x0, int x1, int y, bool backwards, bool frontier, PhaseFlux& phase,
                             std::vector<int>& pressed, const auto& notify) {
            const int dx = backwards ? -1 : 1;
            const int side = ClimateTiles::Side;
            const bool edgeRow = y % side < 2 || y % side >= side - 2;
            int x = backwards ? x1 - 1 : x0;
            int k = index(x, y);
            for (int n = x1 - x0; n > 0; --n, k += dx, x += dx) {
                if (frontier && (edgeRow || x % side < 2 || x % side >= side - 2) &&
                    mayChange(k, open_ && !y)) {
                    tiles_.wake(x-2, y-2, x+2, y+2);
                }
                const unsigned draw = hash32(salt ^ unsigned(k));
                if constexpr (Zonal) {
                    // Atmospheric faces belong to the zone solve. Solid
                    // conduction and material-air exchange stay at the pixel.
                    const bool gas = g_.c[k] == AIR;
                    if ((!gas || g_.c[k+dx] != AIR) && (backwards ? x > 0 : x + 1 < g_.w))
                        face(k, k + dx, draw, 0);
                    if ((!gas || g_.c[k+g_.ligne] != AIR) && y + 1 < g_.h)
                        face(k, k + g_.ligne, draw >> 8, 1);
                } else {
                    if (backwards ? x > 0 : x + 1 < g_.w) face(k, k + dx, draw, 0);
                    if (y + 1 < g_.h) face(k, k + g_.ligne, draw >> 8, 1);
                }
                if (g_.c[k] != AIR) continue;
                if (open_ && !y) boundary(k, draw);
                const bool openAir = g_.c[k-1] == AIR && g_.c[k+1] == AIR &&
                                     g_.c[k-g_.ligne] == AIR && g_.c[k+g_.ligne] == AIR;
                if (!openAir) {
                    const int support = filmSurface(k);
                    for (const int d : {g_.ligne, dx, -dx, -g_.ligne})
                        interfaces(k, k + d, support, step / Period, phase, notify);
                    if (support == k) evaporateFilm(k, k, saturation(temperature(k)), phase);
                } else if (cells_[k].film) {
                    evaporateFilm(k, k, saturation(temperature(k)), phase);
                }
                if constexpr (Zonal) {
                    if (cells_[k].kinetic) evaporateRain(k, phase);
                } else cloud(k, phase);
                const bool falling = Zonal ? cells_[k].kinetic > 0 : cells_[k].drops >= RainSize;
                if (falling || cells_[k].film) runoff(k, phase, notify, falling);
                if (openAir || !isolatedGas(k)) continue;
                const int above = k - g_.ligne;
                if (g_.c[above] == EAU) shiftBubble(k, above, k, swapWater, notify);
                else if (pressedBySand(k))
                    pressed.push_back(k);
            }
        };
        PhaseFlux phase;
        tiles_.visit(step, Period, [&](int x0, int y0, int x1, int y1) {
            return quietTile(x0, y0, x1, y1);
        }, [&](int x0, int x1, int y, bool backwards, bool frontier) {
            row(x0, x1, y, backwards, frontier, phase, pressedBubbles_, changed);
        }, [&](int first) {
            denseRows(first, step, row, phase, changed);
        });
        phase.addTo(events_);
        if constexpr (Zonal) mixAtmosphere(step, salt, changed);
        // Finish each search that starts, then rotate priority if a large
        // basin used the pass's exploration budget. Ordinary block
        // permutations never search a basin.
        int budget = std::max(1024, g_.w * g_.h / 32);
        const auto count = pressedBubbles_.size();
        for (std::size_t i = 0; i < count && budget > 0; ++i) {
            const int k = pressedBubbles_[(step / Period + i) % count];
            if (!isolatedGas(k) || g_.c[k - g_.ligne] != SABLE) continue;
            queue_.assign(1, k);
            const auto [water, outlet] = pushLiquidInterface([&](int j) { return int(g_.c[j]); }, false);
            budget -= 1 + int(waterSearch_.size());
            if (water >= 0) shiftBubble(k, water, outlet, swapWater, changed);
        }
    }

public:
    bool permute(int k, int stride, unsigned p) {
        const int indices[] = {k, k+1, k+stride, k+stride+1};
        int after[4];
        for (int dst = 0; dst < 4; ++dst) {
            const int src = int((p >> (2 * dst)) & 3u);
            after[dst] = g_.c[indices[src]];
            if (after[dst] != AIR && !canRise(indices[src], dst / 2 - src / 2)) return false;
        }
        if (!ventBlock(indices, after, stride)) return false;
        wakeBlock(k);
        for (int dst = 0; dst < 4; ++dst) {
            const int src = int((p >> (2 * dst)) & 3u);
            if (after[dst] != AIR) nativeMove(indices[src], dst / 2 - src / 2, false);
        }
        const Cell before[] = {cells_[k], cells_[k+1], cells_[k+stride], cells_[k+stride+1]};
        for (int dst = 0; dst < 4; ++dst) {
            if (after[dst] != AIR) cells_[indices[dst]] = before[(p >> (2 * dst)) & 3u];
            else if (g_.c[indices[dst]] != AIR) cells_[indices[dst]] = {};
        }
        return true;
    }
    void swap(int a, int b, bool imposed) {
        wake(a); wake(b);
        const int dy = b / g_.ligne - a / g_.ligne;
        nativeMove(a, dy, imposed); nativeMove(b, -dy, imposed);
        std::swap(cells_[a], cells_[b]);
    }
    bool ventLoad(int destination) {
        return g_.c[destination] != AIR || ventSpace(destination, Motion::Imposed);
    }
    bool waterSwap(int water, int air, bool imposed) {
        if (!imposed && !canRise(water, air / g_.ligne - water / g_.ligne)) return false;
        if (!ventSpace(air, imposed ? Motion::Imposed : Motion::Passive)) return false;
        swap(water, air, imposed);
        return true;
    }
    bool lowerJet(int water, int destination, int top) {
        const int L = g_.ligne;
        if (!canRise(water, destination / L - water / L) || !ventSpace(destination, Motion::Passive)) return false;
        nativeMove(water, destination / L - water / L, false);
        for (int k = water - L; k >= top; k -= L) nativeMove(k, 1, false);
        const int x = water % L - 1;
        tiles_.wake(x-2, top / L - 3, x+2, water / L + 1);
        wake(destination);
        blocks::lowerJetParcels(cells_, water, destination, top, L);
        return true;
    }

    template<class GridIndex>
    bool prepareBody(DeplacementVolume& body, const GridIndex& at, bool localRefusal) {
        if (!active()) return true;
        if (preview_.empty()) {
            preview_.assign(cells_.size(), -1);
            seen_.resize(cells_.size());
        }
        touched_.clear(); ventRoutes_.clear();
        const auto after = [&](int k) {
            if (preview_[k] == Bubble) return int(AIR);
            return preview_[k] < 0 ? int(g_.c[k]) : int(preview_[k]);
        };
        const auto set = [&](int k, int m) {
            if (preview_[k] < 0) touched_.push_back(k);
            preview_[k] = static_cast<signed char>(m);
        };
        for (const int p : body.volume.sorties) set(at(p), AIR);
        for (const auto& pair : body.mouvements) {
            const int a = at(pair.first), b = at(pair.second), ma = after(a);
            set(a, after(b)); set(b, ma);
        }
        for (const int p : body.volume.entrees) set(at(p), ROCHE);
        bool possible = true;
        for (std::size_t t = 0; t < touched_.size();) {
            const int k = touched_[t++];
            if (g_.c[k] != AIR || !cells_[k].mobile()) continue;
            if (after(k) == AIR) { ventRoutes_.emplace_back(k, k); continue; }
            beginSearch();
            queue_.assign(1, k); seen_[k] = visit_;
            int dest = -1;
            for (std::size_t i = 0; i < queue_.size() && dest < 0; ++i) {
                for (int d : {1, -1, -g_.ligne, g_.ligne}) {
                    const int j = queue_[i] + d;
                    // First compress within the *old* connected pocket. A
                    // piston still separates its two sides at this instant.
                    // Its trailing face opens to the gas after placement.
                    if (g_.c[j] != AIR && preview_[j] != Bubble) continue;
                    if (after(j) == AIR) { dest = j; break; }
                    if (seen_[j] != visit_) { seen_[j] = visit_; queue_.push_back(j); }
                }
            }
            if (dest < 0 && open_ && std::any_of(queue_.begin(), queue_.end(),
                [&](int j) { return j / g_.ligne == 1; })) {
                ventRoutes_.emplace_back(k, Outside);
                continue;
            }
            if (dest < 0) {
                // Water/sand projection may have selected an isolated gas
                // bubble as its liquid outlet. Keep one cell of this old
                // pocket and let that same native basin try another outlet.
                // A body covering the entire pocket remains inadmissible.
                for (const int j : queue_) if (after(j) == EAU || after(j) == SABLE) {
                    alternativeOutlet_ = j;
                    break;
                }
                if (alternativeOutlet_ < 0) {
                    const auto [interface, outlet] = pushLiquidInterface(after);
                    if (interface >= 0) {
                        const auto pixel = [&](int j) { return (j / g_.ligne - 1) * g_.w + j % g_.ligne - 1; };
                        body.mouvements.emplace_back(pixel(interface), pixel(outlet));
                        set(interface, Bubble); set(outlet, EAU);
                        ventRoutes_.clear();
                        t = 0; // the new liquid outlet must also evacuate its gas
                        continue;
                    }
                }
                possible = false;
                break;
            }
            ventRoutes_.emplace_back(k, dest);
        }
        // A failed attempt can propose reserving an alternate sand/water
        // outlet. Only then pay for a local proof, once per body proposal.
        if (localRefusal && alternativeOutlet_ >= 0 && savedOutlets_.empty() &&
            sealsGasPocket(body.volume.entrees, at))
            alternativeOutlet_ = -1;
        for (const int k : touched_) preview_[k] = -1;
        return possible;
    }
    void beginPlacement() {
        for (const int k : savedOutlets_) savedOutlet_[k] = 0;
        savedOutlets_.clear();
        alternativeOutlet_ = -1;
    }
    bool retryPlacement() {
        if (alternativeOutlet_ < 0) return false;
        if (savedOutlet_.empty()) savedOutlet_.resize(cells_.size());
        savedOutlet_[alternativeOutlet_] = 1;
        savedOutlets_.push_back(alternativeOutlet_);
        alternativeOutlet_ = -1;
        return true;
    }
    bool savedOutlet(int k) const { return savedOutlet_[k] != 0; }
    void evacuateBodyGas() {
        // Intermediate native swaps can touch an air pixel that remains air
        // in the final layout. Hold the gas through the complete placement.
        bodyGas_.clear();
        for (const auto& [from, dest] : ventRoutes_) {
            bodyGas_.push_back(cells_[from]);
            wake(from);
            if (dest != Outside) wake(dest);
            if (dest == Outside) {
                const auto& a = cells_[from];
                exhaust(from, {a.dry, a.vapor, a.drops, a.film}, Motion::Imposed);
                continue;
            }
            events_.external_work += movedPotential(from, dest, cells_[from].water());
            cells_[from] = {};
        }
    }
private:
    std::vector<int> pressureRoots_, pressureDonors_, pressureSpace_, pressureTileIds_;
    std::vector<std::uint8_t> pressureTiles_;
    int pressureVisits_ = 0;
    enum { GasTarget = DryAir + DryAir / 2, GasTrigger = 2 * DryAir };

    void markPressureArea(int source, int columns, int rows) {
        const int tx = (source % g_.ligne - 1) / ClimateTiles::Side;
        const int ty = (source / g_.ligne - 1) / ClimateTiles::Side;
        // A three-tile margin bounds the cost around a moving silhouette.
        constexpr int Margin = 3;
        for (int y = std::max(0, ty - Margin); y <= std::min(rows - 1, ty + Margin); ++y)
            for (int x = std::max(0, tx - Margin); x <= std::min(columns - 1, tx + Margin); ++x) {
                const int id = y * columns + x;
                if (!pressureTiles_[id]) { pressureTiles_[id] = 1; pressureTileIds_.push_back(id); }
            }
    }

    void distributePressure() {
        std::size_t next = 0;
        for (const int source : pressureDonors_) {
            auto& gas = cells_[source];
            const I dry = gas.dry, vapor = gas.vapor, mist = gas.kinetic ? 0 : gas.drops;
            I sent = 0, sentVapor = 0, sentMist = 0;
            while (next < pressureSpace_.size() && gas.dry > GasTarget) {
                const int dest = pressureSpace_[next];
                const I n = std::min<I>(gas.dry - GasTarget, GasTarget - cells_[dest].dry);
                const I v = zoneShare(vapor, sent + n, dry), m = zoneShare(mist, sent + n, dry);
                // The body's pressure supplies the vertical transport work.
                // A sealed piston cannot use the receivers on its far side.
                move(source, dest, {n, v - sentVapor, m - sentMist, 0},
                     source / g_.ligne - dest / g_.ligne, Motion::Imposed);
                sent += n; sentVapor = v; sentMist = m;
                wake(dest);
                if (cells_[dest].dry == GasTarget) ++next;
            }
        }
    }

    void spreadBodyGas() {
        // Share the search across all outlets of the accepted pose. Gas can
        // spread only through face-connected final AIR. Every such pixel in
        // the search area enters the queue at most once for this placement.
        pressureVisits_ = 0;
        pressureRoots_.clear();
        if (visit_ >= UINT32_MAX - 2) { std::fill(seen_.begin(), seen_.end(), 0); visit_ = 0; }
        const unsigned sourceMark = ++visit_, visited = ++visit_;
        for (const auto& [from, dest] : ventRoutes_) {
            if (from == dest || dest == Outside || g_.c[dest] != AIR || cells_[dest].dry <= GasTrigger ||
                seen_[dest] == sourceMark) continue;
            pressureRoots_.push_back(dest);
            seen_[dest] = sourceMark;
        }
        if (pressureRoots_.empty()) return;
        const int columns = (g_.w + ClimateTiles::Side - 1) / ClimateTiles::Side;
        const int rows = (g_.h + ClimateTiles::Side - 1) / ClimateTiles::Side;
        pressureTiles_.resize(columns * rows);
        for (int source : pressureRoots_) markPressureArea(source, columns, rows);
        std::size_t remaining = pressureRoots_.size();
        for (int source : pressureRoots_) {
            if (seen_[source] == visited) continue;
            queue_.clear(); pressureSpace_.clear(); pressureDonors_.clear();
            I demand = 0, space = 0;
            auto add = [&](int k) {
                if (seen_[k] == sourceMark) {
                    pressureDonors_.push_back(k); demand += cells_[k].dry - GasTarget;
                } else if (cells_[k].dry < GasTarget) {
                    pressureSpace_.push_back(k); space += GasTarget - cells_[k].dry;
                }
                seen_[k] = visited;
                queue_.push_back(k);
            };
            add(source);
            for (std::size_t i = 0; i < queue_.size(); ++i) {
                if (pressureDonors_.size() == remaining && space >= demand) break;
                for (int d : {1, -1, g_.ligne, -g_.ligne}) {
                    const int j = queue_[i] + d;
                    if (g_.c[j] != AIR || seen_[j] == visited) continue;
                    const int tx = (j % g_.ligne - 1) / ClimateTiles::Side;
                    const int ty = (j / g_.ligne - 1) / ClimateTiles::Side;
                    if (pressureTiles_[ty * columns + tx]) add(j);
                }
            }
            pressureVisits_ += int(queue_.size());
            distributePressure();
            remaining -= pressureDonors_.size();
        }
        for (int id : pressureTileIds_) pressureTiles_[id] = 0;
        pressureTileIds_.clear();
    }

public:
    int pressureVisits() const { return pressureVisits_; }
    void finishBodyGas() {
        for (std::size_t i = 0; i < ventRoutes_.size(); ++i) {
            if (ventRoutes_[i].second == Outside) continue;
            const auto& a = bodyGas_[i];
            auto& b = cells_[ventRoutes_[i].second];
            if (a.film && !b.film) b.filmFace = a.filmFace;
            b.dry += a.dry; b.vapor += a.vapor; b.drops += a.drops; b.film += a.film;
            b.heat += a.heat; b.kinetic += a.kinetic;
        }
        if (zoneSide_) spreadBodyGas();
    }
    bool brush(int k, int material, int t) {
        if (!ventSpace(k, Motion::Imposed)) return false;
        wake(k);
        if (material == EAU) {
            events_.added_water += Full;
            events_.external_work += Full * (t - AbsoluteZero + height(k));
        } else {
            auto& a = cells_[k];
            a.skeleton = material == SABLE ? Full : 2 * Full;
            a.heat = I(t) * a.skeleton;
            events_.external_work += I(t - AbsoluteZero) * a.skeleton + (material == SABLE ? surface(0) : 0);
        }
        return true;
    }
    void loadHeat(int k, double before, double after) {
        const I received = std::llround(after) - std::llround(before);
        if (received) wake(k);
        addHeat(k, received);
        events_.external_work += received;
    }
    bool addExternalHeat(int k, int q) {
        if (!active()) return false;
        const I cap = capacity(k), after = heat(k) + q;
        if (!cap || after < cap * AbsoluteZero || after > cap * INT16_MAX) return false;
        if (q) wake(k);
        addHeat(k, q); events_.heat_input += q;
        return true;
    }
    bool local(int k, sbx_cycle_cell& c) const {
        if (!active()) return false;
        const auto& a = cells_[k];
        c.temperature = std::int16_t(temperature(k));
        c.relative_humidity = g_.c[k] == AIR ? std::uint16_t(std::min<I>(UINT16_MAX, a.vapor * 100 / saturation(c.temperature))) : 0;
        c.vapor = quantityWord(a.vapor); c.condensate = quantityWord(a.drops); c.dry_air = quantityWord(a.dry);
        c.deposited_water = quantityWord(a.film + (g_.c[k] == EAU ? liquid_.amount(k) : 0));
        return true;
    }
    void image(std::uint8_t* air, std::uint8_t* deposited, std::uint8_t* falling) const {
        if (!active()) {
            const auto n = std::size_t(g_.w) * g_.h;
            if (air) std::fill_n(air, n, 0);
            if (deposited) std::fill_n(deposited, n, 0);
            if (falling) std::fill_n(falling, n, 0);
            return;
        }
        for (int y = 0; y < g_.h; ++y) for (int x = 0; x < g_.w; ++x) {
            const int k = index(x, y), i = y * g_.w + x;
            const auto drops = std::uint8_t(std::min<I>(255, cells_[k].drops));
            if (air) air[i] = drops;
            if (falling) falling[i] = (zoneSide_ ? cells_[k].kinetic > 0 : drops >= RainSize) ? drops : 0;
            if (deposited) {
                const I q = cells_[k].film + (g_.c[k] == EAU ? liquid_.amount(k) : 0);
                deposited[i] = std::uint8_t(std::min<I>(255, q));
            }
        }
    }
    I filmWater() const {
        I sum = 0;
        for (const auto& a : cells_) sum += a.film;
        return sum;
    }
    bool budget(sbx_cycle_budget& out) const {
        if (!active()) return false;
        out = events_;
        for (int y = 0; y < g_.h; ++y) for (int x = 0; x < g_.w; ++x) {
            const int k = index(x, y), q = liquid_.amount(k), m = g_.c[k];
            const auto& a = cells_[k];
            out.free_water += a.film + (m == EAU ? q : 0);
            if (m == SABLE) { out.retained_water += q; out.surface += surface(q); }
            out.vapor += a.vapor; out.condensate += a.drops; out.dry_air += a.dry;
            out.potential += I(G) * (g_.h - 1 - y) * (q + a.water());
            out.thermal += heat(k) - AbsoluteZero * capacity(k);
            out.kinetic += a.kinetic + liquid_.kineticEnergy(k);
        }
        out.latent = Latent * out.vapor;
        out.external_work += liquid_.mechanicalWork();
        return true;
    }
private:
    std::vector<Cell> bodyGas_;
};

} // namespace sbx::principal
