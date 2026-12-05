#include "../../implementations/cfd-dem/world.hpp"
#include "../../implementations/multiphase/verify.hpp"
#include "scenes.hpp"
#include "configuration.hpp"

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
        std::vector<uint8_t> image(size_t(width) * height);
        world.draw(image.data());
        bool inRightArm = false;
        for (int y = 0; y < height; ++y)
            for (int x = 0; x < width; ++x) {
                const auto m = image[size_t(y) * width + x];
                if (scene.materiaux[y * width + x] == SBX_ROCHE)
                    require(m == SBX_ROCHE, "roche modifiée dans le tube");
                if (m != SBX_EAU)
                    continue;
                if (!(y < floor + wall && x >= left && x < right)) {
                    std::fprintf(stderr, "U %s %dx%d, couplage %d, un seul bras %d, pas %d, eau en (%d,%d)\n",
                                 closed ? "fermé" : "ouvert", width, height, coupling, oneSide, frame, x, y);
                    require(false, "eau hors du tube");
                }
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
void checkSeparatedGrain(int coupling) {
    constexpr int width = 960, height = 540, y = 150;
    const int wall = coupling ? 400 : 401;
    std::vector<uint8_t> in(width * height, SBX_AIR);
    for (int row = 0; row < height; ++row)
        in[row * width + wall] = SBX_ROCHE;
    SbxScene scene{width, height, in.data(), nullptr, nullptr, 1};
    cfd::World dry(scene, &coupling);
    for (int row = 105; row < height; ++row)
        std::fill_n(in.begin() + row * width, wall, SBX_EAU);
    cfd::World wet(scene, &coupling);
    for (int step = 0; step < 250; ++step) {
        dry.step();
        wet.step();
    }
    dry.add(wall + 2, y, 1, SBX_SABLE);
    wet.add(wall + 2, y, 1, SBX_SABLE);
    auto centre = [](const cfd::World &w) {
        multi::Vec sum{};
        int64_t count = 0;
        w.visitSand([&](multi::Vec p, int64_t n) {
            sum += p * double(n);
            count += n;
        });
        require(count == 5, "cinq pixels de sable dans la chambre sèche");
        return sum / double(count);
    };
    const auto start = centre(dry);
    for (int step = 0; step < 80; ++step) {
        dry.step();
        wet.step();
        wet.visitFluid([&](const auto &patch, int64_t amount, double) {
            if (patch.x0 > wall)
                require(amount == 0, "eau dans la chambre sèche");
        });
        require(multi::norm(centre(dry) - centre(wet)) < 1e-8, "force transmise à travers la roche");
    }
    require(centre(dry).y > start.y + .5, "le grain témoin doit tomber");
}

void checkSeparatedPorosity(int coupling) {
    constexpr int w = 480, h = 270, wall = 234;
    std::vector<uint8_t> in(w * h, SBX_AIR);
    for (int y = 0; y < h; ++y) {
        in[y * w + wall] = SBX_ROCHE;
        if (y >= 132)
            std::fill_n(in.begin() + y * w + wall + 1, w - wall - 1, SBX_EAU);
    }
    SbxScene scene{w, h, in.data(), nullptr, nullptr, 1};
    cfd::World empty(scene, &coupling);
    for (int y = -2; y <= 2; ++y)
        for (int x = -2; x <= 2; ++x)
            if (x * x + y * y <= 4)
                in[(132 + y) * w + 230 + x] = SBX_SABLE;
    cfd::World grain(scene, &coupling);
    auto right = [&](const cfd::World &world) {
        std::vector<double> volumes;
        world.visitFluid([&](const auto &patch, int64_t, double open) {
            if (patch.x0 > wall)
                volumes.push_back(open);
        });
        return volumes;
    };
    require(right(empty) == right(grain), "le sable modifie le volume des pores derrière la roche");
    require(empty.budget().water == grain.budget().water && grain.budget().sand == 13 * multi::quantum,
            "volumes initiaux de la cloison");
    std::vector<uint8_t> a(w * h), b(w * h);
    empty.draw(a.data());
    grain.draw(b.data());
    for (int y = 0; y < h; ++y)
        require(
            std::equal(a.begin() + y * w + wall + 1, a.begin() + (y + 1) * w, b.begin() + y * w + wall + 1),
            "le sable relève la surface derrière la cloison");
}

void checkBrushSlot(int coupling) {
    constexpr int w = 960, h = 540, x = 480, y = 150;
    std::vector<uint8_t> in(w * h, SBX_AIR), out(in.size());
    for (int row = 0; row < h; ++row)
        for (int col = x - 3; col <= x + 3; ++col)
            if (col != x)
                in[row * w + col] = SBX_ROCHE;
    SbxScene scene{w, h, in.data(), nullptr, nullptr, 1};
    cfd::World world(scene, &coupling);
    for (int n = 0; n < 10; ++n) {
        world.add(x, y, 2, SBX_SABLE);
        world.draw(out.data());
        require(std::count(out.begin(), out.end(), SBX_SABLE) == 5 &&
                    world.budget().sand == 5 * multi::quantum,
                "dépôt compté plusieurs fois dans la fente");
        for (int j = y - 2; j <= y + 2; ++j)
            require(world.pixel(x, j).materiau == SBX_SABLE, "fente mal remplie");
    }
}

void checkDistantRock(int coupling) {
    constexpr int w = 960, h = 540;
    std::vector<uint8_t> in(w * h, SBX_AIR), a(in.size()), b(in.size());
    std::fill(in.begin() + w * (h / 2), in.end(), SBX_EAU);
    SbxScene scene{w, h, in.data(), nullptr, nullptr, 1};
    cfd::World pond(scene, &coupling);
    for (int y = 0; y < 20; ++y)
        std::fill_n(in.begin() + y * w + w - 20, 20, SBX_ROCHE);
    cfd::World rock(scene, &coupling);
    for (int n = 0; n <= 100; ++n) {
        if (n == 0 || n == 100) {
            pond.draw(a.data());
            rock.draw(b.data());
            for (size_t i = 0; i < a.size(); ++i)
                require((a[i] == SBX_EAU) == (b[i] == SBX_EAU), "une roche sèche éloignée modifie le bassin");
            require(pond.budget().water == rock.budget().water, "masse du bassin au repos");
        }
        if (n < 100) {
            pond.step();
            rock.step();
        }
    }
}
void checkInitialSand(int coupling) {
    auto scene = sbx::construireScene(*sbx::trouverScene("chute"), 320, 180, 1);
    cfd::World world(scene.contrat(), &coupling);
    std::vector<uint8_t> image(scene.materiaux.size());
    world.draw(image.data());
    for (size_t i = 0; i < image.size(); ++i) {
        const bool sand = scene.materiaux[i] == SBX_SABLE;
        require((image[i] == SBX_SABLE) == sand, "contour du sable au chargement");
        if (sand) {
            const auto p = world.pixel(i % 320, i / 320);
            require(p.materiau == SBX_SABLE && p.temperature == scene.temperature[i],
                    "température du sable initial");
        }
    }
}

void checkThinFilmVolume(int coupling) {
    constexpr int w = 128, h = 96, left = 16, right = 42, top = 16, bottom = 48;
    sbx::Configuration cfg;
    require(sbx::lireConfiguration(coupling ? "cfd-dem-moyenne" : "cfd-dem-resolu", cfg), "préréglage CFD");
    for (int drops : {0, 1, 2}) {
        std::vector<uint8_t> in(w * h, SBX_ROCHE);
        for (int y = top; y < bottom; ++y) {
            std::fill(in.begin() + y * w + left, in.begin() + y * w + right, SBX_AIR);
            std::fill_n(in.begin() + y * w + 80, 10, SBX_AIR); // poche d’air isolée
        }
        for (int i = 0; i < drops; ++i)
            in[(bottom - 1) * w + left + 9 + i] = SBX_EAU;
        cfd::World world({w, h, in.data(), nullptr, nullptr, 1}, &coupling);
        const auto &m = *cfg.moteur;
        m.avancer(&world, 500);
        const auto initial = world.budget();
        require(initial.water == drops * multi::quantum, "masse initiale du film");
        std::vector<uint8_t> before(in.size()), after(in.size());
        m.materiaux(&world, before.data());
        std::vector<SbxBande> box;
        for (int y = top; y < bottom; ++y)
            box.push_back({y, left, right});
        for (int spare = 0; spare <= drops; ++spare) {
            box.back().x0 = left + spare;
            const bool accepted = m.occuper(&world, box.data(), int(box.size()));
            if (accepted != (spare == drops))
                std::fprintf(stderr, "couplage %d, gouttes %d, place %d, accepté %d\n", coupling, drops, spare, accepted);
            require(accepted == (spare == drops), "la capacité doit être calculée avec les quanta du film");
            m.materiaux(&world, after.data());
            if (!accepted) {
                require(after == before && initial.energy == world.budget().energy,
                        "refus atomique du volume");
            } else {
                m.avancer(&world, 20);
                m.materiaux(&world, after.data());
                require(world.budget().water == initial.water &&
                            std::count(after.begin(), after.end(), SBX_EAU) == drops,
                        "masse visible du film");
                for (int i = 0; i < spare; ++i)
                    require(after[(bottom - 1) * w + left + i] == SBX_EAU, "film déplacé dans sa poche");
            }
        }
    }
}

void checkFilmBetweenBodies(int coupling) {
    constexpr int w = 448, h = 96, y = 55, left = 27, door = 31, right = 47;
    // Les trois pixels de gauche appartiennent à la même maille dans les
    // deux couplages. Une goutte y forme un film invisible après relaxation.
    std::vector<uint8_t> in(w * h, SBX_ROCHE);
    std::fill(in.begin() + y * w + left, in.begin() + y * w + right, SBX_AIR);
    in[y * w + left + 1] = SBX_EAU;
    sbx::Configuration cfg;
    require(sbx::lireConfiguration(coupling ? "cfd-dem-moyenne" : "cfd-dem-resolu", cfg), "préréglage CFD");
    const auto &m = *cfg.moteur;
    for (bool fixedWall : {true, false}) {
        cfd::World world({w, h, in.data(), nullptr, nullptr, 1}, &coupling);
        std::vector<SbxBande> bodies{{y, left, left + 1}, {y, door, door + 1}};
        if (fixedWall) bodies.push_back({y, door, door + 1});
        auto place = [&] { return m.occuper(&world, bodies.data(), int(bodies.size())) != 0; };
        require(place(), "pose des deux corps autour de la goutte");
        m.avancer(&world, 500);
        std::vector<uint8_t> before(in.size()), after(in.size());
        m.materiaux(&world, before.data());
        const auto initial = world.budget();
        require(initial.water == multi::quantum && std::count(before.begin(), before.end(), SBX_EAU) == 0,
                "la goutte doit former un film sous le seuil d’affichage");
        bodies[1] = {y, left + 1, door + 1, SBX_BANDE_MOBILE};
        require(!place(), "une silhouette seule conserve la poche");
        bodies[0].role = SBX_BANDE_AUTRE_ACTEUR;
        require(place() == !fixedWall, "seul le croisement avec une sortie libre déplace le film");
        m.materiaux(&world, after.data());
        require(world.budget().water == initial.water, "masse du film au croisement");
        if (fixedWall) {
            require(after == before && world.budget().energy == initial.energy, "refus atomique à la paroi fixe");
        } else {
            // Le canal de droite doit encore contenir précisément une goutte.
            bodies.push_back({y, door + 1, right});
            require(!place(), "le canal de destination contient encore le film");
            ++bodies.back().x0;
            require(place(), "un pixel libre suffit au film transféré");
            m.avancer(&world, 10);
            require(world.pixel(door + 1, y).materiau == SBX_EAU && world.budget().water == initial.water,
                    "la goutte se retrouve dans le canal de destination");
        }
    }
}

void checkBrushRelease(int coupling) {
    constexpr int w = 160, h = 90, x = 65, y = 10;
    std::vector<uint8_t> in(w * h, SBX_AIR);
    SbxScene scene{w, h, in.data(), nullptr, nullptr, 1};
    cfd::World world(scene, &coupling);
    world.add(x, y, 2, SBX_SABLE);
    world.step();
    world.add(x, y, 2, SBX_SABLE);
    require(world.budget().sand == 13 * multi::quantum, "le pinceau fragmente un grain en cours de départ");
    for (int i = 0; i < 100; ++i)
        world.step();
    world.add(x, y, 2, SBX_SABLE);
    require(world.budget().sand == 26 * multi::quantum, "le pinceau doit reprendre après le départ du grain");
}

void checkSandShelf(int coupling, bool hole) {
    constexpr int w = 1920, h = 240, mid = w / 2, shelf = 159;
    std::vector<uint8_t> in(w * h, SBX_AIR);
    for (int x = 0; x < w; ++x)
        if (!hole || std::abs(x - mid) > 9)
            in[shelf * w + x] = SBX_ROCHE;
    SbxScene scene{w, h, in.data(), nullptr, nullptr, 1};
    cfd::World world(scene, &coupling);
    world.add(mid, 100, 3, SBX_SABLE);
    bool crossed = false;
    for (int step = 0; step < 600; ++step) {
        world.step();
        world.visitSand([&](multi::Vec p, int64_t) { crossed |= p.y * world.domain.dy > shelf + 1; });
        require(hole || !crossed, "sable derrière une membrane pleine d'un pixel en grande résolution");
    }
    require(world.budget().sand == 29 * multi::quantum && crossed == hole,
            "passage d’un grain dans l’ouverture de la membrane");
}
} // namespace

int main() {
    for (int coupling : {0, 1}) {
        checkInitialSand(coupling);
        checkBrushSlot(coupling);
        checkBrushRelease(coupling);
        checkThinFilmVolume(coupling);
        checkFilmBetweenBodies(coupling);
        checkSandShelf(coupling, false);
        checkSandShelf(coupling, true);
        checkSeparatedPorosity(coupling);
        checkDistantRock(coupling);
        checkSeparatedGrain(coupling);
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
