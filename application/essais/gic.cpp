#include "../../implementations/granule-in-cell/world.hpp"
#include "../../implementations/multiphase/verify.hpp"
#include "scenes.hpp"

namespace {
using multi::require;

void pausedBrush() {
    constexpr int w = 960, h = 540, cx = 480, cy = 100;
    std::vector<uint8_t> in(w * h, SBX_AIR), out(in.size());
    gic::World world({w, h, in.data(), nullptr, nullptr, 1}, nullptr);
    for (int click = 0; click < 12; ++click)
        world.add(cx, cy, 2, SBX_EAU);
    world.add(cx, cy, 2, SBX_SABLE);
    require(world.budget().water == 13 * multi::quantum && world.budget().sand == 0,
            "le pinceau a rempli plusieurs fois la même zone en pause");
    world.draw(out.data());
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x) {
            const bool wet = (x - cx) * (x - cx) + (y - cy) * (y - cy) <= 4;
            require((out[y * w + x] == SBX_EAU) == wet, "empreinte du pinceau d'eau");
            if (wet) {
                const auto p = world.pixel(x, y);
                require(p.materiau == SBX_EAU && p.temperature == 180, "état de la goutte en pause");
            }
        }
    for (int i = 0; i < 80; ++i)
        world.step();
    world.draw(out.data());
    require(std::count(out.begin(), out.end(), SBX_EAU) == 13 && out[cy * w + cx] == SBX_AIR,
            "la goutte en mouvement doit rester visible à son volume réel");
    world.add(cx, cy, 2, SBX_EAU);
    require(world.budget().water == 26 * multi::quantum,
            "le pinceau peut repeindre après le passage de la goutte");
}

void separatedSand() {
    constexpr int w = 960, h = 540, left = 434, right = 446;
    std::vector<uint8_t> in(w * h, SBX_AIR), out(in.size());
    for (int y = 0; y < h; ++y)
        std::fill_n(in.begin() + y * w + left, right - left, SBX_ROCHE);
    for (int y = 100; y <= 105; ++y)
        for (int x : {429, 448})
            std::fill_n(in.begin() + y * w + x, 4, SBX_SABLE);
    gic::World world({w, h, in.data(), nullptr, nullptr, 1}, nullptr);
    const auto initial = world.budget();
    for (int t = 0; t <= 751; ++t) {
        if (t)
            world.step();
        int64_t mass[2]{};
        world.visitSand([&](multi::Vec p, int64_t n) {
            const int x = world.domain.pixelX(p.x);
            require(x < left || x >= right, "grain créé ou déplacé dans la roche");
            mass[x >= right] += n;
        });
        require(mass[0] == 24 && mass[1] == 24, "masse de sable de chaque côté de la cloison");
        if (t == 0 || t == 751) {
            world.draw(out.data());
            if (!t)
                require(in == out, "sable caché au chargement");
            int visible[2]{};
            for (int i = 0; i < w * h; ++i)
                if (out[i] == SBX_SABLE)
                    ++visible[i % w >= right];
            require(visible[0] && visible[1], "les deux amas doivent rester visibles");
        }
    }
    require(world.budget().sand == initial.sand, "conservation du sable séparé");
}

// A single cell is cut in two. Water pressure and drag must not act on a
// falling grain in the dry half, even when both share the same PIC stencil.
void isolatedGrain() {
    constexpr int w = 241, h = 135, wall = 122;
    std::vector<uint8_t> in(w * h, SBX_AIR);
    for (int y = 0; y < h; ++y)
        in[y * w + wall] = SBX_ROCHE;
    SbxScene scene{w, h, in.data(), nullptr, nullptr, 1};
    gic::World dry(scene, nullptr);
    for (int y = h / 3; y < h; ++y)
        std::fill_n(in.begin() + y * w, wall, SBX_EAU);
    gic::World wet(scene, nullptr);
    auto centre = [](const gic::World &world) {
        multi::Vec result{};
        int64_t count = 0;
        world.visitSand([&](multi::Vec p, int64_t n) {
            result += p * double(n);
            count += n;
        });
        require(count == 5, "volume du grain témoin");
        return result / double(count);
    };
    dry.add(wall + 2, h / 2, 1, SBX_SABLE);
    wet.add(wall + 2, h / 2, 1, SBX_SABLE);
    const auto start = centre(dry);
    for (int t = 0; t < 80; ++t) {
        dry.step();
        wet.step();
        require(multi::norm(centre(dry) - centre(wet)) < 1e-8,
                "force de l'eau transmise à travers la cloison");
    }
    require(centre(dry).y > start.y + 1, "le grain témoin doit tomber");
}

// The open sky connects the two arms geometrically. Water under the rim may
// change arms only via the lower passage; a closed plug must retain its parcels.
void waterInTube(bool closed) {
    constexpr int w = 320, h = 180, mid = w / 2, bottom = h * 7 / 8, bridge = h * 7 / 10, wall = h / 45;
    auto s = sbx::construireScene(*sbx::trouverScene(closed ? "u-ferme" : "u-ouvert"), w, h, 1);
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x)
            if ((y < h / 2 || x >= mid) && s.materiaux[y * w + x] == SBX_EAU)
                s.materiaux[y * w + x] = SBX_AIR;
    gic::World world(s.contrat(), nullptr);
    const auto initial = world.budget();
    bool reached = false;
    std::vector<uint8_t> out(w * h);
    auto check = [&](int x, int y) {
        require(s.materiaux[y * w + x] != SBX_ROCHE && x >= w / 8 + wall && x < w - w / 8 - wall &&
                    y < bottom,
                "eau dans la roche ou hors du tube");
        require(x < w / 3 || x >= w - w / 3 || y >= bridge, "eau dans la cavité sèche");
        require(!closed || x < mid, "eau derrière le bouchon");
    };
    for (int t = 0; t <= 1000; ++t) {
        if (t)
            world.step();
        world.visitWater([&](multi::Vec p, int64_t) {
            const int x = world.domain.pixelX(p.x), y = world.domain.pixelY(p.y);
            check(x, y);
            reached |= x >= w - w / 3 && y >= bridge;
        });
        if (t % 100 == 0) {
            world.draw(out.data());
            for (int i = 0; i < w * h; ++i)
                if (out[i] == SBX_EAU)
                    check(i % w, i / w);
            require(std::count(out.begin(), out.end(), SBX_EAU) * multi::quantum == initial.water,
                    "volume d’eau visible dans le tube");
        }
    }
    require(reached != closed, "le passage ouvert doit alimenter le bras sec");
    const auto end = world.budget();
    require(end.water == initial.water &&
                std::abs(end.energy - initial.energy) < 1e-8 * std::abs(initial.energy),
            "conservation de l'eau et de l'énergie dans le tube");
}
} // namespace

int main() {
    multi::verify<gic::World>();
    pausedBrush();
    separatedSand();
    isolatedGrain();
    waterInTube(false);
    waterInTube(true);
}
