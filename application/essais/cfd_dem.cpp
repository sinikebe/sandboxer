#include "../../implementations/cfd-dem/world.hpp"
#include "../../implementations/multiphase/verify.hpp"
#include "scenes.hpp"

namespace {
using multi::require;

void checkBudget(const cfd::World &world, const multi::Budget &initial) {
    const auto now = world.budget();
    require(now.water == initial.water && now.sand == initial.sand, "masse modifiée dans le tube");
    require(std::isfinite(now.energy) &&
                std::abs(now.energy - initial.energy) <= 1e-8 * std::abs(initial.energy),
            "énergie modifiée dans le tube");
}

void checkTube(int width, int coupling, bool closed, bool oneSide) {
    const int height = width * 9 / 16;
    const int left = width / 8, right = width - left, middle = width / 2;
    const int innerLeft = width / 3, innerRight = width - innerLeft;
    const int bridge = height * 7 / 10, floor = height * 7 / 8, wall = std::max(1, height / 45);
    auto scene = sbx::construireScene(*sbx::trouverScene(closed ? "u-ferme" : "u-ouvert"), width, height, 1);
    if (oneSide) {
        for (int y = 0; y < height; ++y)
            for (int x = middle; x < width; ++x)
                if (scene.materiaux[y * width + x] == SBX_EAU)
                    scene.materiaux[y * width + x] = SBX_AIR;
    }
    cfd::World world(scene.contrat(), &coupling);
    auto expected = std::count(scene.materiaux.begin(), scene.materiaux.end(), SBX_EAU) * multi::quantum;
    require(world.budget().water == expected, "volume au chargement du tube");
    if (oneSide) {
        world.add((left + innerLeft) / 2, height / 6, 2, SBX_EAU);
        expected += 13 * multi::quantum;
        require(world.budget().water == expected, "dépôt dans le bras gauche");
    }
    const auto initial = world.budget();
    int previous = 0;
    std::vector<int> frames{0, 100, 400};
    // An underdamped pressure wave can overtop the closed tube many steps after the initial transient.
    if (closed && !oneSide && width == 1920)
        frames.push_back(4000);
    for (int frame : frames) {
        for (int it = previous; it < frame; ++it)
            world.step();
        previous = frame;
        checkBudget(world, initial);
        bool inRightArm = false;
        for (int y = 0; y < height; ++y)
            for (int x = 0; x < width; ++x) {
                const auto m = world.pixel(x, y).materiau;
                if (scene.materiaux[y * width + x] == SBX_ROCHE)
                    require(m == SBX_ROCHE, "roche modifiée dans le tube");
                if (m != SBX_EAU)
                    continue;
                require(y < floor + wall && x >= left && x < right, "eau hors du tube");
                require(x < innerLeft + wall || x >= innerRight - wall || y >= bridge - wall,
                        "eau dans la cavité centrale sèche");
                if (oneSide && closed)
                    require(x < middle, "eau passée derrière le bouchon");
                if (x >= innerRight && x < right - wall && y >= bridge)
                    inRightArm = true;
            }
        if (oneSide && !closed && frame == 400)
            require(inRightArm, "le canal ouvert doit alimenter le bras droit");
    }
}

// One pixel of rock can bisect a coarse cell. Opening one pixel at the bottom
// must reconnect the basins without treating the entire cell as permeable.
void checkThinWall(int coupling, bool hole) {
    const int w = 233, h = 127, wallX = 107;
    std::vector<uint8_t> pixels(w * h, SBX_AIR);
    for (int y = 0; y < h; ++y) {
        if (y >= h / 2)
            std::fill_n(pixels.begin() + y * w, wallX, SBX_EAU);
        if (!hole || y != h - 5)
            pixels[y * w + wallX] = SBX_ROCHE;
    }
    SbxScene scene{w, h, pixels.data(), nullptr, nullptr, 1};
    cfd::World world(scene, &coupling);
    const auto initial = world.budget();
    for (int i = 0; i < 400; ++i)
        world.step();
    checkBudget(world, initial);
    bool crossed = false;
    for (int y = 0; y < h; ++y)
        for (int x = wallX + 1; x < w; ++x)
            crossed |= world.pixel(x, y).materiau == SBX_EAU;
    require(crossed == hole, "étanchéité de la membrane ou passage dans son ouverture d’un pixel");
}
} // namespace

int main() {
    for (int coupling : {0, 1}) {
        multi::verify<cfd::World>(&coupling);
        for (int width : {320, 640, 960, 1920})
            for (bool closed : {false, true})
                for (bool oneSide : {false, true})
                    checkTube(width, coupling, closed, oneSide);
        for (bool hole : {false, true})
            checkThinWall(coupling, hole);
    }
    std::vector<uint8_t> air(224 * 128, SBX_AIR);
    SbxScene scene{224, 128, air.data(), nullptr, nullptr, 1};
    cfd::World world(scene, nullptr);
    world.add(100, 50, 4, SBX_EAU);
    multi::require(world.budget().water == 49 * multi::quantum, "pinceau sur plusieurs pixels d'une maille");
}
