#include "../../implementations/mpm-biphasique/world.hpp"
#include "../../implementations/multiphase/verify.hpp"
#include "scenes.hpp"

namespace {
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
}
