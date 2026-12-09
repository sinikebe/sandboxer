#pragma once
#include "../multiphase/fluid_grid.hpp"
#include "../multiphase/sand_contact.hpp"
#include <array>
#include <stdexcept>

namespace lgca {
// Integer multiple-occupancy D2Q5 lattice gas. A unit is one source pixel.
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
    friend struct NativeTrial;
  public:
    multi::Domain domain;

  private:
    // Each connected rectangle is its own reservoir, even inside one base cell.
    // The volume that can stream through a face scales with its open pixel span.
    struct Link {
        int to, limit, next;
    };
    struct Cell {
        std::array<int, 5> first{-1, -1, -1, -1, -1};
        int width, capacity, potential;
    };
    multi::FluidGrid mesh;
    std::vector<Cell> cells;
    std::vector<Link> links;
    std::vector<Site> grid, next;
    std::vector<int> parent, depth, parentLimit, queue, route, tail;
    mutable std::vector<uint8_t> frame, valid;
    std::vector<SbxContactEau> wakes;
    unsigned tick = 0;
    // A mobile pore holds one whole LGCA water packet. One of every four
    // injected dry grains carries a pore, so the bed capacity is 1/4 to the
    // nearest lattice packet. Dry worlds do not allocate these channels.
    struct Pores {
        int capacity = 0, filled = 0;
        Pores share(int n, int grains) const {
            const int c = int(int64_t(capacity) * n / grains);
            return {c, capacity ? int(int64_t(filled) * c / capacity) : 0};
        }
        void add(Pores p) { capacity += p.capacity; filled += p.filled; }
        void remove(Pores p) { capacity -= p.capacity; filled -= p.filled; }
    };
    using PoreChannels = std::array<Pores, 5>;
    bool wetting, footprints;
    SbxEnergieMouillage exchanges{};
    SbxEnergieAppui loadEnergy{};
    struct Crust { int level, yield; };
    std::vector<std::vector<Crust>> bearing;
    // Grains supplied by the brush or initially unsupported are loose until
    // a sole shears them. Their identity follows native streams and body remaps.
    using LooseChannels = std::array<int, 5>;
    std::vector<LooseChannels> loose, nextLoose;
    void looseGrain(int k) {
        if (loose.empty()) loose.resize(mesh.size());
        ++loose[k][rest];
    }
    Crust *bearingLayer(int x, int y) {
        int nearest = 2 * int(std::ceil(domain.dy)) + 1;
        Crust *layer = nullptr;
        for (auto &candidate : bearing[x]) {
            const int gap = std::abs(y - candidate.level);
            if (gap >= nearest) continue;
            bool separated = false;
            if (domain.hasRock)
                for (int j = std::min(y, candidate.level) + 1; j < std::max(y, candidate.level); ++j)
                    separated |= domain.rock[j * domain.width + x] != 0;
            if (separated) continue;
            nearest = gap;
            layer = &candidate;
        }
        return layer;
    }
    std::vector<PoreChannels> pores, nextPores;
    std::vector<int> seen, capillaryQueue, mobilePores;
    unsigned injectedSand = 0;
    static constexpr int bindingEnergy = 8; // gravitational cost of four native links
    static int64_t shareHeat(int64_t heat, int64_t mass, int64_t total) {
        return (heat / total) * mass + (heat % total) * mass / total;
    }
    Pores totalPores(int k) const {
        Pores total;
        for (const auto &p : pores[k]) total.add(p);
        return total;
    }
    // Material at the actual pixel on an open face after streaming. The
    // phase intervals are the same as refresh(), including its partial rows.
    int faceMaterial(int k, int x, int y) const {
        const auto &r = mesh.patches[k];
        const int offset = (r.y1 - 1 - y) * cells[k].width + x - r.x0;
        return offset < grid[k].ns ? SBX_SABLE : offset < grid[k].ns + grid[k].nw ? SBX_EAU : SBX_AIR;
    }
    bool touching(int k, int type, int j, int other, int direction) const {
        const auto &a = mesh.patches[k], &b = mesh.patches[j];
        const auto has = [&](int ax, int ay, int bx, int by) {
            return faceMaterial(k, ax, ay) == type && faceMaterial(j, bx, by) == other;
        };
        if (direction == south || direction == north) {
            const int ay = direction == south ? a.y1 - 1 : a.y0;
            const int by = direction == south ? b.y0 : b.y1 - 1;
            for (int x = std::max(a.x0, b.x0); x < std::min(a.x1, b.x1); ++x)
                if (has(x, ay, x, by)) return true;
        } else {
            const int ax = direction == east ? a.x1 - 1 : a.x0;
            const int bx = direction == east ? b.x0 : b.x1 - 1;
            for (int y = std::max(a.y0, b.y0); y < std::min(a.y1, b.y1); ++y)
                if (has(ax, y, bx, y)) return true;
        }
        return false;
    }
    // The energy released by wetting a pore is a decrease in surface energy.
    // The arriving water contributes its own heat, mass and mechanical energy.
    int takeWater(int src, int dst, int requested, bool fromPore) {
        int left = requested;
        for (int a = 0; a < 5 && left; ++a) {
            auto &donor = fromPore ? grid[src].sand[a] : grid[src].water[a];
            int &available = fromPore ? pores[src][a].filled : donor.count;
            for (int b = 0; b < 5 && left && available; ++b) {
                auto &receiver = pores[dst][b];
                const int n = std::min({left, available, receiver.capacity - receiver.filled});
                if (!n) continue;
                const int release = level(src, a) - level(dst, b) + (fromPore ? 0 : bindingEnergy);
                if (release < 0) continue;
                const int64_t totalMass = fromPore ? 3LL * donor.count + available : available;
                const int64_t heat = shareHeat(donor.heat, n, totalMass);
                donor.heat -= heat;
                available -= n;
                if (!fromPore) grid[src].nw -= n;
                grid[dst].sand[b].heat += heat + int64_t(n) * release;
                receiver.filled += n;
                exchanges.potential += int64_t(n) * (cells[dst].potential - cells[src].potential);
                exchanges.kinetic += int64_t(n) * ((b != rest) - (a != rest));
                if (!fromPore) exchanges.surface -= int64_t(n) * bindingEnergy;
                exchanges.thermal += int64_t(n) * release;
                left -= n;
            }
        }
        return requested - left;
    }
    void soak() {
        // Reach a pore through at most four contacting patches of sand. This
        // represents capillary bridges even on a lattice with a single dry
        // grain per site and discrete pores on only one grain in four.
        seen.assign(mesh.size(), -1);
        mobilePores.resize(mesh.size());
        for (int k = 0; k < mesh.size(); ++k)
            mobilePores[k] = totalPores(k).filled;
        for (int src = 0; src < mesh.size(); ++src) {
            if (!grid[src].nw) continue;
            capillaryQueue.clear();
            auto seed = [&](int k) {
                if (seen[k] == src) return;
                seen[k] = src;
                capillaryQueue.push_back(k);
            };
            if (grid[src].ns) seed(src);
            for (int q = 1; q <= 4; ++q)
                for (int i = cells[src].first[q]; i >= 0; i = links[i].next) {
                    const int j = links[i].to;
                    if (grid[j].ns && touching(src, SBX_EAU, j, SBX_SABLE, q)) seed(j);
                }
            int left = std::min(grid[src].nw, std::max(1, cells[src].width / 4));
            size_t begin = 0;
            for (int depth = 1; depth <= 4 && begin < capillaryQueue.size() && left; ++depth) {
                const size_t end = capillaryQueue.size();
                for (; begin < end && left; ++begin) {
                    const int k = capillaryQueue[begin];
                    left -= takeWater(src, k, left, false);
                    if (depth == 4 || !left) continue;
                    for (int q = 1; q <= 4; ++q)
                        for (int i = cells[k].first[q]; i >= 0; i = links[i].next) {
                            const int j = links[i].to;
                            if (seen[j] != src && grid[j].ns &&
                                touching(k, SBX_SABLE, j, SBX_SABLE, q)) seed(j);
                        }
                }
            }
        }
        // Transport retained water further through a concentration gradient.
        // Only water already bound at the start of this pass can travel, once.
        // Gravity can drain one whole pore downhill despite integer rounding.
        for (const auto &face : mesh.faces) {
            if (!grid[face.a].ns || !grid[face.b].ns) continue;
            const auto a = totalPores(face.a), b = totalPores(face.b);
            if (!a.capacity || !b.capacity) continue;
            const int64_t gradient = int64_t(a.filled) * b.capacity - int64_t(b.filled) * a.capacity;
            if (!gradient) continue;
            const int src = gradient > 0 ? face.a : face.b, dst = gradient > 0 ? face.b : face.a;
            const int64_t denominator = int64_t(a.capacity) + b.capacity;
            const bool downhill = cells[src].potential > cells[dst].potential;
            const int n = int((std::abs(gradient) + (downhill ? denominator - 1 : 0)) / denominator);
            const int dir = face.normal.x != 0 ? east : south;
            const int amount = std::min({n, mobilePores[src], std::max(1, cells[src].width / 4)});
            if (amount && touching(face.a, SBX_SABLE, face.b, SBX_SABLE, dir))
                mobilePores[src] -= takeWater(src, dst, amount, true);
        }
    }
    static constexpr int heatScale = 16, kelvinOffset = 2732;
    static int density(int m) { return m == SBX_SABLE ? 3 : 1; }
    int level(int k, int d) const { return cells[k].potential + (d != rest); }
    static Channels &phase(Site &s, int m) { return m == SBX_EAU ? s.water : s.sand; }
    static int &count(Site &s, int m) { return m == SBX_EAU ? s.nw : s.ns; }
    static int space(const Cell &c, const Site &s) { return c.capacity - s.ns - s.nw; }

    // Heat travels with the outgoing fraction. A change of mechanical energy
    // debits/credits the same packet. Pressure work is balanced over a whole path.
    template<bool Wet, bool Loose>
    int move(std::vector<Site> &a, int src, int q, int dst, int dir, int m, int requested, int work = 0,
             bool shear = false) {
        Packet &from = phase(a[src], m)[q];
        const int n = std::min(requested, from.count);
        if (n <= 0)
            return 0;
        Pores carried;
        auto &reservoir = &a == &grid ? pores : nextPores;
        const bool grain = Wet && wetting && m == SBX_SABLE;
        if (grain) carried = reservoir[src][q].share(n, from.count);
        const int64_t mass = int64_t(n) * density(m) + carried.filled;
        const int64_t totalMass = int64_t(from.count) * density(m) + (grain ? reservoir[src][q].filled : 0);
        const int64_t cost = mass * (level(dst, dir) - level(src, q)) - int64_t(n) * work;
        const int64_t heat = grain ? shareHeat(from.heat, mass, totalMass)
                                   : shareHeat(from.heat, n, from.count);
        if (heat < cost) return 0;
        if (Loose && m == SBX_SABLE && !loose.empty()) {
            auto &state = &a == &grid ? loose : nextLoose;
            auto &account = state[src][q];
            const int carriedLoose = shear ? std::min(n, account) : int(int64_t(account) * n / from.count);
            account -= carriedLoose;
            if (!shear) state[dst][dir] += carriedLoose;
        }
        if (grain) {
            reservoir[src][q].remove(carried);
            reservoir[dst][dir].add(carried);
        }
        from.count -= n;
        from.heat -= heat;
        Packet &to = phase(a[dst], m)[dir];
        to.count += n;
        to.heat += heat - cost;
        count(a[src], m) -= n;
        count(a[dst], m) += n;
        return n;
    }
    void inject(int k, int m, int temperature) {
        Packet &p = phase(grid[k], m)[rest];
        ++p.count;
        if (wetting && m == SBX_SABLE && (injectedSand++ % 4) == 0)
            ++pores[k][rest].capacity;
        p.heat += int64_t(std::max(0, temperature + kelvinOffset)) * density(m) * heatScale;
        ++count(grid[k], m);
    }
    template<bool Wet, bool Loose> void scatter(int k, int m) {
        auto &pop = phase(grid[k], m);
        const bool flip = (tick + k) % 2;
        const int a = flip ? east : north, b = flip ? west : south, c = flip ? north : east,
                  d = flip ? south : west;
        const int pairs = std::min(pop[a].count, pop[b].count);
        move<Wet, Loose>(grid, k, a, k, c, m, pairs);
        move<Wet, Loose>(grid, k, b, k, d, m, pairs);
        for (int q = 1; q <= 4; ++q) {
            const int n = pop[q].count;
            move<Wet, Loose>(grid, k, q, k, rest, m, m == SBX_SABLE ? n : (n + 1) / 2);
        }
    }
    // Pixel row of the next empty slot (or of the topmost occupied slot).
    int surface(int k, int occupied) const { return mesh.patches[k].y1 - 1 - occupied / cells[k].width; }
    bool downhill(int k) const {
        for (int i = cells[k].first[south]; i >= 0; i = links[i].next) {
            const int j = links[i].to;
            if (cells[j].capacity - grid[j].ns > cells[j].capacity / 2)
                return true;
        }
        return false;
    }
    template<bool Wet, bool Loose> void collide(int k) {
        Site &s = grid[k];
        if (!s.nw && !s.ns)
            return;
        const auto side = ((tick + mesh.patches[k].base / domain.nx) & 1) ? east : west;
        if (s.ns)
            scatter<Wet, Loose>(k, SBX_SABLE);
        if (s.nw)
            scatter<false, false>(k, SBX_EAU);
        for (int q : {south, side, side == east ? west : east}) {
            for (int i = cells[k].first[q]; i >= 0; i = links[i].next) {
                const auto &face = links[i];
                const int to = face.to;
                if (s.sand[rest].count && (q == south || downhill(to))) {
                    int n = std::min(cells[to].capacity - grid[to].ns, face.limit);
                    if (q != south) {
                        n = std::min(n, (s.ns + 2) / 3);
                        // Liquid bridges slow side shear in an avalanche; they
                        // do not suspend unsupported sand above an empty site.
                        if (Wet && wetting && n && pores[k][rest].filled) {
                            const auto &p = pores[k][rest];
                            const int resisted = int(int64_t(n) * p.filled / p.capacity);
                            n -= (resisted + int((tick + k) & 1)) / 2;
                        }
                    }
                    move<Wet, Loose>(grid, k, rest, k, q, SBX_SABLE, n);
                }
                if (!s.water[rest].count)
                    continue;
                int n = std::min(space(cells[to], grid[to]), face.limit);
                if (q != south) {
                    const int fall = surface(to, grid[to].ns + grid[to].nw) - surface(k, s.ns + s.nw - 1);
                    // Equal discrete levels are already at equilibrium.
                    n = std::min(n, (fall * std::min(cells[k].width, cells[to].width) + 1) / 2);
                }
                move<false, false>(grid, k, rest, k, q, SBX_EAU, n);
            }
        }
    }
    template<bool Wet, bool Loose> void stream(int k, int m, int q) {
        int left = phase(grid[k], m)[q].count;
        for (int i = cells[k].first[q]; i >= 0 && left > 0; i = links[i].next) {
            const auto &face = links[i];
            const int to = face.to;
            const int n = std::min(left, face.limit);
            if (m == SBX_SABLE && (q == south || (q != north && downhill(to)))) {
                // A descending or avalanching grain may exchange places with water.
                int displace = std::min(n - space(cells[to], next[to]), next[to].nw);
                for (int v = 0; v <= 4 && displace > 0; ++v)
                    displace -= move<false, false>(next, to, v, k, rest, SBX_EAU, displace);
            }
            left -= move<Wet, Loose>(next, k, q, to, q, m, std::min(n, space(cells[to], next[to])));
        }
    }

    bool wetFace(int k, int q, int j) const {
        if (!grid[j].nw)
            return false;
        const auto top = [&](int a) { return surface(a, grid[a].ns + grid[a].nw - 1); };
        const auto bottom = [&](int a) { return surface(a, grid[a].ns); };
        if (q == north)
            return top(k) == mesh.patches[k].y0 && bottom(j) == mesh.patches[j].y1 - 1;
        if (q == south)
            return bottom(k) == mesh.patches[k].y1 - 1 && top(j) == mesh.patches[j].y0;
        return std::max(top(k), top(j)) <= std::min(bottom(k), bottom(j));
    }
    struct Surface {
        int cell, via, limit, y;
    };
    std::vector<Surface> donors, receivers;

    // Flood wet faces only. An adjacent dry patch may receive water
    // but cannot connect two pools. Record an open-face tree for the fluxes.
    void collectSurfaces(int seed) {
        queue.clear();
        donors.clear();
        receivers.clear();
        queue.push_back(seed);
        parent[seed] = seed;
        depth[seed] = 0;
        for (size_t t = 0; t < queue.size(); ++t) {
            const int k = queue[t];
            const int occupied = grid[k].ns + grid[k].nw;
            const int room = space(cells[k], grid[k]);
            bool exposed = room > 0;
            if (room)
                receivers.push_back({k, k, room, surface(k, occupied)});
            for (int q = east; q <= north; ++q) {
                for (int i = cells[k].first[q]; i >= 0; i = links[i].next) {
                    const auto &f = links[i];
                    const int j = f.to;
                    if (q == north && !grid[j].nw && !grid[j].ns) {
                        exposed = true;
                        if (!room)
                            receivers.push_back({j, k, f.limit, surface(j, 0)});
                    }
                    // Pressure can advance a front across a dry horizontal
                    // face at its own elevation (one pixel has no fractional fill).
                    if ((q == east || q == west) && !grid[j].nw && space(cells[j], grid[j]) > 0) {
                        const int freeBottom = surface(j, grid[j].ns);
                        if (std::max(surface(k, occupied - 1), mesh.patches[j].y0) <=
                            std::min(surface(k, grid[k].ns), freeBottom))
                            receivers.push_back({j, k, f.limit, freeBottom});
                    }
                    if (parent[j] >= 0 || !wetFace(k, q, j))
                        continue;
                    parent[j] = k;
                    depth[j] = depth[k] + 1;
                    parentLimit[j] = f.limit;
                    queue.push_back(j);
                }
            }
            const int y = surface(k, occupied - 1);
            if (exposed || y == 0)
                donors.push_back({k, k, grid[k].nw, y});
        }
    }

    // Shift one plug along the open faces between two surfaces. At each face
    // the outgoing water carries its local heat. Intermediate sites keep their
    // volume; pressure work sums to the net drop in gravitational potential.
    void displace(const Surface &from, const Surface &to) {
        const int src = from.cell, dst = to.cell;
        if (src == dst || !grid[src].nw)
            return;
        const int srcFill = grid[src].ns + grid[src].nw, dstFill = grid[dst].ns + grid[dst].nw;
        const int high = surface(src, srcFill - 1), low = surface(dst, dstFill);
        if (low <= high)
            return;
        const int mid = (high + low + 1) / 2;
        const auto below = [&](int k) { return (mesh.patches[k].y1 - mid) * cells[k].width; };
        int n = std::min({grid[src].nw, srcFill - below(src), space(cells[dst], grid[dst]),
                          below(dst) - dstFill, to.limit});
        route.clear();
        tail.clear();
        int a = src, b = to.via;
        while (a != b && n > 0) {
            if (depth[a] >= depth[b]) {
                route.push_back(a);
                n = std::min(n, parentLimit[a]);
                a = parent[a];
            } else {
                tail.push_back(b);
                n = std::min(n, parentLimit[b]);
                b = parent[b];
            }
        }
        if (n <= 0)
            return;
        route.push_back(a);
        route.insert(route.end(), tail.rbegin(), tail.rend());
        if (dst != to.via)
            route.push_back(dst);
        for (size_t t = 0; t + 1 < route.size(); ++t)
            n = std::min(n, grid[route[t]].nw);
        if (!n)
            return;
        for (size_t t = route.size() - 1; t > 0; --t) {
            const int u = route[t - 1], v = route[t];
            if (v != dst || dst == to.via)
                parentLimit[depth[u] > depth[v] ? u : v] -= n;
            const int work = cells[v].potential - cells[u].potential;
            int remaining = n;
            for (int q = rest; q <= north && remaining; ++q)
                remaining -= move<false, false>(grid, u, q, v, rest, SBX_EAU, remaining, work);
        }
        grid[dst].water[rest].heat += int64_t(n) * (cells[src].potential - cells[dst].potential);
        if (dst != to.via)
            parent[dst] = dst; // joins the wet component next tick
    }

    void pressure() {
        std::fill(parent.begin(), parent.end(), -1);
        for (int seed = mesh.size() - 1; seed >= 0; --seed) {
            if (!grid[seed].nw || parent[seed] >= 0)
                continue;
            collectSurfaces(seed);
            // Pair higher donors with lower receivers. No pressure flux is
            // needed on lakes at rest, including disconnected arms of a tube.
            auto higher = [](const Surface &a, const Surface &b) { return a.y < b.y; };
            auto lower = [](const Surface &a, const Surface &b) { return a.y > b.y; };
            if (donors.empty() || receivers.empty() ||
                std::min_element(donors.begin(), donors.end(), higher)->y >=
                    std::max_element(receivers.begin(), receivers.end(), higher)->y)
                continue;
            std::stable_sort(donors.begin(), donors.end(), higher);
            std::stable_sort(receivers.begin(), receivers.end(), lower);
            for (size_t i = 0; i < std::min(donors.size(), receivers.size()) && donors[i].y < receivers[i].y;
                 ++i)
                displace(donors[i], receivers[i]);
        }
    }
    // The exact source/brush image lives until the next tick. Thereafter each
    // rectangle displays its exact integer populations, including partial rows.
    void refresh(int k) const {
        if (valid[k])
            return;
        const auto &p = mesh.patches[k];
        const int w = cells[k].width;
        int sand = grid[k].ns, filled = sand + grid[k].nw;
        for (int y = p.y1 - 1; y >= p.y0; --y) {
            auto row = frame.begin() + size_t(y) * domain.width + p.x0;
            const int s = std::clamp(sand, 0, w), f = std::clamp(filled, 0, w);
            std::fill_n(row, s, SBX_SABLE);
            std::fill(row + s, row + f, SBX_EAU);
            std::fill(row + f, row + w, SBX_AIR);
            sand -= w;
            filled -= w;
        }
        valid[k] = 1;
    }

    void buildLinks() {
        for (int k = 0; k < mesh.size(); ++k) {
            const auto &p = mesh.patches[k];
            auto &c = cells[k];
            c.width = p.x1 - p.x0;
            c.capacity = c.width * (p.y1 - p.y0);
            c.potential = 2 * (domain.ny - 1 - p.base / domain.nx);
        }
        auto link = [&](int a, int b, int q, int limit) {
            links.push_back({b, limit, cells[a].first[q]});
            cells[a].first[q] = int(links.size()) - 1;
        };
        for (const auto &f : mesh.faces) {
            const auto &a = mesh.patches[f.a], &b = mesh.patches[f.b];
            const bool horizontal = f.normal.x != 0;
            const int w = std::min(a.x1, b.x1) - std::max(a.x0, b.x0);
            const int h = std::min(a.y1, b.y1) - std::max(a.y0, b.y0);
            const int limit =
                horizontal ? h * std::min(a.x1 - a.x0, b.x1 - b.x0) : w * std::min(a.y1 - a.y0, b.y1 - b.y0);
            link(f.a, f.b, horizontal ? east : south, limit);
            link(f.b, f.a, horizontal ? west : north, limit);
        }
    }
    int groundMaterial(int x, int y) const {
        const int k = mesh.at(x, y);
        if (k < 0) return domain.body(y * domain.width + x) ? SBX_CORPS : SBX_ROCHE;
        refresh(k);
        return frame[y * domain.width + x];
    }
    // One quiescent packet is displaced by the external contact. Heat and
    // pore water follow the ordinary transport rule. Lifting a packet costs
    // its actual mass times the elevation change; shearing sand adds friction.
    bool pushPacket(int src, int dst, int material, bool looseOnly = false) {
        auto &channels = phase(grid[src], material);
        for (int q = 0; q <= 4; ++q) {
            if (!channels[q].count) continue;
            if (looseOnly && (loose.empty() || !loose[src][q])) continue;
            const int bound = wetting && material == SBX_SABLE ?
                              pores[src][q].share(1, channels[q].count).filled : 0;
            const int mass = density(material) + bound;
            const int lift = mass * (level(dst, rest) - level(src, q));
            const int travel = std::abs(mesh.patches[src].base % domain.nx - mesh.patches[dst].base % domain.nx);
            const int friction = material == SBX_SABLE ? mass * std::max(1, travel) : 0;
            const int work = std::max(0, lift) + friction;
            if (!move<true, true>(grid, src, q, dst, rest, material, 1, work, material == SBX_SABLE)) return false;
            const int potential = mass * (cells[dst].potential - cells[src].potential);
            loadEnergy.external_work += work;
            loadEnergy.potential += potential;
            loadEnergy.kinetic += lift - potential;
            loadEnergy.thermal += work - lift;
            valid[src] = valid[dst] = 0;
            return true;
        }
        return false;
    }
    bool buildRim(int x, int y, int first, int end, int side, int depth, bool looseOnly) {
        const int src = mesh.at(x, y);
        const auto &patch = mesh.patches[src];
        const int shoulder = std::max(1, (end - first) / 4);
        const int edge = side < 0 ? std::min(first - shoulder - 1, patch.x0 - 1) :
                                    std::max(end + shoulder, patch.x1);
        const int spread = std::max((end - first + 1) / 2, int(std::ceil(domain.dx)));
        const int outer = edge + side * (spread - 1);
        const int west = std::max(0, std::min(x, outer)), east = std::min(domain.width-1, std::max(x, outer));
        const int up = std::max(0, y-depth), bottom = std::min(domain.height-1, y+depth+1);
        const multi::SandContact contact(west, up, east+1, bottom+1, x, x+1, y,
             [&](int col, int row) { return groundMaterial(col, row); });
        int out = -1, lowest = -1;
        for (int n = 0; n < spread; ++n) {
            const int target = edge + side * n;
            if (target < 0 || target >= domain.width) break;
            const auto corner = domain.position(target, y);
            if (!multi::visibleSegment(domain, domain.position(x, y), corner)) break;
            for (int top = std::max(1, y - depth); top <= std::min(domain.height - 1, y + depth); ++top) {
                if (groundMaterial(target, top) != SBX_SABLE) continue;
                const int above = groundMaterial(target, top - 1), dst = mesh.at(target, top - 1);
                if ((above == SBX_AIR || above == SBX_EAU) && top > lowest && dst != src && contact.contains(target, top) &&
                    (space(cells[dst], grid[dst]) > 0 || grid[dst].nw) &&
                    multi::visibleSegment(domain, corner, domain.position(target, top - 1))) {
                    lowest = top;
                    out = dst;
                }
                break;
            }
        }
        if (out < 0) return false;
        const bool exchange = space(cells[out], grid[out]) == 0;
        if (!pushPacket(src, out, SBX_SABLE, looseOnly)) return false;
        if (exchange) pushPacket(out, src, SBX_EAU);
        return true;
    }

  public:
    World(const SbxScene &s, const int *)
        : domain(s, 160, 90), mesh(domain, 0), cells(mesh.size()), grid(mesh.size()), next(mesh.size()),
          parent(mesh.size()), depth(mesh.size()), parentLimit(mesh.size()), frame(domain.rock.size()),
          valid(mesh.size(), 1), wetting((s.interactions & SBX_ABSORPTION) != 0),
          footprints((s.interactions & SBX_EMPREINTES) != 0) {
        if (wetting) pores.resize(mesh.size());
        buildLinks();
        for (int y = 0; y < domain.height; ++y)
            for (int x = 0; x < domain.width; ++x) {
                const size_t i = size_t(y) * domain.width + x;
                const int m = frame[i] = s.materiaux[i] & 3;
                if (m == SBX_EAU || m == SBX_SABLE)
                    inject(mesh.at(x, y), m, s.temperature ? s.temperature[i] : 200);
            }
        if (footprints) for (int x = 0; x < domain.width; ++x) {
            bool supported = true;
            for (int y = domain.height-1; y >= 0; --y) {
                const int m = frame[y * domain.width + x];
                if (m == SBX_SABLE && !supported) looseGrain(mesh.at(x, y));
                supported = m == SBX_ROCHE || (m == SBX_SABLE && supported);
            }
        }
    }
    void updateBodies() {
        if (loose.empty()) remapBodies<false>();
        else remapBodies<true>();
    }

  private:
    template<bool Loose> void remapBodies() {
        multi::FluidGrid updated(domain, 0);
        std::vector<Site> target(updated.size());
        std::vector<PoreChannels> relocated(wetting ? updated.size() : 0);
        std::vector<LooseChannels> movedLoose(Loose ? updated.size() : 0);
        for (int k = 0; k < mesh.size(); ++k) {
            auto &site = grid[k];
            if (!site.nw && !site.ns) continue;
            const auto &r = mesh.patches[k];
            const int whole = domain.remapCell[r.base] ? -1 : updated.containing(r);
            if (whole >= 0) {
                auto &to = target[whole];
                for (int m : {SBX_SABLE, SBX_EAU}) {
                    count(to, m) += count(site, m);
                    for (int q = 0; q < 5; ++q) {
                        auto &dest = phase(to, m)[q];
                        const auto &src = phase(site, m)[q];
                        dest.count += src.count;
                        dest.heat += src.heat;
                        if (wetting && m == SBX_SABLE) relocated[whole][q].add(pores[k][q]);
                        if (Loose && m == SBX_SABLE) movedLoose[whole][q] += loose[k][q];
                    }
                }
                continue;
            }
            refresh(k);
            for (int y = r.y0; y < r.y1; ++y)
                for (int x = r.x0; x < r.x1; ++x) {
                    const int p = y * domain.width + x, m = frame[p];
                    if (m != SBX_SABLE && m != SBX_EAU) continue;
                    const int dst = domain.transport(p);
                    if (dst < 0) throw std::logic_error("paquet enferme");
                    const int newCell = updated.at(dst % domain.width, dst / domain.width);
                    auto &to = target[newCell];
                    auto &pop = phase(site, m);
                    for (int q = 0; q < 5; ++q)
                        if (pop[q].count) {
                            int64_t heat = pop[q].heat / pop[q].count;
                            if (Loose && m == SBX_SABLE && loose[k][q] == pop[q].count) {
                                --loose[k][q];
                                ++movedLoose[newCell][q];
                            }
                            if (wetting && m == SBX_SABLE) {
                                auto &source = pores[k][q];
                                const auto share = source.share(1, pop[q].count);
                                heat = shareHeat(pop[q].heat, 3 + share.filled,
                                                 3LL * pop[q].count + source.filled);
                                source.remove(share);
                                relocated[newCell][q].add(share);
                            }
                            --pop[q].count;
                            pop[q].heat -= heat;
                            auto &dest = phase(to, m)[q];
                            ++dest.count;
                            dest.heat += heat;
                            ++count(to, m);
                            break;
                        }
                }
        }
        mesh.replace(std::move(updated));
        grid.swap(target);
        pores.swap(relocated);
        if constexpr (Loose) loose.swap(movedLoose);
        cells.assign(mesh.size(), {});
        links.clear();
        buildLinks();
        next.resize(mesh.size());
        parent.resize(mesh.size());
        depth.resize(mesh.size());
        parentLimit.resize(mesh.size());
        valid.assign(mesh.size(), 0);
    }
  public:
    void wake(SbxContactEau c) { wakes.push_back(c); }
    SbxEnergieAppui sandLoadEnergy() const { return loadEnergy; }
    int loadSand(const SbxAppuiSable *loads, int count) {
        if (!footprints || !loads || count <= 0) return 0;
        if (bearing.empty()) bearing.resize(domain.width);
        int accepted = 0;
        for (int i = 0; i < count; ++i) {
            const auto &l = loads[i];
            if (l.x0 < 0 || l.x1 > domain.width || l.x0 >= l.x1 || l.y < 0 || l.y >= domain.height ||
                !std::isfinite(l.pression) || l.pression <= 0 || l.sens < -1 || l.sens > 1) continue;
            bool supported = false;
            for (int x = l.x0; x < l.x1; ++x) {
                const int above = l.y ? groundMaterial(x, l.y - 1) : SBX_AIR;
                if (groundMaterial(x, l.y) != SBX_SABLE ||
                    (above != SBX_AIR && above != SBX_EAU && above != SBX_CORPS)) continue;
                supported = true;
                const int k = mesh.at(x, l.y);
                const Pores pore = wetting ? totalPores(k) : Pores{};
                const double strength = pore.capacity ? 1. + double(pore.filled) / pore.capacity : 1.;
                // Bearing depth in source pixels, capped at two native layers.
                const int depth = int(std::min(std::ceil(2 * domain.dy),
                                      .85 * std::sqrt(double(l.pression) * domain.height / strength)));
                // Different beds in one column retain their own bearing history.
                Crust *crust = bearingLayer(x, l.y);
                if (!crust) {
                    bearing[x].push_back({l.y, 0});
                    crust = &bearing[x].back();
                }
                const int side = l.sens ? l.sens : (x - l.x0 < l.x1 - x ? -1 : 1);
                for (int dy = 0; dy < depth && l.y + dy < domain.height; ++dy) {
                    if (groundMaterial(x, l.y + dy) != SBX_SABLE) break;
                    const bool looseOnly = crust->yield >= depth;
                    const int src = mesh.at(x, l.y + dy);
                    if (looseOnly && (loose.empty() || std::none_of(loose[src].begin(), loose[src].end(),
                                                                    [](int n) { return n > 0; }))) break;
                    if (!buildRim(x, l.y + dy, l.x0, l.x1, side, depth, looseOnly) &&
                        !buildRim(x, l.y + dy, l.x0, l.x1, -side, depth, looseOnly)) break;
                    if (!looseOnly) ++crust->yield;
                }
            }
            accepted += supported;
        }
        return accepted;
    }
    void step() {
        // Choose payloads once. The common dry solver performs no tests or
        // writes for pores or loose grains inside its collision/stream loops.
        if (!loose.empty()) advance<true, true>();
        else if (wetting) advance<true, false>();
        else advance<false, false>();
    }

  private:
    template<bool Wet, bool Loose> void advance() {
        for (int k = 0; k < mesh.size(); ++k)
            collide<Wet, Loose>(k);
        // Apply the foot impulse after scattering, before the ordinary stream.
        // On a full row packets can splash up through an open face instead.
        for (const auto &c : wakes) {
            const int k = mesh.at(c.x, c.y);
            if (k < 0) continue;
            const Direction heading = c.sens > 0 ? east : west;
            int left = std::min(cells[k].width, 2 * c.rayon + 1);
            for (int dir : {heading, north}) {
                int room = 0;
                for (int i = cells[k].first[dir]; i >= 0; i = links[i].next)
                    room += std::min(links[i].limit, space(cells[links[i].to], grid[links[i].to]));
                for (int q = 0; q <= 4 && left > 0 && room > 0; ++q) {
                    if (q == dir) continue;
                    const int moved = move<false, false>(grid, k, q, k, dir, SBX_EAU, std::min(left, room),
                                           level(k, dir) - level(k, q));
                    room -= moved;
                    left -= moved;
                }
            }
        }
        wakes.clear();
        next = grid;
        if (Wet && wetting) nextPores = pores;
        if constexpr (Loose) nextLoose = loose;
        const auto side = (tick & 1) ? east : west;
        for (int y = domain.ny - 1; y >= 0; --y)
            for (int col = 0; col < domain.nx; ++col) {
                const int x = (tick & 1) ? col : domain.nx - 1 - col;
                const int base = y * domain.nx + x;
                for (int k = mesh.begin(base); k < mesh.end(base); ++k) {
                    if (!grid[k].ns && !grid[k].nw)
                        continue;
                    for (int q : {south, side, side == east ? west : east, north}) {
                        if (grid[k].ns)
                            stream<Wet, Loose>(k, SBX_SABLE, q);
                        if (grid[k].nw)
                            stream<false, false>(k, SBX_EAU, q);
                    }
                }
            }
        grid.swap(next);
        if (Wet && wetting) pores.swap(nextPores);
        if constexpr (Loose) loose.swap(nextLoose);
        pressure();
        if (Wet && wetting && (tick & 3) == 0) soak();
        std::fill(valid.begin(), valid.end(), 0);
        ++tick;
    }
  public:
    SbxPixel pixel(int x, int y) const {
        const int k = mesh.at(x, y);
        if (k < 0)
            return {SBX_ROCHE, 0, 0, 0};
        refresh(k);
        const int m = frame[size_t(y) * domain.width + x];
        if (m == SBX_AIR)
            return {SBX_AIR, 0, 0, 0};
        const auto &s = grid[k];
        const auto &pop = m == SBX_EAU ? s.water : s.sand;
        int64_t heat = 0;
        for (const auto &p : pop)
            heat += p.heat;
        const int n = m == SBX_EAU ? s.nw : s.ns;
        const auto moisture = wetting && m == SBX_SABLE ? totalPores(k) : Pores{};
        return {uint8_t(m), 1,
                int16_t(std::clamp<int64_t>(heat / ((int64_t(n) * density(m) + moisture.filled) * heatScale) - kelvinOffset,
                                            -32768, 32767)),
                0, uint8_t(moisture.capacity ? int64_t(255) * moisture.filled / moisture.capacity : 0)};
    }
    void draw(uint8_t *out) const {
        for (int k = 0; k < mesh.size(); ++k)
            refresh(k);
        std::copy(frame.begin(), frame.end(), out);
    }
    void add(int x, int y, int r, int m) {
        if (m != SBX_EAU && m != SBX_SABLE)
            return;
        domain.pixelsInDisc(x, y, r, [&](int i, int j, multi::Vec) {
            const int k = mesh.at(i, j);
            refresh(k);
            auto &at = frame[size_t(j) * domain.width + i];
            if (at != SBX_AIR)
                return;
            at = uint8_t(m);
            inject(k, m, m == SBX_EAU ? 180 : 220);
            if (footprints && m == SBX_SABLE) looseGrain(k);
        });
    }
    SbxEauSable waterStorage() const {
        SbxEauSable result{};
        for (int k = 0; k < mesh.size(); ++k) {
            result.libre += int64_t(grid[k].nw) * multi::quantum;
            if (wetting) result.retenue += int64_t(totalPores(k).filled) * multi::quantum;
        }
        return result;
    }
    SbxEnergieMouillage wettingEnergy() const { return exchanges; }
    void readSaturation(uint8_t *out) const {
        std::fill_n(out, domain.rock.size(), 0);
        if (!wetting) return;
        for (int k = 0; k < mesh.size(); ++k) {
            const auto pore = totalPores(k);
            if (!pore.filled) continue;
            refresh(k);
            const auto &p = mesh.patches[k];
            const uint8_t saturation = uint8_t(int64_t(255) * pore.filled / pore.capacity);
            for (int y = p.y0; y < p.y1; ++y)
                for (int x = p.x0; x < p.x1; ++x) {
                    const int i = y * domain.width + x;
                    if (frame[i] == SBX_SABLE) out[i] = saturation;
                }
        }
    }
    multi::Budget budget() const {
        multi::Budget result;
        int64_t heat = 0, potential = 0, kinetic = 0, surface = 0;
        for (int k = 0; k < mesh.size(); ++k) {
            const Site &s = grid[k];
            result.water += int64_t(s.nw) * multi::quantum;
            result.sand += int64_t(s.ns) * multi::quantum;
            for (int q = 0; q < 5; ++q) {
                const int held = wetting ? pores[k][q].filled : 0;
                result.water += int64_t(held) * multi::quantum;
                const int64_t mass = int64_t(s.water[q].count) + 3LL * s.sand[q].count + held;
                heat += s.water[q].heat + s.sand[q].heat;
                potential += mass * cells[k].potential;
                if (q != rest) kinetic += mass;
                surface -= int64_t(held) * bindingEnergy;
            }
        }
        result.thermal = double(heat);
        result.potential = double(potential);
        result.kinetic = double(kinetic);
        result.energy = double(heat + potential + kinetic + surface);
        return result;
    }
};
} // namespace lgca
