// Block rule of the multiscale engine (issue #79), shared with its tests.
#pragma once
#include <sandboxer/sandboxer.h>

#include <cstdint>
#include <utility>

namespace sbx::multiscale {

enum : std::uint8_t { AIR = SBX_AIR, WATER = SBX_WATER, SAND = SBX_SAND, ROCK = SBX_ROCK };

// ---- block rule (same as the principal engine, issue #69) ----
//   0 1   (top)
//   2 3   (bottom)
// 1. flight: a lone sand grain at the top, with nothing solid beside or under
//    it, leaves diagonally with probability 1/4 in air and 3/4 in water;
// 2. fall: in each column the denser pixel goes down;
// 3. slide: a blocked pixel slides diagonally down if the target and the cell
//    beside it are less dense (45 degree slope);
// 4. flow: in each row water swaps with the air beside it, always when
//    nothing fell or slid in the block, otherwise with probability 3/4.
// Only swaps: the number of pixels of each material never changes.
inline const std::uint8_t DENSITY[4] = {0, 1, 2, 255};
inline bool sinks(std::uint8_t a, std::uint8_t b) { return a != ROCK && b != ROCK && DENSITY[a] > DENSITY[b]; }
inline bool waterAir(std::uint8_t a, std::uint8_t b) { return (a == WATER && b == AIR) || (a == AIR && b == WATER); }

inline std::uint8_t ruleBlock(unsigned s, unsigned rnd, bool& vertical) {
    std::uint8_t m[4] = {std::uint8_t(s & 3), std::uint8_t((s >> 2) & 3), std::uint8_t((s >> 4) & 3), std::uint8_t(s >> 6)};
    const auto open = [&](int c) { return m[c] == AIR || m[c] == WATER; };
    const auto fly = [&](int grain, int side, int below, int diagonal) {
        if (m[grain] != SAND || !open(side) || !open(below) || !open(diagonal)) return false;
        if (int(rnd & 3u) >= (m[diagonal] == AIR ? 1 : 3)) return false;
        std::swap(m[grain], m[diagonal]);
        return true;
    };
    bool moved = fly(0, 1, 2, 3) || fly(1, 0, 3, 2);
    if (!moved) {
        if (sinks(m[0], m[2])) { std::swap(m[0], m[2]); moved = true; }
        if (sinks(m[1], m[3])) { std::swap(m[1], m[3]); moved = true; }
        if (sinks(m[0], m[3]) && sinks(m[0], m[1])) { std::swap(m[0], m[3]); moved = true; }
        else if (sinks(m[1], m[2]) && sinks(m[1], m[0])) { std::swap(m[1], m[2]); moved = true; }
    }
    if ((!moved || (rnd & 3u)) && waterAir(m[0], m[1])) std::swap(m[0], m[1]);
    if ((!moved || ((rnd >> 2) & 3u)) && waterAir(m[2], m[3])) std::swap(m[2], m[3]);
    vertical = moved;
    return std::uint8_t(m[0] | m[1] << 2 | m[2] << 4 | m[3] << 6);
}

// TABLE[s << 4 | rnd]: block after the rule. VERTICAL: a pixel changed row
// (anything but water wandering sideways). INERT[s]: no change for any draw.
// UNSETTLED[s]: some draw moves a pixel vertically.
// SOURCE[s << 4 | rnd]: for each cell of the block after the rule, two bits
// giving the cell its pixel came from (what a pixel carries moves with it).
inline std::uint8_t TABLE[4096], VERTICAL[4096], SOURCE[4096], INERT[256], UNSETTLED[256];

inline void buildTables() {
    static const bool done = [] {
        for (unsigned s = 0; s < 256; ++s) {
            bool inert = true, unsettled = false;
            for (unsigned rnd = 0; rnd < 16; ++rnd) {
                bool vertical = false;
                const std::uint8_t r = ruleBlock(s, rnd, vertical);
                TABLE[s << 4 | rnd] = r;
                // Pixels that kept their material stay; the others are matched in order.
                unsigned source = 0, used = 0;
                for (unsigned c = 0; c < 4; ++c)
                    if (((r >> (2 * c)) & 3u) == ((s >> (2 * c)) & 3u)) { source |= c << (2 * c); used |= 1u << c; }
                for (unsigned c = 0; c < 4; ++c) {
                    if (((r >> (2 * c)) & 3u) == ((s >> (2 * c)) & 3u)) continue;
                    for (unsigned o = 0; o < 4; ++o)
                        if (!(used & (1u << o)) && ((s >> (2 * o)) & 3u) == ((r >> (2 * c)) & 3u)) { source |= o << (2 * c); used |= 1u << o; break; }
                }
                SOURCE[s << 4 | rnd] = std::uint8_t(source);
                VERTICAL[s << 4 | rnd] = vertical;
                inert &= r == s;
                unsettled |= vertical;
            }
            INERT[s] = inert;
            UNSETTLED[s] = unsettled;
        }
        return true;
    }();
    (void)done;
}

// lowbias32 (Chris Wellons), as in the other block engines.
inline std::uint32_t hash32(std::uint32_t x) {
    x ^= x >> 16; x *= 0x7feb352du;
    x ^= x >> 15; x *= 0x846ca68bu;
    x ^= x >> 16;
    return x;
}
// Four random bits per block from (seed, step, block position): no shared
// state, same result whatever the order of computation.
inline std::uint32_t rowSalt(std::uint32_t stepSalt, std::uint32_t y) { return hash32(stepSalt ^ (y * 0x9e3779b9u)); }
inline unsigned blockDraw(std::uint32_t salt, std::uint32_t x) { return hash32(salt + x) & 15u; }

} // namespace sbx::multiscale
