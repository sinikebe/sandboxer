#pragma once
#include "../multiphase/rigid_grains.hpp"

namespace cfd {
// Split a clipped brush into four-connected grains. Each grain has one fixture
// per maximal rectangle, so it has exactly the area and footprint that were free.
class Brush {
    struct Run {
        int x0, x1, y, parent, above = -1, fixture = -1;
    };
    std::vector<Run> runs;
    int root(int i) {
        while (i != runs[i].parent) {
            runs[i].parent = runs[runs[i].parent].parent;
            i = runs[i].parent;
        }
        return i;
    }

  public:
    void accept(int x, int y) {
        if (!runs.empty() && runs.back().y == y && runs.back().x1 == x)
            ++runs.back().x1;
        else
            runs.push_back({x, x + 1, y, int(runs.size())});
    }
    template <class F> void grains(F create) {
        int prevBegin = 0, prevEnd = 0;
        for (int begin = 0; begin < int(runs.size());) {
            int end = begin;
            while (end < int(runs.size()) && runs[end].y == runs[begin].y)
                ++end;
            int p = prevBegin;
            if (begin && runs[begin].y == runs[begin - 1].y + 1)
                for (int i = begin; i < end; ++i) {
                    auto &r = runs[i];
                    while (p < prevEnd && runs[p].x1 <= r.x0)
                        ++p;
                    for (int j = p; j < prevEnd && runs[j].x0 < r.x1; ++j) {
                        runs[root(i)].parent = root(j);
                        if (runs[j].x0 == r.x0 && runs[j].x1 == r.x1)
                            r.above = j;
                    }
                }
            prevBegin = begin;
            prevEnd = end;
            begin = end;
        }
        std::vector<std::vector<multi::PixelRect>> groups(runs.size());
        for (int i = 0; i < int(runs.size()); ++i) {
            auto &r = runs[i];
            auto &rects = groups[root(i)];
            if (r.above >= 0) {
                r.fixture = runs[r.above].fixture;
                rects[r.fixture].y1 = r.y + 1;
            } else {
                r.fixture = int(rects.size());
                rects.push_back({r.x0, r.y, r.x1, r.y + 1});
            }
        }
        for (const auto &rects : groups)
            if (!rects.empty())
                create(rects);
    }
};
// A stationary emitter must clear its previous grain before refilling those
// pixels. Otherwise subpixel motion shaves a new rigid body off its trailing edge
// each tick. Distinct outlets of a rock-clipped stroke clear independently.
class Emitter {
    struct Packet {
        const multi::Grain *grain;
        std::vector<multi::PixelRect> footprint;
    };
    int x = 0, y = 0, radius = -1, left = 0, top = 0, width = 0;
    std::vector<Packet> leaving;
    std::vector<uint8_t> reserved;

  public:
    void prepare(int cx, int cy, int r, const multi::Domain &domain) {
        if (cx != x || cy != y || r != radius)
            leaving.clear();
        x = cx;
        y = cy;
        radius = r;
        left = std::max(0, cx - r);
        top = std::max(0, cy - r);
        width = std::max(0, std::min(domain.width - 1, cx + r) - left + 1);
        const int rows = std::max(0, std::min(domain.height - 1, cy + r) - top + 1);
        reserved.assign(size_t(width) * rows, 0);
        auto clear = [&](const Packet &p) {
            for (const auto &b : p.footprint)
                for (int j = b.y0; j < b.y1; ++j)
                    for (int i = b.x0; i < b.x1; ++i)
                        if (p.grain->contains(domain.position(i, j)))
                            return false;
            return true;
        };
        leaving.erase(std::remove_if(leaving.begin(), leaving.end(), clear), leaving.end());
        for (const auto &p : leaving)
            for (const auto &b : p.footprint)
                for (int j = b.y0; j < b.y1; ++j)
                    std::fill_n(reserved.begin() + size_t(j - top) * width + (b.x0 - left), b.x1 - b.x0, 1);
    }
    bool available(int i, int j) const { return !reserved[size_t(j - top) * width + (i - left)]; }
    void emitted(const multi::Grain *grain, const std::vector<multi::PixelRect> &rects) {
        leaving.push_back({grain, rects});
    }
};
} // namespace cfd
