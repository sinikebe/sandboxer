#pragma once
#include "../multiphase/domain.hpp"
#include <array>

namespace lgca {
// Integer multiple-occupancy D2Q5 lattice gas. Each population carries actual
// pixel volumes and sensible heat. Head-on collisions conserve lattice momentum.
enum Direction { rest, east, west, south, north };
struct Packet {
    int count = 0;
    int64_t heat = 0;
};
using Channels = std::array<Packet, 5>;
struct Site {
    Channels water{}, sand{};
    int nw = 0, ns = 0;
};
class World {
    std::vector<Site> grid, next;
    std::vector<int> capacity, head;
    unsigned tick = 0;
    static constexpr int heatScale = 16, kelvinOffset = 2732;
    static int density(int m) { return m == SBX_SABLE ? 3 : 1; }
    int level(int k, int d) const { return (domain.ny - 1 - k / domain.nx) * 2 + (d == rest ? 0 : 1); }
    int neighbour(int k, int d) const {
        const int x = k % domain.nx;
        if (d == east)
            return x + 1 < domain.nx ? k + 1 : -1;
        if (d == west)
            return x > 0 ? k - 1 : -1;
        if (d == south)
            return k + domain.nx < int(grid.size()) ? k + domain.nx : -1;
        return k >= domain.nx ? k - domain.nx : -1;
    }
    static Channels &phase(Site &c, int m) { return m == SBX_EAU ? c.water : c.sand; }
    static int &count(Site &c, int m) { return m == SBX_EAU ? c.nw : c.ns; }
    // Move heat with the transferred fraction. The exact integer change in
    // kinetic + gravitational energy is debited from, or returned to, local heat.
    int move(std::vector<Site> &a, int src, int q, int dest, int dir, int m, int requested) {
        Packet &from = phase(a[src], m)[q];
        Packet &to = phase(a[dest], m)[dir];
        int n = std::min(from.count, requested);
        if (n <= 0)
            return 0;
        const int cost = density(m) * (level(dest, dir) - level(src, q));
        const int64_t heat = (from.heat / from.count) * n + (from.heat % from.count) * n / from.count;
        if (heat < int64_t(cost) * n)
            return 0;
        from.count -= n;
        from.heat -= heat;
        to.count += n;
        to.heat += heat - int64_t(cost) * n;
        count(a[src], m) -= n;
        count(a[dest], m) += n;
        return n;
    }
    void inject(int k, int m, int n, int64_t heat) {
        Packet &p = phase(grid[k], m)[rest];
        p.count += n;
        p.heat += heat;
        count(grid[k], m) += n;
    }
    void scatter(int k, int m) {
        auto &pop = phase(grid[k], m);
        const bool flip = (tick + k) % 2;
        int a = flip ? east : north, b = flip ? west : south, c = flip ? north : east,
            d = flip ? south : west;
        const int pairs = std::min(pop[a].count, pop[b].count);
        move(grid, k, a, k, c, m, pairs);
        move(grid, k, b, k, d, m, pairs);
        // Inelastic encounters thermalise both directions. Friction is higher in sand.
        for (int q = 1; q <= 4; ++q) {
            const int n = pop[q].count;
            move(grid, k, q, k, rest, m, m == SBX_SABLE ? n : (n + 1) / 2);
        }
    }
    int space(int k, const std::vector<Site> &a) const {
        return k < 0 ? 0 : std::max(0, capacity[k] - a[k].ns - a[k].nw);
    }
    void collide(int k) {
        auto &s = grid[k];
        if (!s.nw && !s.ns)
            return;
        const int below = neighbour(k, south);
        const Direction side = ((tick + k / domain.nx) & 1) ? east : west;
        if (s.ns) {
            scatter(k, SBX_SABLE);
            if (below >= 0)
                move(grid, k, rest, k, south, SBX_SABLE, std::max(0, capacity[below] - grid[below].ns));
            for (int q : {side, side == east ? west : east}) {
                const int to = neighbour(k, q);
                if (to < 0)
                    continue;
                const int diagonal = neighbour(to, south);
                if (diagonal >= 0 && capacity[diagonal] - grid[diagonal].ns > capacity[diagonal] / 2)
                    move(grid, k, rest, k, q, SBX_SABLE, std::min(space(to, grid), (s.ns + 2) / 3));
            }
        }
        if (!s.nw)
            return;
        scatter(k, SBX_EAU);
        move(grid, k, rest, k, south, SBX_EAU, space(below, grid));
        for (int q : {side, side == east ? west : east}) {
            const int to = neighbour(k, q);
            if (to < 0 || !capacity[to])
                continue;
            const int difference = head[k] - head[to];
            if (difference > 0)
                move(grid, k, rest, k, q, SBX_EAU, std::min((difference + 1) / 2, space(to, grid)));
        }
        const int above = neighbour(k, north);
        if (above >= 0)
            move(grid, k, rest, k, north, SBX_EAU, std::min(space(above, grid), s.nw + s.ns - capacity[k]));
    }
    void stream(int k, int m, int q, int dest) {
        if (dest < 0 || !capacity[dest])
            return;
        const int requested = phase(grid[k], m)[q].count;
        if (!requested)
            return;
        const int room = space(dest, next);
        if (m == SBX_SABLE && q == south && requested > room) {
            // Sink through a saturated pore by doing work against the displaced water.
            int remaining = std::min(requested - room, next[dest].nw);
            for (int v = 0; v <= 4 && remaining > 0; ++v)
                remaining -= move(next, dest, v, k, rest, SBX_EAU, remaining);
        }
        move(next, k, q, dest, q, m, std::min(requested, space(dest, next)));
    }

  public:
    multi::Domain domain;
    World(const SbxScene &s, const int *) : domain(s, 160, 90) {
        grid.resize(domain.nx * domain.ny);
        next.resize(grid.size());
        head.resize(grid.size());
        capacity.resize(grid.size());
        for (size_t k = 0; k < grid.size(); ++k) {
            const auto &c = domain.initial[k];
            capacity[k] = c.count[0] + c.count[1] + c.count[2];
            for (int m : {SBX_EAU, SBX_SABLE})
                if (c.count[m])
                    inject(int(k), m, c.count[m],
                           (int64_t(c.temperature[m]) + int64_t(kelvinOffset) * c.count[m]) * density(m) *
                               heatScale);
        }
    }
    void step() {
        for (int k = 0; k < int(grid.size()); ++k) {
            const int above = k - domain.nx;
            // Contiguous liquid transmits hydrostatic load within the column.
            head[k] = grid[k].nw;
            if (above >= 0 && grid[k].nw && grid[above].nw && grid[k].nw + grid[k].ns >= capacity[k])
                head[k] += head[above];
        }
        for (int k = 0; k < int(grid.size()); ++k)
            collide(k);
        next = grid;
        for (int y = domain.ny - 1; y >= 0; --y)
            for (int col = 0; col < domain.nx; ++col) {
                const int x = (tick & 1) ? col : domain.nx - 1 - col;
                const int k = y * domain.nx + x;
                if (!grid[k].ns && !grid[k].nw)
                    continue;
                for (int q : {south, (tick & 1) ? east : west, (tick & 1) ? west : east, north}) {
                    const int to = neighbour(k, q);
                    if (grid[k].ns)
                        stream(k, SBX_SABLE, q, to);
                    if (grid[k].nw)
                        stream(k, SBX_EAU, q, to);
                }
            }
        grid.swap(next);
        ++tick;
    }
    SbxPixel pixel(int x, int y) const {
        if (domain.rock[size_t(y) * domain.width + x])
            return {SBX_ROCHE, 0, 0, 0};
        const auto pos = domain.position(x, y);
        const int k = domain.index(pos);
        const Site &s = grid[k];
        const double depth = (1 - (pos.y - std::floor(pos.y))) * capacity[k];
        const int m = depth <= s.ns ? SBX_SABLE : depth <= s.ns + s.nw ? SBX_EAU : SBX_AIR;
        if (m == SBX_AIR)
            return {SBX_AIR, 0, 0, 0};
        const auto &pop = m == SBX_EAU ? s.water : s.sand;
        int64_t heat = 0;
        for (const auto &p : pop)
            heat += p.heat;
        const int n = m == SBX_EAU ? s.nw : s.ns;
        return {uint8_t(m), 1,
                int16_t(std::clamp<int64_t>(heat / (int64_t(n) * density(m) * heatScale) - kelvinOffset,
                                            -32768, 32767)),
                0};
    }
    void draw(uint8_t *out) const {
        for (int y = 0; y < domain.height; ++y)
            for (int x = 0; x < domain.width; ++x)
                out[size_t(y) * domain.width + x] = pixel(x, y).materiau;
    }
    void add(int x, int y, int r, int m) {
        if (m != SBX_EAU && m != SBX_SABLE)
            return;
        std::vector<int> cells;
        domain.pixelsInDisc(x, y, r, [&](int i, int j, multi::Vec p) {
            if (pixel(i, j).materiau == SBX_AIR)
                cells.push_back(domain.index(p));
        });
        for (int k : cells)
            if (space(k, grid))
                inject(k, m, 1, (kelvinOffset + (m == SBX_EAU ? 180 : 220)) * density(m) * heatScale);
    }
    multi::Budget budget() const {
        multi::Budget result;
        int64_t energy = 0;
        for (int k = 0; k < int(grid.size()); ++k) {
            const Site &s = grid[k];
            result.water += int64_t(s.nw) * multi::quantum;
            result.sand += int64_t(s.ns) * multi::quantum;
            for (int q = 0; q < 5; ++q)
                energy += s.water[q].heat + s.sand[q].heat +
                          int64_t(s.water[q].count + 3 * s.sand[q].count) * level(k, q);
        }
        result.energy = double(energy);
        return result;
    }
};
} // namespace lgca
