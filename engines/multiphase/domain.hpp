#pragma once
#include "sbx_interne.h"
#include "volumes.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <vector>

namespace multi {
struct Vec {
    double x = 0, y = 0;
    Vec &operator+=(Vec b) {
        x += b.x;
        y += b.y;
        return *this;
    }
    Vec &operator-=(Vec b) {
        x -= b.x;
        y -= b.y;
        return *this;
    }
};
inline Vec operator+(Vec a, Vec b) { return {a.x + b.x, a.y + b.y}; }
inline Vec operator-(Vec a, Vec b) { return {a.x - b.x, a.y - b.y}; }
inline Vec operator*(Vec a, double s) { return {a.x * s, a.y * s}; }
inline Vec operator/(Vec a, double s) { return {a.x / s, a.y / s}; }
inline double dot(Vec a, Vec b) { return a.x * b.x + a.y * b.y; }
inline double norm(Vec a) { return std::sqrt(dot(a, a)); }
inline double unit(double f) { return std::clamp(f, 0., 1.); }
constexpr double pi = 3.14159265358979323846;

// A unit of volume is one source pixel, subdivided for conservative face fluxes.
constexpr int64_t quantum = 65536;
struct Budget {
    int64_t water = 0, sand = 0;
    double energy = 0, kinetic = 0, potential = 0, elastic = 0, thermal = 0;
};
struct Content {
    int count[4]{};
    double temperature[4]{};
    Vec centre[4]{};
};

class Domain {
  public:
    int width, height, nx, ny;
    double dx, dy, area;
    bool hasRock = false;
    std::vector<uint8_t> rock;
    std::vector<Content> initial;
    sbx::DeplacementVolume displacement;
    std::vector<int> destination;
    std::vector<int> bodyPixels;
    std::vector<int> lastMoved;
    std::vector<uint8_t> remapCell;
    bool boundaries() const { return hasRock || !displacement.volume.pixels().empty(); }
    bool body(int i) const { return displacement.volume.contient(i); }
    bool blocked(int i) const { return rock[i] || body(i); }
    double occupiedFraction(int k) const { return bodyPixels.empty() ? 0. : bodyPixels[k] / area; }

    template <class Read, class Validate> bool occupy(const SbxBande *spans, int n, Read read, Validate validate) {
        if (!displacement.preparer(width, height, spans, n, read, [&](int i) { return rock[i] != 0; }, validate))
            return false;
        if (!displacement.change) return true;
        if (destination.empty()) destination.resize(rock.size(), -1);
        if (bodyPixels.empty()) bodyPixels.resize(initial.size());
        for (int p : lastMoved)
            destination[p] = -1;
        lastMoved.clear();
        remapCell.assign(initial.size(), 0);
        for (int p : displacement.volume.sorties) {
            destination[p] = -1;
            --bodyPixels[index(position(p % width, p / width))];
        }
        for (int p : displacement.volume.entrees) {
            destination[p] = -2;  // newly swept, still reachable before the move
            lastMoved.push_back(p);
            ++bodyPixels[index(position(p % width, p / width))];
        }
        for (auto [from, to] : displacement.mouvements) {
            destination[from] = to;
            lastMoved.push_back(from);
            remapCell[index(position(from % width, from / width))] = 1;
        }
        return true;
    }
    // A native marker may cover part of a newly closed pixel even below its
    // display threshold. In that case project it to an open side of this body.
    int freePixel(int source) {
        if (!body(source)) return source;
        if (destination[source] >= 0 && !blocked(destination[source])) return destination[source];
        auto &search = displacement;
        if (++search.passage == 0) {
            std::fill(search.visite.begin(), search.visite.end(), 0);
            ++search.passage;
        }
        search.file.assign(1, source);
        search.visite[source] = search.passage;
        for (size_t j = 0; j < search.file.size(); ++j) {
            int target = -1;
            neighbors4(search.file[j], [&](int p) {
                if (target >= 0 || rock[p] || search.visite[p] == search.passage) return;
                search.visite[p] = search.passage;
                if (!body(p))
                    target = p;
                else if (destination[p] == -2)
                    search.file.push_back(p);
                else if (destination[p] >= 0 && !blocked(destination[p]))
                    target = destination[p];
            });
            if (target >= 0) {
                destination[source] = target;
                return target;
            }
        }
        return -1;
    }
    int transport(int from) {
        return destination[from] >= 0 && !blocked(destination[from]) ? destination[from] : freePixel(from);
    }
    void projectOutside(Vec &pos) {
        const int from = pixelY(pos.y) * width + pixelX(pos.x);
        const int to = transport(from);
        if (to != from && to >= 0) pos = position(to % width, to / width);
    }

    Domain(const SbxScene &s, int maxX, int maxY) : width(s.largeur), height(s.hauteur) {
        const double scale = std::max({1., double(width) / maxX, double(height) / maxY});
        nx = std::max(1, int(std::ceil(width / scale)));
        ny = std::max(1, int(std::ceil(height / scale)));
        dx = double(width) / nx;
        dy = double(height) / ny;
        area = dx * dy;
        initial.resize(nx * ny);
        rock.resize(size_t(width) * height);
        for (int y = 0; y < height; ++y)
            for (int x = 0; x < width; ++x) {
                const size_t p = size_t(y) * width + x;
                const int m = s.materiaux[p] & 3;
                const Vec pos = position(x, y);
                auto &cell = initial[index(pos)];
                ++cell.count[m];
                cell.centre[m] += pos;
                cell.temperature[m] += s.temperature ? s.temperature[p] : 200;
                rock[p] = m == SBX_ROCHE;
                hasRock |= rock[p] != 0;
            }
    }
    Vec position(int x, int y) const { return {(x + .5) / dx, (y + .5) / dy}; }
    int pixelX(double x) const { return std::clamp(int(x * dx), 0, width - 1); }
    int pixelY(double y) const { return std::clamp(int(y * dy), 0, height - 1); }
    bool solid(int x, int y) const { return blocked(y * width + x); }
    template <class F> void neighbors4(int i, F visit) const {
        const int x = i % width, y = i / width;
        if (x > 0)
            visit(i - 1);
        if (x + 1 < width)
            visit(i + 1);
        if (y > 0)
            visit(i - width);
        if (y + 1 < height)
            visit(i + width);
    }
    int index(Vec p) const { return std::clamp(int(p.x), 0, nx - 1) + nx * std::clamp(int(p.y), 0, ny - 1); }
    Vec centre(int i) const { return {i % nx + .5, i / nx + .5}; }
    double rockFill(int i) const {
        const auto &c = initial[i].count;
        return double(c[SBX_ROCHE]) / std::max(1, c[0] + c[1] + c[2] + c[3]);
    }
    template <class F> void pixelsInDisc(int x, int y, int r, F apply) const {
        const int64_t rr = int64_t(r) * r;
        for (int j = std::max(0, y - r); j <= std::min(height - 1, y + r); ++j)
            for (int i = std::max(0, x - r); i <= std::min(width - 1, x + r); ++i)
                if (int64_t(i - x) * (i - x) + int64_t(j - y) * (j - y) <= rr && !solid(i,j))
                    apply(i, j, position(i, j));
    }
    template <class F> void cellsNear(Vec p, double radius, F apply) const {
        for (int y = std::max(0, int(std::floor(p.y - radius))); y <= std::min(ny - 1, int(p.y + radius));
             ++y)
            for (int x = std::max(0, int(std::floor(p.x - radius))); x <= std::min(nx - 1, int(p.x + radius));
                 ++x)
                apply(y * nx + x);
    }
};
} // namespace multi
