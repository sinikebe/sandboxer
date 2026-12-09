#include "../../engines/mpm/world.hpp"
#include "../../engines/multiphase/verify.hpp"
#include "scenes.hpp"
#include "appui_granulaire.hpp"

namespace mpm {
// Run just the capillary operator. Grid forces and the ordinary MPM energy
// projection must never hide an error in the transfer between these two points.
struct CapillaryTrial {
    static void run(double drop, bool pore, double initialSaturation, bool accepted) {
        constexpr int h = 8;
        std::vector<uint8_t> air(h*h, SBX_AIR);
        World world({h, h, air.data(), nullptr, nullptr, 1, nullptr, 0, SBX_ABSORPTION}, nullptr);
        const auto make = [](bool sand, double y, double s, Vec v, double temperature) {
            Marker p;
            p.pixels = p.restVolume = 1.;
            p.retained = std::llround(s * multi::quantum / 4);
            p.mass = (sand ? 2.65 : 1.) + double(p.retained) / multi::quantum;
            p.pos = {3.5, y};
            p.velocity = v;
            p.thermal = temperature * p.mass;
            if (sand) p.logVolume = -.09;
            return p;
        };
        world.points[1].push_back(make(true, 4.5 + drop, initialSaturation, {-.21, .46}, 4.));
        auto &source = world.points[pore ? 1 : 0];
        source.push_back(make(pore, 4.5, pore ? .75 : 0., {.38, -.12}, 2.));
        Marker &donor = source.back(), &receiver = world.points[1][0];
        const Marker d0 = donor, r0 = receiver;
        world.absorbed.assign(world.points[1].size(), 0);
        multi::require(world.contact(donor, receiver), "les deux marqueurs se touchent");
        world.transfer(donor, pore, 0, multi::quantum);

        const auto close = [](double a, double b) { return std::abs(a - b) < 3e-13; };
        const double mass = double(receiver.retained - r0.retained) / multi::quantum;
        multi::require(close(mass, accepted ? 1./64 : 0.) &&
                           close(donor.mass, d0.mass - mass) && close(receiver.mass, r0.mass + mass),
                       "masse portée par les deux marqueurs");
        const auto kinetic = [](const Marker &p) { return .5 * p.mass * multi::dot(p.velocity, p.velocity); };
        const auto potential = [](const Marker &p) { return p.mass * .035 * (h - p.pos.y); };
        const auto surface = [](const Marker &p) {
            // Integrate the linear pressure head at the two *physical* pore fillings.
            const double held = double(p.retained) / multi::quantum, capacity = .25 * p.pixels;
            return -1.5 * .035 * (held - held * held / (2 * capacity));
        };
        const auto delta = [&](auto stock) {
            return (stock(receiver) - stock(r0)) + (stock(donor) - stock(d0));
        };
        const double dg = delta(potential), dk = delta(kinetic), ds = delta(surface);
        const double heat = (receiver.thermal - r0.thermal) + (donor.thermal - d0.thermal);
        const double mixing = .5 * mass * r0.mass / (r0.mass + mass) *
                              multi::dot(d0.velocity - r0.velocity, d0.velocity - r0.velocity);
        const Vec momentum = donor.velocity * donor.mass + receiver.velocity * receiver.mass -
                             d0.velocity * d0.mass - r0.velocity * r0.mass;
        multi::require(close(dg, -.035 * mass * drop) && close(dk, -mixing) &&
                           close(d0.thermal - donor.thermal, mass * 2.) &&
                           close(heat + dg + dk + ds, 0.) && close(multi::norm(momentum), 0.),
                       "transfert MPM de chaleur, hauteur, affinité et vitesse sur les deux marqueurs");
        const auto log = world.wettingEnergy();
        multi::require(close(log.potential, dg) && close(log.kinetic, dk) &&
                           close(log.surface, ds) && close(log.thermal, heat),
                       "les quatre échanges MPM proviennent des stocks physiques");
    }
};
} // namespace mpm

namespace {
std::vector<multi::Vec> sandPositions(const mpm::World &world) {
    std::vector<multi::Vec> result;
    world.visitMaterial(SBX_SABLE, [&](const mpm::Marker &p) {
        result.push_back({p.pos.x * world.domain.dx, p.pos.y * world.domain.dy});
    });
    return result;
}

double maxDisplacement(const std::vector<multi::Vec> &before, const std::vector<multi::Vec> &after) {
    multi::require(!before.empty() && before.size() == after.size(), "points de sable à suivre");
    double peak = 0.;
    for (size_t i = 0; i < before.size(); ++i) {
        const double distance = multi::norm(after[i] - before[i]);
        multi::require(std::isfinite(distance), "position finie du sable");
        peak = std::max(peak, distance);
    }
    return peak;
}

void conserved(const mpm::World &world, const multi::Budget &before) {
    const auto now = world.budget();
    multi::require(now.sand == before.sand && now.water == before.water, "masse d’eau et de sable");
    multi::require(std::isfinite(now.energy) && std::abs(now.energy - before.energy) < 1e-8 * before.energy,
                   "bilan d’énergie du lit de sable");
}

std::vector<uint8_t> flatBed(int w, int h, bool wet) {
    std::vector<uint8_t> grid(w * h, SBX_AIR);
    for (int y = wet ? h / 2 : 2 * h / 3; y < h; ++y)
        std::fill_n(grid.begin() + y * w, w, y >= 2 * h / 3 ? SBX_SABLE : SBX_EAU);
    return grid;
}

void granularPath() {
    essai::cheminGranulaire<mpm::World>([](const mpm::World &w) {
        std::vector<double> state;
        w.visitMaterial(SBX_SABLE, [&](const mpm::Marker &p) {
            if (p.pos.x >= 38.)
                state.insert(state.end(), {p.pos.x, p.pos.y, p.velocity.x, p.velocity.y, p.mass,
                                           p.thermal, p.logVolume, p.deviator, p.shear});
        });
        return state;
    });
}

void wettingEnergy() {
    for (double drop : {-.4, .4})
        for (bool pore : {false, true}) mpm::CapillaryTrial::run(drop, pore, 0., true);
    mpm::CapillaryTrial::run(-.8, false, .875, false);
    constexpr int w = 96, h = 54;
    auto bed = flatBed(w, h, true);
    SbxScene scene{w, h, bed.data(), nullptr, nullptr, 1, nullptr, 0, SBX_ABSORPTION};
    mpm::World world(scene, nullptr);
    const auto initial = world.budget();
    for (int step = 0; step < 80; ++step) {
        world.step();
        conserved(world, initial);
        const auto water = world.waterStorage();
        int64_t carried = 0;
        world.visitMaterial(SBX_SABLE, [&](const mpm::Marker &grain) {
            multi::require(grain.retained >= 0 &&
                               grain.retained <= std::llround(grain.pixels * (multi::quantum / 4)),
                           "capacité des pores du marqueur");
            const double expected = (2.65 * grain.pixels + double(grain.retained) / multi::quantum) /
                                    world.domain.area;
            multi::require(std::abs(grain.mass - expected) < 1e-10,
                           "le marqueur porte l’inertie de l’eau captée");
            carried += grain.retained;
        });
        multi::require(water.retenue == carried && water.libre + carried == initial.water,
                       "eau libre et eau liée des marqueurs");
    }
    const auto b = world.budget();
    multi::require(world.waterStorage().retenue > 0 &&
                       b.energy < b.thermal + b.elastic + b.kinetic + b.potential,
                   "le mouillage libère de l’énergie de surface");
}

void restingBed(bool wet) {
    constexpr int w = 960, h = 540;
    auto grid = flatBed(w, h, wet);
    mpm::World world({w, h, grid.data(), nullptr, nullptr, 1}, nullptr);
    const auto initial = world.budget();
    const auto origin = sandPositions(world);
    multi::require(!origin.empty() && initial.sand == int64_t(w) * (h / 3) * multi::quantum &&
                       initial.water == (wet ? int64_t(w) * (h / 6) * multi::quantum : 0),
                   "volumes du lit au chargement");
    const auto deep = world.pixel(w / 2, 5 * h / 6);
    multi::require(deep.materiau == SBX_SABLE && std::abs(deep.temperature - 200) <= 1,
                   "température du sable portant son poids au chargement");
    std::vector<multi::Vec> settled;
    std::vector<uint8_t> frame(grid.size()), previous(grid.size());
    for (int step = 1; step <= 500; ++step) {
        world.step();
        if (!wet && step <= 60) {
            multi::require(maxDisplacement(origin, sandPositions(world)) < .25,
                           "le lit sec vibre dès le chargement");
        }
        if (step < 420)
            continue;
        const auto sand = sandPositions(world);
        world.draw(frame.data());
        if (step == 420)
            settled = sand;
        else {
            multi::require(maxDisplacement(settled, sand) < .1, "un grain du lit au repos vibre");
            int changed = 0;
            for (size_t i = 0; i < frame.size(); ++i)
                changed += (frame[i] == SBX_SABLE) != (previous[i] == SBX_SABLE);
            multi::require(changed <= w / 100, "le contour du lit au repos scintille");
        }
        frame.swap(previous);
    }
    conserved(world, initial);
}

void impact(bool wet) {
    constexpr int w = 320, h = 180, bed = 2 * h / 3;
    auto grid = flatBed(w, h, wet);
    mpm::World world({w, h, grid.data(), nullptr, nullptr, 1}, nullptr);
    for (int t = 0; t < 420; ++t)
        world.step();
    const auto bedPoints = sandPositions(world);
    const auto before = world.budget();
    for (int j = -2; j <= 2; ++j)
        for (int i = -2; i <= 2; ++i)
            world.add(w / 2 + 5 * i, h / 5 + 5 * j, 2, SBX_SABLE);
    const auto after = world.budget();
    multi::require(after.sand - before.sand == 325 * multi::quantum && after.water == before.water,
                   "apport de sable au pinceau");
    double indentation = 0;
    std::vector<multi::Vec> previous;
    for (int t = 1; t <= 630; ++t) {
        world.step();
        if (t > 150 && t < 550)
            continue;
        auto sand = sandPositions(world);
        multi::require(sand.size() > bedPoints.size(), "points matériels du dépôt");
        if (t == 120) {
            for (size_t i = bedPoints.size(); i < sand.size(); ++i)
                multi::require(sand[i].y > h * .55, "le dépôt doit tomber jusqu’au lit");
        }
        if (t <= 150) {
            for (size_t i = 0; i < bedPoints.size(); ++i)
                if (std::abs(bedPoints[i].x - w / 2) < 20 && bedPoints[i].y < bed + 10)
                    indentation = std::max(indentation, sand[i].y - bedPoints[i].y);
        }
        if (t >= 550) {
            if (!previous.empty())
                multi::require(maxDisplacement(previous, sand) < .1, "le lit doit se calmer après le choc");
            previous = std::move(sand);
        }
    }
    multi::require(indentation > 1., "le choc doit déplacer le sable déjà déposé");
    conserved(world, after);
}

void unsupportedLayer() {
    constexpr int w = 288, h = 160;
    std::vector<uint8_t> grid(w * h, SBX_AIR);
    std::fill(grid.begin() + 32 * w, grid.begin() + 48 * w, SBX_SABLE);
    std::fill(grid.begin() + 96 * w, grid.begin() + 128 * w, SBX_SABLE);
    std::fill(grid.begin() + 128 * w, grid.begin() + 136 * w, SBX_ROCHE);
    mpm::World world({w, h, grid.data(), nullptr, nullptr, 1}, nullptr);
    const auto start = sandPositions(world);
    for (int t = 0; t < 20; ++t)
        world.step();
    const auto sand = sandPositions(world);
    multi::require(sand.size() == start.size(), "deux couches de sable suivies");
    double least = h, most = 0;
    for (size_t i = 0; i < sand.size(); ++i) {
        const auto d = sand[i] - start[i];
        if (start[i].y < 48) {
            least = std::min(least, d.y);
            most = std::max(most, d.y);
        } else
            multi::require(std::abs(d.y) < world.domain.dy, "le lit sur la roche doit rester porté");
    }
    multi::require(least > 2 && most >= least && most - least < .1,
                   "une couche sans appui doit tomber librement, sans se déformer");
}

int level(const mpm::World &world, int start, int end) {
    // Median inside the arm, away from the walls. A single splash is not the surface.
    std::vector<int> heights;
    for (int x = start; x < end; x += 2) {
        int y = 0;
        while (y + 1 < world.domain.height &&
               (world.pixel(x, y).materiau != SBX_EAU || world.pixel(x, y + 1).materiau != SBX_EAU))
            ++y;
        multi::require(y + 1 < world.domain.height, "bras du U vidé");
        heights.push_back(y);
    }
    const auto middle = heights.begin() + heights.size() / 2;
    std::nth_element(heights.begin(), middle, heights.end());
    return *middle;
}

void communicatingVessels(bool open) {
    const int w = 320, h = 180;
    auto scene = sbx::construireScene(*sbx::trouverScene(open ? "u-ouvert" : "u-ferme"), w, h);
    mpm::World world(scene.contrat(), nullptr);
    const auto initial = world.budget();
    auto left = [&] {
        return level(world, 17 * w / 100, 30 * w / 100);
    };
    auto right = [&] {
        return level(world, 70 * w / 100, 83 * w / 100);
    };
    const int l0 = left(), r0 = right(), gap = r0 - l0;
    const int cell = int(std::ceil(world.domain.dy));
    multi::require(gap > h / 4, "écart initial dans les vases communicants");
    for (int step = 1; step <= 600; ++step) {
        world.step();
        if (step != 150 && step != 250 && step != 400 && step != 500 && step != 600)
            continue;
        const int l = left(), r = right();
        if (open) {
            multi::require(l > l0 && r < r0, "chaque bras du U ouvert doit participer au débit");
            multi::require(std::abs(r - l) <= (step == 150 ? gap / 2 : 2 * cell),
                           "l’eau du U ouvert doit se niveler et amortir ses oscillations");
        } else {
            multi::require(std::abs(l - l0) <= cell && std::abs(r - r0) <= cell,
                           "le bouchon doit maintenir les deux hauteurs du U fermé");
        }
        const auto b = world.budget();
        multi::require(b.water == initial.water && std::isfinite(b.energy) &&
                           std::abs(b.energy - initial.energy) < 1e-8 * initial.energy,
                       "bilan d’eau et d’énergie du U");
    }
}
void fallingGrainEnergy() {
    constexpr int w = 96, h = 64;
    std::vector<uint8_t> grid(w * h, SBX_AIR);
    grid[7 * w + 30] = SBX_SABLE;
    mpm::World world({w, h, grid.data(), nullptr, nullptr, 1}, nullptr);
    const auto initial = world.budget();
    for (int step = 1; step <= 250; ++step) {
        world.step();
        if (step != 50 && step != 250)
            continue;
        const auto b = world.budget();
        double v2 = 0, drop = 0;
        world.visitMaterial(SBX_SABLE, [&](const mpm::Marker &p) {
            v2 += .5 * p.mass * multi::dot(p.velocity, p.velocity);
            drop += .035 * p.mass * (p.pos.y - world.domain.position(30, 7).y);
        });
        const double heat = b.thermal - initial.thermal;
        multi::require(drop > .1 && std::abs(drop - v2 - heat) < 1e-8 * drop, "travail de la pesanteur");
        if (step == 50)
            multi::require(v2 > .99 * drop && std::abs(heat) < 1e-9, "chute libre sans échauffement");
        else
            multi::require(heat > .99 * drop && v2 < .01 * drop, "énergie du choc dissipée en chaleur");
    }
}

using Counts = std::array<std::array<int64_t, 2>, 2>;

Counts countBySide(const std::vector<uint8_t> &grid, int w, int wall) {
    Counts counts{};
    for (int i = 0; i < int(grid.size()); ++i)
        if (grid[i] == SBX_EAU || grid[i] == SBX_SABLE)
            ++counts[grid[i] == SBX_SABLE][(i % w) > wall];
    return counts;
}

void thinWall(int thickness) {
    constexpr int w = 960, h = 540, wall = 483;
    std::vector<uint8_t> grid(w * h, SBX_AIR), frame(grid.size());
    for (int y = 0; y < h; ++y) {
        std::fill_n(grid.begin() + y * w + wall, thickness, SBX_ROCHE);
        if (y >= h / 3)
            std::fill_n(grid.begin() + y * w, wall, SBX_EAU);
        if (y >= 30 && y < 40) {
            std::fill_n(grid.begin() + y * w + wall - 3, 3, SBX_SABLE);
            std::fill_n(grid.begin() + y * w + wall + thickness, 4, SBX_SABLE);
        }
    }
    mpm::World world({w, h, grid.data(), nullptr, nullptr, 1}, nullptr);
    world.draw(frame.data());
    multi::require(frame == grid, "la scène doit être reproduite pixel pour pixel au chargement");
    auto check = [&] {
        world.draw(frame.data());
        Counts physical{};
        for (int m : {SBX_EAU, SBX_SABLE})
            world.visitMaterial(m, [&](const mpm::Marker &p) {
                const int x = world.domain.pixelX(p.pos.x), y = world.domain.pixelY(p.pos.y);
                multi::require(!world.domain.solid(x, y), "un point matériel est dans la roche");
                physical[m == SBX_SABLE][x > wall] += p.pixels;
            });
        const auto expected = countBySide(grid, w, wall);
        multi::require(physical == expected && countBySide(frame, w, wall) == expected,
                       "fuite de points matériels ou de pixels à travers une paroi fine");
        for (int y = 0; y < h; ++y)
            for (int j = 0; j < thickness; ++j)
                multi::require(frame[y * w + wall + j] == SBX_ROCHE, "paroi déplacée ou effacée");
    };
    check();
    for (int step = 1; step <= 600; ++step) {
        world.step();
        if (step == 300) {
            // Paint both sides of the very same subgrid bin.
            world.add(wall, 12, 4, SBX_EAU);
            for (int y = 8; y <= 16; ++y)
                for (int x = wall - 4; x <= wall + 4; ++x)
                    if ((x - wall) * (x - wall) + (y - 12) * (y - 12) <= 16 && grid[y * w + x] == SBX_AIR)
                        grid[y * w + x] = SBX_EAU;
            const auto brush = world.pixel(wall - 1, 12);
            multi::require(brush.materiau == SBX_EAU && brush.temperature == 180, "état du pinceau");
        }
        if (step % 100 == 0)
            check();
    }
}

void sweptWallContact() {
    // One grid-scale movement crosses many source pixels in both directions.
    constexpr int w = 320, h = 180, edge = 100;
    std::vector<uint8_t> grid(w * h, SBX_AIR);
    for (int x = 0; x < w; ++x)
        grid[edge * w + x] = SBX_ROCHE;
    multi::Domain d({w, h, grid.data(), nullptr, nullptr, 1}, 32, 18);
    for (int sign : {-1, 1}) {
        multi::Vec p = d.position(34, edge - 6 * sign);
        multi::Vec velocity{1., sign * 3.};
        multi::advect(d, p, velocity, 1.);
        multi::require(d.pixelY(p.y) == edge - sign && velocity.y == 0 && d.pixelX(p.x) == 44 &&
                           velocity.x == 1.,
                       "le contact balayé doit conserver la vitesse tangentielle");
    }
}

void fallingAlongWall() {
    constexpr int w = 960, h = 540, wall = 483;
    std::vector<uint8_t> grid(w * h, SBX_AIR), frame(grid.size());
    for (int y = 0; y < h; ++y) {
        std::fill_n(grid.begin() + y * w + wall, 7, SBX_ROCHE);
        if (y >= 20 && y < 210)
            std::fill_n(grid.begin() + y * w + wall - 100, 100, SBX_EAU);
    }
    mpm::World world({w, h, grid.data(), nullptr, nullptr, 1}, nullptr);
    for (int step = 0; step < 1500; ++step)
        world.step();
    world.draw(frame.data());
    multi::require(std::count(frame.begin(), frame.end(), SBX_EAU) == 19000 &&
                       std::count(frame.begin(), frame.begin() + h * w / 2, SBX_EAU) == 0,
                   "un film d'eau reste suspendu à la paroi");
}

} // namespace

int main() {
    wettingEnergy();
    essai::appuiGranulaire<mpm::World>(1.e-8);
    granularPath();
    multi::verify<mpm::World>();
    fallingGrainEnergy();
    thinWall(1);
    thinWall(2);
    sweptWallContact();
    fallingAlongWall();
    communicatingVessels(true);
    communicatingVessels(false);
    unsupportedLayer();
    for (bool wet : {false, true}) {
        restingBed(wet);
        impact(wet);
    }
}
