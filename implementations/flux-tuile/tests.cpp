#include "world.hpp"
#include "packed_world.hpp"
#include "../margolus-etat/world.hpp"
#include "../cpp-sdl2/sand-scene.hpp"

#include <algorithm>
#include <cassert>
#include <cstdio>
#include <cstdlib>
#ifdef _OPENMP
#include <omp.h>
#endif

using sandboxer::Material;
using sandboxer::State;
using flux_tuile::World;

static int count(const World& world, Material material) {
    return static_cast<int>(std::count(world.cells().begin(), world.cells().end(), material));
}

static void conservationAndState() {
    World world(48, 32);
    for (int y = 0; y < 32; ++y)
        for (int x = 0; x < 48; ++x) {
            if (y >= 26) world.set(x, y, Material::Sand, {220, 0});
            else if (x >= 20 && y >= 18) world.set(x, y, Material::Water, {180, 0});
        }
    for (int x = 24; x < 28; ++x) world.set(x, 8, Material::Sand, {220, 0});
    const int sand = count(world, Material::Sand), water = count(world, Material::Water);
    for (int step = 0; step < 400; ++step) world.step();
    assert(count(world, Material::Sand) == sand);
    assert(count(world, Material::Water) == water);
    for (int y = 0; y < world.height(); ++y)
        for (int x = 0; x < world.width(); ++x) {
            const auto material = world.at(x, y);
            if (material == Material::Water) assert(world.state(x, y).temperature == 180);
            if (material == Material::Sand) assert(world.state(x, y).temperature == 220);
        }
}

static void sandSinksInNarrowShaft() {
    World world(9, 20);
    for (int y = 2; y <= 17; ++y) {
        world.set(3, y, Material::Rock);
        world.set(5, y, Material::Rock);
    }
    world.set(4, 18, Material::Rock);
    for (int y = 10; y <= 17; ++y) world.set(4, y, Material::Water, {180, 0});
    world.set(4, 8, Material::Sand, {220, 0});
    for (int step = 0; step < 200; ++step) world.step();
    assert(world.at(4, 17) == Material::Sand);
    assert(count(world, Material::Water) == 8);
}

static void connectedWaterLevels() {
    World world(48, 32);
    for (int y = 0; y < 32; ++y) {
        world.set(0, y, Material::Rock);
        world.set(47, y, Material::Rock);
    }
    for (int x = 0; x < 48; ++x) world.set(x, 31, Material::Rock);
    for (int y = 0; y < 27; ++y) world.set(23, y, Material::Rock);
    for (int y = 9; y < 31; ++y)
        for (int x = 1; x < 23; ++x) world.set(x, y, Material::Water, {180, 0});
    for (int y = 22; y < 31; ++y)
        for (int x = 24; x < 47; ++x) world.set(x, y, Material::Water, {180, 0});
    for (int y = 27; y < 31; ++y) world.set(23, y, Material::Water, {180, 0});
    const int before = count(world, Material::Water);
    for (int step = 0; step < 1200; ++step) world.step();
    assert(count(world, Material::Water) == before);
    assert(world.transfers() > 0);
    int left = 32, right = 32;
    for (int y = 0; y < 31; ++y) {
        if (world.at(10, y) == Material::Water) left = std::min(left, y);
        if (world.at(36, y) == Material::Water) right = std::min(right, y);
    }
    assert(std::abs(left - right) <= 2);
}

static void fallingSandDoesNotCarryWaterToSky() {
    World world(160, 90);
    sandboxer::fillDune(world);
    const int water = count(world, Material::Water);
    for (int step = 0; step < 600; ++step) {
        if (world.at(123, 2) == Material::Air)
            world.set(123, 2, Material::Sand, {220, 0});
        world.step();
        if (step % 10 == 0)
            for (int y = 0; y < 10; ++y)
                for (int x = 0; x < world.width(); ++x)
                    assert(world.at(x, y) != Material::Water);
    }
    assert(count(world, Material::Water) == water);
    assert(world.transfers() > 0);
}

static void packedMatchesReference() {
#ifdef _OPENMP
    omp_set_num_threads(4);
#endif
    flux_tuile::PackedWorld packed(320, 180);
    margolus::World reference(320, 180);
    for (int y = 0; y < 180; ++y)
        for (int x = 0; x < 320; ++x) {
            const unsigned v = static_cast<unsigned>(x * 747796405u + y * 2891336453u);
            const Material material = static_cast<Material>((v ^ (v >> 13)) % 4u);
            const State state{static_cast<std::int16_t>(x - 100 + y), static_cast<std::uint8_t>(x + 3 * y)};
            packed.set(x, y, material, state);
            reference.set(x, y, material, state);
        }
    for (int step = 0; step < 40; ++step) {
        packed.step();
        reference.step();
        assert(packed.cells() == reference.cells());
        for (int y = 0; y < 180; ++y)
            for (int x = 0; x < 320; ++x) {
                const State a = packed.state(x, y), b = reference.state(x, y);
                assert(a.temperature == b.temperature && a.humidity == b.humidity);
            }
    }
}

int main() {
    packedMatchesReference();
    conservationAndState();
    sandSinksInNarrowShaft();
    connectedWaterLevels();
    fallingSandDoesNotCarryWaterToSky();
    std::puts("flux-tuile : conservation, etat, tube en U et jet de sable verifies");
}
