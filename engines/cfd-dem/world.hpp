#pragma once
#include <stdexcept>
#include <numeric>
#include "../multiphase/wake.hpp"
#include "../multiphase/grain_brush.hpp"
#include "grain_geometry.hpp"
#include "../multiphase/fluid_grid.hpp"

namespace cfd {
using multi::Vec;
struct Fluid {
    int64_t amount = 0;
    Vec momentum{};
    double energy = 0;
};

// Cell-centred, weakly compressible finite volumes. Liquid volume is advected
// at faces in integer quanta. Ambient air fixes the free-surface pressure.
class World {
    static constexpr double dt = .18;

  public:
    multi::Domain domain;

  private:
    // A unit of length is one native mesh cell. Scale the acceleration and
    // wave speeds so a change of mesh preserves travel time across the scene.
    const double gravity, bulk, maxSpeed;
    const bool averaged;
    b2World contacts;
    multi::Grains solid;
    multi::Emitter emitter;
    // Until the first integration, the editor shows the supplied pixel contour
    // and temperature. After integration each coarse grain has a rigid outline.
    std::vector<uint8_t> sourceMaterial;
    std::vector<int16_t> sourceTemperature;
    mutable bool needsIndex = true;
    void indexGrains() const {
        if (needsIndex) {
            solid.reindex();
            needsIndex = false;
        }
    }
    multi::FluidGrid grid;
    std::vector<Fluid> water, change;
    static constexpr int layers = 4;
    std::vector<std::array<double, layers>> pores;
    std::vector<double> open, pressure, hydrostatic, liquidFraction, depth;
    std::vector<Vec> speed, cutGradient;
    double mass(int64_t v) const { return double(v) / (multi::quantum * domain.area); }
    double potential(double y) const { return gravity * (domain.ny - y); }
    void put(int k, int64_t count, double t) {
        water[k].amount += count * multi::quantum;
        water[k].energy += mass(count * multi::quantum) * (t + potential(grid.centreY(k)));
    }
    void subtractGrain(int k, Polygon part) {
        const auto &p = grid.patches[k];
        part.clip(0, p.x0 / domain.dx, 1);
        part.clip(0, p.x1 / domain.dx, -1);
        part.clip(1, p.y0 / domain.dy, 1);
        part.clip(1, p.y1 / domain.dy, -1);
        if (part.count < 3)
            return;
        const double bottom = p.y1 / domain.dy, band = (p.y1 - p.y0) / (domain.dy * layers);
        double volume = part.area();
        for (int layer = layers - 1; layer > 0 && volume > 0; --layer) {
            part.clip(1, bottom - (layers - layer) * band, -1);
            const double above = part.area();
            pores[k][layer] -= volume - above;
            volume = above;
        }
        pores[k][0] -= volume;
    }
    void displace(const b2Fixture &fixture) {
        const Polygon shape(fixture);
        Vec low = shape.v[0], high = low;
        for (int i = 1; i < shape.count; ++i) {
            low = {std::min(low.x, shape.v[i].x), std::min(low.y, shape.v[i].y)};
            high = {std::max(high.x, shape.v[i].x), std::max(high.y, shape.v[i].y)};
        }
        const int first = domain.index(low), last = domain.index(high);
        for (int y = first / domain.nx; y <= last / domain.nx; ++y)
            for (int x = first % domain.nx; x <= last % domain.nx; ++x) {
                const int base = y * domain.nx + x;
                for (int k = grid.begin(base); k < grid.end(base); ++k)
                    subtractGrain(k, shape);
            }
    }
    void geometry(bool advanceWetting = false) {
        for (int k = 0; k < grid.size(); ++k)
            pores[k].fill(grid.patches[k].area / layers);
        solid.forEach([&](const multi::Grain &grain) {
            for (auto *f = grain.body->GetFixtureList(); f; f = f->GetNext())
                displace(*f);
        });
        for (int k = 0; k < grid.size(); ++k) {
            open[k] = 0;
            for (double &pore : pores[k]) {
                pore = std::max(0., pore);
                open[k] += pore;
            }
            open[k] = std::max(open[k], 1e-9 * grid.patches[k].area);
        }
        for (int k = 0; k < grid.size(); ++k)
            fluidState(k);
        if (advanceWetting) absorb();
        // Integrate the water column along open vertical faces. The horizontal
        // Riemann solve can then see a dam's head without waiting for bulk
        // compression to travel to the bed. A dry gap cuts the column.
        std::fill(hydrostatic.begin(), hydrostatic.end(), 0.);
        for (const auto &f : grid.faces) {
            if (!f.normal.y || liquidFraction[f.b] < 1. || !water[f.a].amount)
                continue;
            const auto &p = grid.patches[f.a];
            const double height = (p.y1 - p.y0) / domain.dy;
            hydrostatic[f.b] += f.shareB * (hydrostatic[f.a] + gravity * height * liquidFraction[f.a]);
        }
        for (int k = 0; k < grid.size(); ++k) {
            const auto &p = grid.patches[k];
            hydrostatic[k] += .5 * gravity * (p.y1 - p.y0) / domain.dy * liquidFraction[k];
        }
        if (averaged && solid.size()) {
            std::fill(cutGradient.begin(), cutGradient.end(), Vec{});
            for (const auto &f : grid.faces) {
                const Vec delta = f.normal * (.5 * (pressure[f.b] - pressure[f.a]) * f.invDistance);
                cutGradient[f.a] += delta * f.shareA;
                cutGradient[f.b] += delta * f.shareB;
            }
        }
    }
    void fluidState(int k) {
        const double m = mass(water[k].amount);
        liquidFraction[k] = multi::unit(m / open[k]);
        depth[k] = wetDepth(k, m);
        // Volume-averaged stress. In a nearly closed pore only its open area
        // transmits the pore pressure to the surrounding control volume.
        pressure[k] = bulk * std::max(0., m - open[k]) / grid.patches[k].area;
        speed[k] = m > 0 ? water[k].momentum / m : Vec{};
    }
    // Horizontal layers reconstruct the free surface inside each cut volume.
    // Only the water touching the aperture or reaching it during the sweep can leave.
    double wetDepth(int k, double amount) const {
        if (amount <= 0)
            return 0.;
        if (amount >= open[k])
            return 1.;
        for (int layer = layers - 1; layer >= 0; --layer) {
            const double pore = pores[k][layer];
            if (amount <= pore && pore > 0)
                return (layers - 1 - layer + amount / pore) / layers;
            amount -= pore;
        }
        return 1.;
    }
    double wetSide(int k, int neighbor) const {
        const auto &p = grid.patches[k], &q = grid.patches[neighbor];
        const double yt = std::max(p.y0, q.y0), yb = std::min(p.y1, q.y1);
        const double surface = p.y1 - depth[k] * (p.y1 - p.y0);
        return multi::unit((yb - std::max(yt, surface)) / (yb - yt));
    }
    void face(int i, int j, Vec normal, double h, double aperture, double shareI, double shareJ) {
        const double impedance = std::sqrt(bulk); // reference density is one
        const double pressureI = normal.x ? std::max(hydrostatic[i], pressure[i]) : pressure[i];
        const double pressureJ = normal.x ? std::max(hydrostatic[j], pressure[j]) : pressure[j];
        const double head = normal.x ? 0.
                                     : gravity * (grid.centreY(j) - grid.centreY(i)) *
                                           std::min(liquidFraction[i], liquidFraction[j]);
        const double jump = pressureI - pressureJ + head;
        const double u = .5 * multi::dot(speed[i] + speed[j], normal) + (.5 * jump / impedance);
        const int from = u >= 0 ? i : j;
        const int to = u >= 0 ? j : i;
        const auto &donor = water[from];
        if (donor.amount) {
            // Faces on the same side share its outflow budget.
            double swept = h * aperture * std::abs(u) / open[from];
            if (swept > 0) {
                const double fill = liquidFraction[from];
                double covered;
                if (normal.x)
                    covered = wetSide(from, to);
                else {
                    const auto &p = grid.patches[from];
                    const double reach = std::abs(u) * h * domain.dy / (p.y1 - p.y0);
                    covered = u < 0 ? multi::unit((depth[from] + reach - 1.) / reach)
                                    : std::min(1., depth[from] / reach);
                }
                swept *= covered / fill;
            }
            const double fraction = std::min(.23 * (u >= 0 ? shareI : shareJ), swept);
            const auto sent = int64_t(std::floor(donor.amount * fraction));
            const double n = double(sent) / donor.amount;
            change[from].amount -= sent;
            change[to].amount += sent;
            const Vec impulse = donor.momentum * n;
            change[from].momentum -= impulse;
            change[to].momentum += impulse;
            const double e = donor.energy * n;
            change[from].energy -= e;
            change[to].energy += e;
        }
        double p = .5 * (pressureI + pressureJ) * aperture;
        // Acoustic upwinding damps unresolved pressure waves. Integrate the
        // stationary wall reaction on the solid remainder of a cut face.
        if (water[i].amount && water[j].amount) {
            const double contact =
                normal.x ? std::min(wetSide(i, j), wetSide(j, i)) : (liquidFraction[j] == 1. ? 1. : 0.);
            p += .5 * impedance * multi::dot(speed[i] - speed[j], normal) * aperture;
            p = std::max(0., p) * contact;
        } else
            p = 0;
        change[i].momentum += normal * ((pressureI * aperture - p) * h);
        change[j].momentum -= normal * ((pressureJ * aperture - p) * h);
        change[i].energy -= p * u * h;
        change[j].energy += p * u * h;
    }
    void exchange(multi::Grain &grain, int k, Vec impulse, Vec point) {
        if (!impulse.x && !impulse.y)
            return;
        const double m = mass(water[k].amount);
        const Vec u = vector(grain.body->GetLinearVelocityFromWorldPoint(vector(point)));
        const double work = multi::dot(impulse, (water[k].momentum / m + u) * .5);
        grain.body->ApplyLinearImpulse(vector(impulse), vector(point), true);
        water[k].momentum -= impulse;
        grain.energy += work;
        water[k].energy -= work;
    }
    void volumeDrag(multi::Grain &a, const b2Fixture &fixture) {
        const auto &shape = *static_cast<const b2PolygonShape *>(fixture.GetShape());
        const Vec pos = vector(a.body->GetWorldPoint(shape.m_centroid));
        // A clipped brush grain can wrap around a corner. Sample each convex
        // part on its own side, even when the body's centroid lies in rock.
        const double total = (1. - a.compaction) * a.pixels / domain.area;
        const double volume =
            fixture.GetNext() || &fixture != a.body->GetFixtureList() ? Polygon(fixture).area() : total;
        const double diameter = 2 * std::sqrt(total / multi::pi);
        multi::cic(domain, pos, [&](int base, double weight, Vec) {
            grid.nearbyPatches(base, pos, [&](int k, double area) {
                const double m = mass(water[k].amount);
                if (m <= 1e-10 || weight <= 0)
                    return;
                const double eps = std::max(.18, open[k] / area), wet = liquidFraction[k];
                const Vec relative =
                    water[k].momentum / m - vector(a.body->GetLinearVelocityFromWorldPoint(vector(pos)));
                const double share = weight * area * wet * volume;
                const double beta = share * (150 * .015 * (1 - eps) / (eps * diameter * diameter) +
                                             1.75 * multi::norm(relative) / (eps * diameter));
                const Vec impulse = (relative * (dt * beta) - cutGradient[k] * (dt * share)) /
                                    (1 + dt * beta * (1 / a.mass + 1 / m));
                exchange(a, k, impulse, pos);
            });
        });
    }
    template <class Sample>
    void wetBoundary(multi::Grain &a, const b2Fixture &fixture, Sample sample) {
        const Polygon shape(fixture);
        double perimeter = 0;
        for (int i = 0; i < shape.count; ++i)
            perimeter += multi::norm(shape.v[(i + 1) % shape.count] - shape.v[i]);
        const double volume = shape.area();
        for (int i = 0; i < shape.count; ++i) {
            const Vec start = shape.v[i], edge = shape.v[(i + 1) % shape.count] - start;
            const double length = multi::norm(edge);
            const Vec normal{edge.y / length, -edge.x / length};
            const int samples = std::max(1, int(std::ceil(length)));
            const double arc = length / samples;
            for (int j = 0; j < samples; ++j) {
                const Vec point = start + edge * ((j + .5) / samples);
                const Vec marker = point + normal * .15;
                if (marker.x < 0 || marker.y < 0 || marker.x >= domain.nx || marker.y >= domain.ny)
                    continue;
                const int k = grid.at(marker);
                if (k < 0 || !water[k].amount || !grid.visible(point, marker))
                    continue;
                bool internal = false;
                for (auto *f = a.body->GetFixtureList(); f; f = f->GetNext())
                    if (f != &fixture && f->TestPoint(vector(point + normal * 1e-5))) {
                        internal = true;
                        break;
                    }
                if (internal)
                    continue;
                const auto &p = grid.patches[k];
                const double surface = p.y1 - depth[k] * (p.y1 - p.y0);
                if (marker.y * domain.dy < surface)
                    continue;
                sample(k, point, normal, arc, volume * arc / perimeter);
            }
        }
    }
    void couple(multi::Grain &a, const b2Fixture &fixture) {
        // Integrate the pressure and drag on the grain's actual wetted boundary.
        wetBoundary(a, fixture, [&](int k, Vec point, Vec normal, double arc, double volumeShare) {
            const double m = mass(water[k].amount);
            const Vec relative =
                water[k].momentum / m - vector(a.body->GetLinearVelocityFromWorldPoint(vector(point)));
            // Normal form drag and tangential shear act on the wetted perimeter.
            // The submerged share displaces water and receives Archimedes' force.
            // A backward-Euler contact uses the reduced mass of the pair.
            const double un = multi::dot(relative, normal);
            const double drag = dt * arc * (.10 + std::abs(un));
            const Vec slip = relative * .35 + normal * (.65 * un);
            const Vec impulse = slip * (drag / (1 + drag * (1 / a.mass + 1 / m))) +
                                Vec{0, -dt * gravity * std::min(m, volumeShare)};
            exchange(a, k, impulse, point);
        });
    }
    void absorb() {
        solid.beginWetting(gravity, [&](Vec a, Vec b) { return grid.visible(a, b); });
        solid.forEach([&](multi::Grain &g) {
            if (!g.intakeLeft) return;
            for (auto *f = g.body->GetFixtureList(); f; f = f->GetNext()) {
                const Vec centre = multi::grainFixtureCentre(*f);
                wetBoundary(g, *f, [&](int k, Vec point, Vec, double, double volumeShare) {
                    // Integrate uptake over the wetted fraction of this grain.
                    const auto rate = int64_t(std::ceil(volumeShare * domain.area * multi::quantum / 64.));
                    auto &donor = water[k];
                    const auto q = std::min({rate, g.intakeLeft, donor.amount});
                    if (!q || !grid.visible(point, centre)) return;
                    const double share = double(q) / donor.amount;
                    const Vec momentum = donor.momentum * share;
                    const double energy = donor.energy * share;
                    const double dm = mass(q);
                    if (!solid.absorbVolume(g, q, dm, energy, momentum / dm, grid.centreY(k), gravity))
                        return;
                    donor.amount -= q;
                    donor.momentum -= momentum;
                    donor.energy -= energy;
                    fluidState(k);
                });
            }
        });
    }
    void advanceFluid() {
        const int ticks = 1 << (grid.schedule.size() - 1);
        for (int tick = 0; tick < ticks; ++tick) {
            for (size_t l = 0; l < grid.schedule.size(); ++l) {
                if (tick % (ticks >> l))
                    continue;
                const double h = dt / (1 << l);
                for (int index : grid.schedule[l].faces) {
                    const auto &f = grid.faces[index];
                    const double pore =
                        std::min(open[f.a] / grid.patches[f.a].area, open[f.b] / grid.patches[f.b].area);
                    face(f.a, f.b, f.normal, h, pore * f.length, f.shareA, f.shareB);
                }
            }
            for (size_t l = 0; l < grid.schedule.size(); ++l) {
                if (tick % (ticks >> l))
                    continue;
                const double h = dt / (1 << l);
                for (int k : grid.schedule[l].cells)
                    integrate(k, h);
            }
        }
    }
    void integrate(int k, double h) {
        auto &w = water[k];
        const auto &v = change[k];
        w.amount += v.amount;
        w.energy += v.energy;
        w.momentum += v.momentum;
        change[k] = {};
        const double m = mass(w.amount);
        if (m <= 0) {
            w.momentum = {};
            fluidState(k);
            return;
        }
        w.momentum.y += gravity * h * m;
        // Depth-averaged wall friction damps the long-wave seiche of an enclosed basin.
        w.momentum = w.momentum / (1 + .028 * h);
        const unsigned sides = grid.patches[k].sides;
        if ((!(sides & multi::FluidGrid::left) && w.momentum.x < 0) ||
            (!(sides & multi::FluidGrid::right) && w.momentum.x > 0))
            w.momentum.x = 0;
        if ((!(sides & multi::FluidGrid::top) && w.momentum.y < 0) ||
            (!(sides & multi::FluidGrid::bottom) && w.momentum.y > 0))
            w.momentum.y = 0;
        // Velocity ceiling sets the advective CFL. Mechanical energy removed
        // by the limiter is retained in the cell's internal energy.
        const double vnorm = multi::norm(w.momentum);
        if (vnorm > maxSpeed * m)
            w.momentum = w.momentum * (maxSpeed * m / vnorm);
        fluidState(k);
    }
    double surface(int k) const {
        const auto &p = grid.patches[k];
        return p.y1 - depth[k] * (p.y1 - p.y0);
    }
    bool subpixelWater(int p) const {
        const int y = p / domain.width, k = grid.at(p % domain.width, y);
        if (k < 0 || !water[k].amount) return false;
        const double top = surface(k);
        return y + 1. > top && y + .5 < top;
    }

  public:
    World(const SbxScene &s, const int *settings)
        : domain(s, settings && settings[0] ? 48 : 112, settings && settings[0] ? 28 : 64),
          gravity(.055 * domain.ny / 27.), bulk(10. * (domain.ny / 27.) * (domain.ny / 27.)),
          maxSpeed(2. * domain.ny / 27.), averaged(settings && settings[0]), contacts({0, float(gravity)}),
          solid(domain, contacts, s.graine, 0, (s.interactions & SBX_ABSORPTION) != 0,
                (s.interactions & SBX_EMPREINTES) != 0),
          grid(domain, dt * (std::sqrt(bulk) + maxSpeed)),
          water(grid.size()), change(water.size()), pores(water.size()), open(water.size()),
          pressure(water.size()), hydrostatic(water.size()), liquidFraction(water.size()),
          depth(water.size()), speed(water.size()), cutGradient(averaged ? water.size() : 0) {
        // A very shallow mesh has weak gravity in cell units. An unsupported
        // grain must gain more than the sleep velocity before Box2D may put it to sleep.
        contacts.SetAllowSleeping(gravity * b2_timeToSleep > b2_linearSleepTolerance);
        multi::RockLayout rock(domain);
        solid.addWalls(rock);
        solid.load(s, rock, gravity, averaged ? 1 : 2, averaged ? 4 : 3);
        sourceMaterial.assign(s.materiaux, s.materiaux + domain.rock.size());
        if (s.temperature)
            sourceTemperature.assign(s.temperature, s.temperature + sourceMaterial.size());
        for (int y = 0; y < domain.height; ++y)
            for (int x = 0; x < domain.width; ++x) {
                const size_t p = size_t(y) * domain.width + x;
                if ((s.materiaux[p] & 3) == SBX_EAU)
                    put(grid.at(x, y), 1, s.temperature ? s.temperature[p] : 200);
            }
        geometry();
    }
    int displacementMaterial(int p) const {
        const int material = pixel(p % domain.width, p / domain.width).materiau;
        // A squeezed film needs an exit even when it is too thin to draw.
        if (material == SBX_AIR && sourceMaterial.empty() &&
            domain.displacement.volume.mobileSeul(p) && subpixelWater(p))
            return SBX_EAU;
        return material;
    }
    bool canOccupy(bool projected) const {
        // A film thinner than a display pixel still carries native water. The
        // geometry transaction must reserve its actual volume before remeshing.
        const auto &volume = domain.displacement.volume;
        if (projected && (!sourceMaterial.empty() ||
                          std::none_of(volume.entrees.begin(), volume.entrees.end(),
                                       [&](int p) { return subpixelWater(p); })))
            return true;

        // Join the old control volumes through open faces and through any
        // pixels released by the same move. Unchanged walls separate budgets.
        const int patches = grid.size();
        std::vector<int> parent(patches + volume.sorties.size());
        std::iota(parent.begin(), parent.end(), 0);
        auto root = [&](int k) {
            while (parent[k] != k) {
                parent[k] = parent[parent[k]];
                k = parent[k];
            }
            return k;
        };
        for (const auto &f : grid.faces)
            parent[root(f.a)] = root(f.b);
        auto nodeAt = [&](int p) {
            const int patch = grid.at(p % domain.width, p / domain.width);
            if (patch >= 0) return patch;
            const auto it = std::lower_bound(volume.sorties.begin(), volume.sorties.end(), p);
            return it != volume.sorties.end() && *it == p ? patches + int(it - volume.sorties.begin()) : -1;
        };
        for (size_t j = 0; j < volume.sorties.size(); ++j) {
            const int node = patches + int(j);
            domain.neighbors4(volume.sorties[j], [&](int p) {
                const int next = nodeAt(p);
                if (next >= 0) parent[root(node)] = root(next);
            });
        }
        // The projection can open a path through the moving silhouette for
        // water trapped between two actors. Remeshing follows that same transfer.
        for (auto [from, to] : domain.displacement.mouvements) {
            if (!volume.mobileSeul(from) || displacementMaterial(from) != SBX_EAU) continue;
            const int source = nodeAt(from), target = nodeAt(to);
            if (source >= 0 && target >= 0) parent[root(source)] = root(target);
        }
        std::vector<int64_t> remaining(parent.size());
        for (int k = 0; k < patches; ++k) {
            const auto &r = grid.patches[k];
            remaining[root(k)] += (r.x1 - r.x0) * int64_t(r.y1 - r.y0) * multi::quantum - water[k].amount;
        }
        solid.visit([&](Vec pos, int64_t pixels) {
            const int k = grid.at(domain.pixelX(pos.x), domain.pixelY(pos.y));
            if (k >= 0) remaining[root(k)] -= pixels * multi::quantum;
        });
        for (int k = patches; k < int(parent.size()); ++k)
            remaining[root(k)] += multi::quantum;
        for (int p : volume.entrees) {
            const int k = root(grid.at(p % domain.width, p / domain.width));
            remaining[k] -= multi::quantum;
            if (remaining[k] < 0) return false;
        }
        return true;
    }
    void updateBodies() {
        solid.updateBodies(domain, gravity);
        needsIndex = true;
        multi::FluidGrid mesh(domain, dt * (std::sqrt(bulk) + maxSpeed));
        std::vector<Fluid> resized(mesh.size());
        for (int k = 0; k < grid.size(); ++k) {
            const auto &f = water[k];
            if (!f.amount) continue;
            const auto &r = grid.patches[k];
            auto transfer = [&](int j, int64_t amount, bool moved) {
                auto &dest = resized[j];
                const double fraction = double(amount) / f.amount;
                dest.amount += amount;
                dest.momentum += f.momentum * fraction;
                dest.energy += f.energy * fraction;
                if (moved) dest.energy += mass(amount) * gravity * (grid.centreY(k) - mesh.centreY(j));
            };
            const int whole = domain.remapCell[r.base] ? -1 : mesh.containing(r);
            if (whole >= 0) {
                transfer(whole, f.amount, false);
                continue;
            }
            // Reconstruct the wet portion before intersecting it with the new
            // control volumes. Keep the final integer remainder in the last piece.
            struct Part {
                int index;
                double weight;
                bool moved;
            };
            std::vector<Part> parts;
            double total = 0;
            for (int y = r.y0; y < r.y1; ++y) {
                const double rowFraction = multi::unit(y + 1. - surface(k));
                for (int x = r.x0; x < r.x1; ++x) {
                    const int src = y * domain.width + x;
                    const double wet = sourceMaterial.empty() ? rowFraction : double(sourceMaterial[src] == SBX_EAU);
                    if (wet == 0) continue;
                    const int dst = domain.transport(src);
                    if (dst < 0) continue;
                    parts.push_back({mesh.at(dst % domain.width, dst / domain.width), wet, dst != src});
                    total += wet;
                }
            }
            if (parts.empty()) {
                // A fractional cell can round to a dry surface in floating point.
                const int to = domain.freePixel((r.y1 - 1) * domain.width + r.x0);
                if (to < 0) throw std::logic_error("volume liquide enferme");
                transfer(mesh.at(to % domain.width, to / domain.width), f.amount, true);
            } else {
                int64_t sent = 0;
                double weight = 0;
                for (size_t j = 0; j < parts.size(); ++j) {
                    const auto &part = parts[j];
                    weight += part.weight;
                    const int64_t end =
                        j + 1 == parts.size() ? f.amount : int64_t(f.amount * (weight / total));
                    transfer(part.index, end - sent, part.moved);
                    sent = end;
                }
            }
        }
        // Preserve the supplied subcell shape across edits made while paused.
        if (!sourceMaterial.empty())
            for (auto [from, to] : domain.displacement.mouvements) {
                std::swap(sourceMaterial[from], sourceMaterial[to]);
                if (!sourceTemperature.empty()) std::swap(sourceTemperature[from], sourceTemperature[to]);
            }
        grid.replace(std::move(mesh));
        water.swap(resized);
        change.assign(grid.size(), {});
        pores.resize(grid.size());
        open.resize(grid.size());
        pressure.resize(grid.size());
        hydrostatic.resize(grid.size());
        liquidFraction.resize(grid.size());
        depth.resize(grid.size());
        speed.resize(grid.size());
        cutGradient.resize(averaged ? grid.size() : 0);
        geometry();
    }
    void wake(SbxContactEau c) {
        const int k = grid.at(c.x, c.y);
        if (k < 0 || !water[k].amount) return;
        const double m = mass(water[k].amount);
        const Vec u = water[k].momentum / m;
        const multi::Wake wake(domain, c);
        const Vec du = wake.delta(wake.centre, u);
        water[k].momentum += du * m;
        water[k].energy += wake.work(u, du, m);
    }
    void step() {
        if (solid.prepareLoads(gravity, dt)) geometry();
        if (!sourceMaterial.empty()) {
            std::vector<uint8_t>().swap(sourceMaterial);
            std::vector<int16_t>().swap(sourceTemperature);
        }
        solid.forEach([&](multi::Grain &a) {
            for (auto *f = a.body->GetFixtureList(); f; f = f->GetNext()) {
                if (averaged)
                    volumeDrag(a, *f);
                else
                    couple(a, *f);
            }
        });
        advanceFluid();
        contacts.Step(float(dt), 8, 3);
        solid.finishLoads(dt);
        needsIndex = true;
        geometry(solid.absorbs());
    }
    SbxPixel pixel(int x, int y) const {
        const size_t i = size_t(y) * domain.width + x;
        if (domain.rock[i]) return {SBX_ROCHE, 0, 0, 0};
        if (domain.body(i)) return {SBX_CORPS, 0, 0, 0};
        if (!sourceMaterial.empty()) {
            const uint8_t mat = sourceMaterial[i];
            if (mat == SBX_AIR) return {SBX_AIR, 0, 0, 0};
            return {mat, 1, int16_t(sourceTemperature.empty() ? 200 : sourceTemperature[i]), 0};
        }
        const Vec p = domain.position(x, y);
        indexGrains();
        if (const auto *a = solid.at(p))
            return {SBX_SABLE, 1, int16_t(std::clamp(a->temperature(gravity, domain.ny), -32768., 32767.)),
                    0, a->saturation()};
        const int k = grid.at(x, y);
        if (water[k].amount && y + .5 >= surface(k)) {
            const double m = mass(water[k].amount);
            const Vec u = water[k].momentum / m;
            const double t = water[k].energy / m - potential(grid.centreY(k)) - .5 * multi::dot(u, u);
            return {SBX_EAU, 1, int16_t(std::clamp(t, -32768., 32767.)), 0};
        }
        return {SBX_AIR, 0, 0, 0};
    }
    void draw(uint8_t *out) const {
        if (!sourceMaterial.empty()) {
            std::copy(sourceMaterial.begin(), sourceMaterial.end(), out);
            return;
        }
        std::fill_n(out, domain.rock.size(), domain.hasRock ? SBX_ROCHE : SBX_AIR);
        for (int k = 0; k < grid.size(); ++k) {
            const auto &p = grid.patches[k];
            const double top = surface(k);
            for (int y = p.y0; y < p.y1; ++y)
                std::fill_n(out + size_t(y) * domain.width + p.x0, p.x1 - p.x0,
                            water[k].amount && y + .5 >= top ? SBX_EAU : SBX_AIR);
        }
        solid.draw(out);
        if (domain.hasRock)
            for (size_t i = 0; i < domain.rock.size(); ++i)
                if (domain.rock[i])
                    out[i] = SBX_ROCHE;
    }
    void add(int x, int y, int r, int mat) {
        if (mat != SBX_EAU && mat != SBX_SABLE)
            return;
        multi::Brush brush;
        if (mat == SBX_SABLE)
            emitter.prepare(x, y, r, domain);
        std::vector<int> wet;
        domain.pixelsInDisc(x, y, r, [&](int i, int j, Vec) {
            if ((mat == SBX_SABLE && !emitter.available(i, j)) || pixel(i, j).materiau != SBX_AIR)
                return;
            if (mat == SBX_EAU) {
                wet.push_back(grid.at(i, j));
                if (!sourceMaterial.empty()) {
                    const size_t p = size_t(j) * domain.width + i;
                    sourceMaterial[p] = SBX_EAU;
                    if (sourceTemperature.empty()) sourceTemperature.assign(sourceMaterial.size(), 200);
                    sourceTemperature[p] = 180;
                }
            } else
                brush.accept(i, j);
        });
        for (int k : wet)
            put(k, 1, 180);
        bool addedSand = false;
        brush.grains([&](const auto &rects) {
            emitter.emitted(solid.paint(rects, gravity, 220), rects);
            addedSand = true;
            needsIndex = true;
            if (!sourceMaterial.empty()) {
                if (sourceTemperature.empty())
                    sourceTemperature.assign(sourceMaterial.size(), 200);
                for (const auto &r : rects)
                    for (int j = r.y0; j < r.y1; ++j) {
                        const size_t start = size_t(j) * domain.width + r.x0;
                        std::fill_n(sourceMaterial.begin() + start, r.x1 - r.x0, SBX_SABLE);
                        std::fill_n(sourceTemperature.begin() + start, r.x1 - r.x0, 220);
                    }
            }
        });
        if (addedSand || !wet.empty())
            geometry();
    }
    template <class F> void visitSand(F sample) const { solid.visit(sample); }
    SbxEauSable waterStorage() const {
        SbxEauSable storage{0, solid.boundWater()};
        for (const auto &w : water) storage.libre += w.amount;
        return storage;
    }
    void readSaturation(uint8_t *out) const { solid.readSaturation(out); }
    SbxEnergieMouillage wettingEnergy() const { return solid.wettingEnergy(); }
    int loadSand(const SbxAppuiSable *loads, int count) { return solid.loadSand(loads, count, gravity, dt); }
    SbxEnergieAppui sandLoadEnergy() const { return solid.sandLoadEnergy(); }
    template <class F> void visitFluid(F sample) const {
        for (int k = 0; k < grid.size(); ++k)
            sample(grid.patches[k], water[k].amount, open[k]);
    }
    multi::Budget budget() const {
        multi::Budget b;
        for (const auto &w : water) {
            b.water += w.amount;
            b.energy += w.energy;
        }
        solid.tally(b);
        return b;
    }
};
} // namespace cfd
