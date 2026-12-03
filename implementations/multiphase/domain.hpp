#pragma once
#include "sbx_moteur.h"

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
    bool solid(int x, int y) const { return rock[size_t(y) * width + x] != 0; }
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
                if (int64_t(i - x) * (i - x) + int64_t(j - y) * (j - y) <= rr && !rock[size_t(j) * width + i])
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
