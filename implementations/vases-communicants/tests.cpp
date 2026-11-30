#include "scene.hpp"
#include "world.hpp"

#include <algorithm>
#include <cstdlib>
#include <iostream>
#include <stdexcept>
#include <utility>
#include <vector>

using sandboxer::Material;
using vases::World;

static void check(bool ok, const char* why) {
    if (!ok) throw std::runtime_error(why);
}

// A one-cell bore forces the pressure transfer through a known U-shaped route.
static World tube(bool closed) {
    World w(11, 10);
    for (int y = 0; y < w.height(); ++y) {
        for (int x = 0; x < w.width(); ++x) {
            Material m = Material::Rock;
            if ((x == 2 || x == 8) && y >= 1 && y <= 8)
                m = y >= (x == 2 ? 2 : 6) ? Material::Water : Material::Air;
            if (y == 8 && x >= 2 && x <= 8)
                m = closed && x == 5 ? Material::Rock : Material::Water;
            const auto id = static_cast<std::int16_t>(y * w.width() + x);
            w.set(x, y, m, {id, static_cast<std::uint8_t>(id + 100)});
        }
    }
    return w;
}

struct Snapshot {
    std::vector<int> positions;
    std::vector<Material> materials;
};

static Snapshot snapshot(const World& w) {
    const int area = w.width() * w.height();
    Snapshot s{std::vector<int>(area, -1), std::vector<Material>(area)};
    for (int cell = 0; cell < area; ++cell) {
        const auto state = w.state(cell % w.width(), cell / w.width());
        const int id = state.temperature;
        check(id >= 0 && id < area && s.positions[id] == -1, "individual tag lost or duplicated");
        check(state.humidity == id + 100, "temperature and humidity separated");
        s.positions[id] = cell;
        s.materials[id] = w.cells()[cell];
    }
    return s;
}

static int surface(const World& w, int x) {
    for (int y = 0; y < w.height(); ++y)
        if (w.at(x, y) == Material::Water) return y;
    throw std::runtime_error("empty arm");
}

static void checkTube(bool closed, bool pressure) {
    auto w = tube(closed);
    w.setPressureEnabled(pressure);
    const auto initial = snapshot(w);
    auto prior = initial;
    for (int t = 0; t < 128; ++t) {
        w.step();
        auto next = snapshot(w);
        check(next.materials == initial.materials, "material and identity separated");
        for (size_t id = 0; id < initial.materials.size(); ++id) {
            const int from = prior.positions[id], to = next.positions[id];
            if (initial.materials[id] == Material::Rock) check(from == to, "wall moved");
            if (initial.materials[id] == Material::Water) {
                const int distance = std::abs(from % w.width() - to % w.width()) +
                                     std::abs(from / w.width() - to / w.width());
                check(distance <= 1, "water skipped a cell in the narrow pipe");
            }
        }
        prior = std::move(next);
    }
    if (pressure && !closed) {
        check(surface(w, 2) == 4 && surface(w, 8) == 4, "open arms did not equalise");
        check(w.transfers() == 2, "incorrect volume transferred");
        check(prior.positions[8 * w.width() + 4] != 8 * w.width() + 4,
              "pressure must transport the water inside the submerged pipe");
    } else {
        check(surface(w, 2) == 2 && surface(w, 8) == 6, "water crossed closed pipe or rose without pressure");
        check(prior.positions == initial.positions && w.transfers() == 0, "static tube changed");
    }
}

static void reopen() {
    auto w = tube(true);
    for (int t = 0; t < 80; ++t) w.step();
    w.set(5, 8, Material::Water);
    for (int t = 0; t < 80; ++t) w.step();
    check(surface(w, 2) == surface(w, 8), "opening failed to wake settled water");
}

static void grain() {
    World w(1, 15);
    for (int y = 6; y < 15; ++y) w.set(0, y, Material::Water, {180, 0});
    w.set(0, 1, Material::Sand, {220, 0});
    for (int t = 0; t < 100; ++t) w.step();
    check(w.at(0, 14) == Material::Sand && w.state(0, 14).temperature == 220, "submerged sand lost");
    check(surface(w, 0) == 5, "one-pixel column displacement failed");
    check(std::count(w.cells().begin(), w.cells().end(), Material::Water) == 9, "volume lost");
}

int main() {
    try {
        checkTube(false, true);
        checkTube(true, true);
        checkTube(false, false);
        reopen();
        grain();
        std::cout << "PASS: open/closed tube, gravity control, individual state transport, reopening, sand column\n";
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
