#pragma once
#include "points.hpp"
#include <array>
#include <iterator>
#include <utility>

namespace multi {
// Reconstruct the mass carried by the points as whole pixels. A compact tent
// kernel supplies the surface shape; the cutoff is determined independently
// for each phase and each rock-bounded region by its actual material volume.
class ParticleRaster {
    static constexpr int bins = 1024;
    int stride;
    std::vector<int> delta, region;
    std::vector<uint16_t> score;
    std::vector<std::vector<int>> regions;
    std::vector<std::vector<std::pair<int, int>>> walls;
    struct ThermalSample {
        double energy = 0, mass = 0;
    };
    std::array<std::vector<ThermalSample>, 2> heat;
    std::vector<int16_t> initialTemperature;
    std::vector<uint8_t> initialHumidity;
    std::vector<uint8_t> freshlyPainted;
    bool initial = true, brushUsed = false;

    void geometry(const multi::Domain &d) {
        if (!d.boundaries())
            return;
        walls.resize(d.height);
        for (int y = 0; y < d.height; ++y)
            for (int x = 0; x < d.width;) {
                if (!d.solid(x, y)) {
                    ++x;
                    continue;
                }
                int left = x++;
                while (x < d.width && d.solid(x, y))
                    ++x;
                walls[y].emplace_back(left, x);
            }
        region.assign(material.size(), -1);
        for (int start = 0; start < int(region.size()); ++start) {
            if (d.blocked(start) || region[start] >= 0)
                continue;
            const int id = int(regions.size());
            auto &cells = regions.emplace_back();
            region[start] = id;
            cells.push_back(start);
            for (size_t j = 0; j < cells.size(); ++j) {
                d.neighbors4(cells[j], [&](int n) {
                    if (region[n] < 0 && !d.blocked(n)) {
                        region[n] = id;
                        cells.push_back(n);
                    }
                });
            }
        }
        // In the usual single-room scene, scan contiguous memory instead.
        if (regions.size() <= 1) {
            regions.clear();
            std::vector<int>().swap(region);
        }
    }

    // Add an arithmetic progression to [first,last] in a row of second differences.
    static void ramp(int *row, int first, int last, int value, int slope) {
        if (first > last)
            return;
        const int end = value + (last - first) * slope;
        row[first] += value;
        row[first + 1] += slope - value;
        row[last + 1] -= end + slope;
        row[last + 2] += end;
    }
    template <class P> void splat(const multi::Domain &d, const P &p) {
        const double px = p.pos.x * d.dx - .5, py = p.pos.y * d.dy - .5;
        const int cx = d.pixelX(p.pos.x), cy = d.pixelY(p.pos.y);
        // Keep small, isolated brush deposits visible at their material area.
        const double scale = std::min(1., std::sqrt(4. * p.pixels / d.area));
        const double rx = std::max(1., d.dx * scale), ry = std::max(1., d.dy * scale);
        const int pivot = std::clamp(int(std::floor(px)), 0, d.width - 1);
        const int first = std::max(0, int(std::ceil(px - rx))), last = std::min(d.width - 1, int(px + rx));
        const double amplitude = 8192. * p.pixels / (rx * rx * ry);
        auto line = [&](int y) {
            int left = first, right = last;
            if (d.boundaries() && !walls[y].empty()) {
                const auto &ranges = walls[y];
                auto wall = std::lower_bound(ranges.begin(), ranges.end(), cx,
                                             [](const auto &w, int x) { return w.second <= x; });
                if (wall != ranges.end()) {
                    if (wall->first <= cx)
                        return false;
                    right = std::min(right, wall->first - 1);
                }
                if (wall != ranges.begin())
                    left = std::max(left, std::prev(wall)->second);
            }
            const double a = amplitude * std::max(0., 1. - std::abs(y - py) / ry);
            const int slope = int(std::lround(a));
            int *row = delta.data() + size_t(y) * stride;
            ramp(row, left, std::min(pivot, right), int(std::lround(a * (rx + left - px))), slope);
            const int split = std::max(left, pivot + 1);
            ramp(row, split, right, int(std::lround(a * (rx + px - split))), -slope);
            return true;
        };
        for (int y = cy; y >= 0 && y > py - ry; --y)
            if (!line(y))
                break;
        for (int y = cy + 1; y < d.height && y < py + ry; ++y)
            if (!line(y))
                break;
    }
    template <class Scan> void assign(const multi::Domain &d, int mat, int want, Scan scan) {
        if (!want)
            return;
        std::array<int, bins> histogram{};
        scan([&](int i) {
            if (material[i] == SBX_AIR)
                ++histogram[score[i]];
        });
        int cut = bins - 1;
        while (cut > 0 && want > histogram[cut])
            want -= histogram[cut--];
        scan([&](int i) {
            if (material[i] != SBX_AIR || !score[i])
                return;
            if (score[i] > cut || (score[i] == cut && want > 0)) {
                if (score[i] == cut)
                    --want;
                material[i] = uint8_t(mat);
            }
        });
        if (cut || !want)
            return;
        // A compressed cluster, or water mixed with dense sand, may carry
        // more pixels than its kernel covers. Fill the nearest free pixels
        // by distance through the open geometry.
        constexpr uint16_t visited = bins;
        std::vector<int> front;
        scan([&](int i) {
            if (!d.blocked(i) && score[i]) {
                score[i] = visited;
                front.push_back(i);
            }
        });
        for (size_t j = 0; j < front.size() && want; ++j)
            d.neighbors4(front[j], [&](int n) {
                if (!want || d.blocked(n) || score[n] == visited)
                    return;
                score[n] = visited;
                front.push_back(n);
                if (material[n] == SBX_AIR) {
                    material[n] = uint8_t(mat);
                    --want;
                }
            });
    }

  public:
    void updateGeometry(const Domain& d) {
        walls.clear(); regions.clear(); region.clear();
        geometry(d);
    }
    std::vector<uint8_t> material;
    ParticleRaster(const multi::Domain &d, const SbxScene &s)
        : stride(d.width + 2), material(s.materiaux, s.materiaux + d.rock.size()) {
        geometry(d);
        if (s.temperature)
            initialTemperature.assign(s.temperature, s.temperature + material.size());
        if (s.humidite)
            initialHumidity.assign(s.humidite, s.humidite + material.size());
        for (auto &v : heat)
            v.resize(d.nx * d.ny);
    }

    int compartment(const multi::Domain &d, multi::Vec p) const {
        return region.empty() ? 0 : region[d.pixelY(p.y) * d.width + d.pixelX(p.x)];
    }
    size_t compartmentCount() const { return std::max<size_t>(1, regions.size()); }

    void beginFrame(const multi::Domain &d) {
        if (initial) {
            std::vector<int16_t>().swap(initialTemperature);
            std::vector<uint8_t>().swap(initialHumidity);
            initial = false;
        }
        if (brushUsed) {
            std::fill(freshlyPainted.begin(), freshlyPainted.end(), 0);
            brushUsed = false;
        }
        for (size_t i = 0; i < material.size(); ++i)
            material[i] = d.body(int(i)) ? SBX_CORPS : d.rock[i] ? SBX_ROCHE : SBX_AIR;
    }
    template <class Points, class Thermal>
    void reconstructPhase(const multi::Domain &d, int f, const Points &points, Thermal thermal) {
        if (points.empty())
            return;
        delta.assign(size_t(stride) * d.height, 0);
        score.resize(material.size());
        std::fill(heat[f].begin(), heat[f].end(), ThermalSample{});
        // A PIC marker may contain a fraction of a source pixel after water
        // enters sand pores. Round once per connected compartment.
        std::vector<double> target(compartmentCount());
        for (const auto &p : points) {
            const int id = compartment(d, p.pos);
            if (id < 0)
                continue;
            target[id] += p.pixels;
            splat(d, p);
            auto &t = heat[f][d.index(p.pos)];
            t.energy += thermal(p);
            t.mass += p.mass;
        }
        for (int y = 0; y < d.height; ++y) {
            int slope = 0, value = 0;
            for (int x = 0; x < d.width; ++x) {
                slope += delta[size_t(y) * stride + x];
                value += slope;
                score[size_t(y) * d.width + x] = uint16_t(std::clamp(value / 16, 0, bins - 1));
            }
        }
        const int mat = f ? SBX_SABLE : SBX_EAU;
        if (regions.empty())
            assign(d, mat, int(std::lround(target[0])), [&](auto visit) {
                for (int i = int(material.size()) - 1; i >= 0; --i)
                    visit(i);
            });
        else
            for (size_t k = 0; k < regions.size(); ++k)
                assign(d, mat, int(std::lround(target[k])), [&](auto visit) {
                    for (int i : regions[k])
                        visit(i);
                });
    }
    template <class Phases> void reconstruct(const multi::Domain &d, const Phases &points) {
        beginFrame(d);
        for (int f : {1, 0})
            reconstructPhase(d, f, points[f], [](const auto &p) { return p.thermal; });
    }

    SbxPixel inspect(const multi::Domain &d, int x, int y) const {
        const auto i = size_t(y) * d.width + x;
        const uint8_t m = material[i];
        if (brushUsed && freshlyPainted[i])
            return {m, 1, int16_t(m == SBX_SABLE ? 220 : 180), 0};
        if (initial)
            return {m, int(m == SBX_EAU || m == SBX_SABLE),
                    int16_t(initialTemperature.empty() ? 200 : initialTemperature[i]),
                    uint8_t(initialHumidity.empty() ? 0 : initialHumidity[i])};
        if (m != SBX_EAU && m != SBX_SABLE)
            return {m, 0, 0, 0};
        double energy = 0, mass = 0;
        multi::cic(d, d.position(x, y), [&](int k, double w, multi::Vec) {
            const auto &t = heat[m == SBX_SABLE][k];
            energy += w * t.energy;
            mass += w * t.mass;
        });
        return {m, 1, int16_t(std::clamp(mass ? energy / mass : 200., -32768., 32767.)), 0};
    }

    void paint(int k, int mat) {
        if (freshlyPainted.empty())
            freshlyPainted.resize(material.size());
        material[k] = uint8_t(mat);
        freshlyPainted[k] = 1;
        brushUsed = true;
    }

    template <class Add> void deposit(const multi::Domain &d, int x, int y, int r, int mat, Add add) {
        // A run belongs to one open interval. A brush straddling a thin wall
        // puts distinct points on its two sides.
        std::vector<int> accepted;
        d.pixelsInDisc(x, y, r, [&](int i, int j, multi::Vec) {
            int k = j * d.width + i;
            if (material[k] == SBX_AIR)
                accepted.push_back(k);
        });
        if (accepted.empty())
            return;
        if (freshlyPainted.empty())
            freshlyPainted.resize(material.size());
        // Commit each batch only after its physical marker was created.
        auto emit = [&](size_t first, size_t end, multi::Vec center) {
            add(center, int(end - first));
            for (size_t n = first; n < end; ++n)
                paint(accepted[n], mat);
        };
        if (2. * r <= std::min(d.dx, d.dy)) {
            const int left = std::max(0, x - r), right = std::min(d.width - 1, x + r);
            bool clear = true;
            if (d.boundaries())
                for (int j = std::max(0, y - r); j <= std::min(d.height - 1, y + r) && clear; ++j)
                    for (auto wall : walls[j])
                        if (wall.first <= right && wall.second > left) {
                            clear = false;
                            break;
                        }
            if (clear) {
                multi::Vec sum{};
                for (int i : accepted)
                    sum += d.position(i % d.width, i / d.width);
                emit(0, accepted.size(), sum / double(accepted.size()));
                return;
            }
        }
        for (size_t first = 0; first < accepted.size();) {
            size_t end = first + 1;
            const int start = accepted[first], row = start / d.width;
            while (end < accepted.size() && accepted[end] == accepted[end - 1] + 1 &&
                   accepted[end] / d.width == row &&
                   d.index(d.position(accepted[end] % d.width, row)) ==
                       d.index(d.position(start % d.width, row)))
                ++end;
            emit(first, end,
                 (d.position(start % d.width, row) + d.position(accepted[end - 1] % d.width, row)) * .5);
            first = end;
        }
    }
};
} // namespace multi
