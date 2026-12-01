#include "world.hpp"
#include "../../prototypes/claude/c/surface.h"

#include <algorithm>
#include <cstdint>
#include <iostream>
#include <stdexcept>
#include <string>
#include <vector>

namespace {
using margolus::World;
using sandboxer::Material;
using sandboxer::State;

// Give each test pixel its own state so lost, duplicated or misplaced state is visible.
State tagged(int index) {
    return {static_cast<std::int16_t>(index - 4000), static_cast<std::uint8_t>(37 * index)};
}

std::uint32_t record(const World& world, int x, int y) {
    const State state = world.state(x, y);
    return (static_cast<std::uint32_t>(world.at(x, y)) << 24)
         | (static_cast<std::uint32_t>(static_cast<std::uint16_t>(state.temperature)) << 8)
         | state.humidity;
}

void check(bool ok, const std::string& message) {
    if (!ok) throw std::runtime_error(message);
}

std::vector<std::uint32_t> particles(const World& world) {
    std::vector<std::uint32_t> result;
    for (int y = 0; y < world.height(); ++y)
        for (int x = 0; x < world.width(); ++x)
            result.push_back(record(world, x, y));
    std::sort(result.begin(), result.end());
    return result;
}

void column() {
    World world(1, 9);
    for (int y = 0; y < 9; ++y)
        world.set(0, y, y == 0 ? Material::Air : y == 1 ? Material::Sand : Material::Water, tagged(y));
    const auto before = particles(world);
    for (int step = 0; step < 32; ++step) world.step();
    check(world.at(0, 8) == Material::Sand && world.state(0, 8).temperature == tagged(1).temperature,
          "Le grain et son état doivent arriver au fond");
    for (int y = 1; y < 8; ++y) {
        check(world.at(0, y) == Material::Water && world.state(0, y).temperature == tagged(y + 1).temperature,
              "Chaque pixel d’eau doit remonter d’une cellule avec son état");
    }
    check(particles(world) == before, "Conservation de toutes les particules dans la colonne");
}

// On the first phase these four cells form a single block. Two water pixels
// have the same material but distinct states. One replaces the other at (2,1).
void compoundExchange() {
    for (bool tiled : {false, true}) {
        World world(5, 5);
        world.setTiled(tiled);
        world.set(1, 1, Material::Sand, tagged(0));
        world.set(2, 1, Material::Water, tagged(1));
        world.set(1, 2, Material::Water, tagged(2));
        world.set(2, 2, Material::Air, tagged(3));
        const auto a = record(world, 1, 1), b = record(world, 2, 1);
        const auto c = record(world, 1, 2), d = record(world, 2, 2);
        world.step();
        check(record(world, 1, 1) == d && record(world, 2, 1) == c &&
              record(world, 1, 2) == a && record(world, 2, 2) == b,
              "Permutation de plusieurs particules dans un bloc");
    }
}

void compareModes(int width, int height, bool initiallySleeping) {
    World full(width, height);
    full.setTiled(false);
    World alternative(width, height);
    alternative.setTiled(true);
    grille reference{};
    std::vector<std::uint8_t> buffer(TAILLE_GRILLE(width, height));
    std::vector<std::uint8_t> lifted(TAILLE_GRILLE(width, height)), rows(height + 2);
    grille_vide(&reference, width, height, buffer.data());
    auto set = [&](int x, int y, Material material, State state) {
        full.set(x, y, material, state);
        alternative.set(x, y, material, state);
        *cellule(&reference, x, y) = static_cast<std::uint8_t>(material);
    };
    for (int y = 0; y < height; ++y) {
        for (int x = 0; x < width; ++x) {
            const int index = y * width + x;
            // One of the mixed scenes includes solid rock inside the visible world.
            const unsigned kinds = height == 66 ? 4u : 3u;
            const auto sample = hash32(static_cast<std::uint32_t>(index)) % kinds;
            const auto material = initiallySleeping ? Material::Air : static_cast<Material>(sample);
            set(x, y, material, tagged(index));
        }
    }
    auto baseline = particles(full);
    for (int step = 0; step < 96; ++step) {
        if (step == 21) {
            // A sleeping tile must wake on writes near both even and odd phase boundaries.
            for (int y : {0, 30, 31, 32, height - 1}) {
                for (int x : {0, 30, 31, 32, width - 1}) {
                    if (x >= width || y >= height) continue;
                    const auto material = (x + y) % 2 == 0 ? Material::Water : Material::Sand;
                    set(x, y, material, tagged(7000 + y * width + x));
                }
            }
            baseline = particles(full);
        }
        if (step == 44 || step == 55)
            alternative.setTiled(step == 55);
        pas_reference_surface(&reference, 1, static_cast<std::uint32_t>(step), lifted.data(), rows.data());
        full.step();
        alternative.step();
        check(full.cells() == alternative.cells(), "Matériaux différents entre parcours");
        for (int y = 0; y < height; ++y) {
            for (int x = 0; x < width; ++x) {
                if (static_cast<std::uint8_t>(full.at(x, y)) != *cellule(&reference, x, y)
                    || record(full, x, y) != record(alternative, x, y)) {
                    throw std::runtime_error("Divergence au pas " + std::to_string(step)
                          + ", pixel (" + std::to_string(x) + ", " + std::to_string(y) + ")");
                }
            }
        }
        check(particles(full) == baseline, "Particule perdue ou état détaché du matériau");
        if (initiallySleeping && step == 16) {
            check(alternative.activeTileFraction() == 0.0, "Le monde au repos doit se mettre en veille");
            for (int y = 0; y < height; ++y) {
                for (int x = 0; x < width; ++x) {
                    const auto expected = tagged(y * width + x);
                    const auto actual = alternative.state(x, y);
                    check(expected.temperature == actual.temperature && expected.humidity == actual.humidity,
                          "Les états locaux doivent rester à leur position au repos");
                }
            }
        }
    }
}
} // namespace

int main() {
    try {
        column();
        compoundExchange();
        compareModes(1, 1, false);
        compareModes(1, 37, false);
        compareModes(34, 1, false);
        compareModes(64, 66, false);
        compareModes(69, 67, false);
        compareModes(69, 67, true);
        std::cout << "OK : colonne, conservation matériau/état, référence C et parcours complet/tuiles, "
                     "bords, parité, édition après veille et changement de parcours.\n";
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
