#include "../../implementations/mpm-biphasique/world.hpp"
#include "../../implementations/multiphase/verify.hpp"
#include "scenes.hpp"

namespace {
std::vector<multi::Vec> sandPositions(const mpm::World &world) {
    std::vector<multi::Vec> result;
    world.visitSand(
        [&](multi::Vec p, int64_t) { result.push_back({p.x * world.domain.dx, p.y * world.domain.dy}); });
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
    auto left = [&] { return level(world, 17 * w / 100, 30 * w / 100); };
    auto right = [&] { return level(world, 70 * w / 100, 83 * w / 100); };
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
} // namespace

int main() {
    multi::verify<mpm::World>();
    communicatingVessels(true);
    communicatingVessels(false);
    unsupportedLayer();
    for (bool wet : {false, true}) {
        restingBed(wet);
        impact(wet);
    }
}
