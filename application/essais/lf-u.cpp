#include "../../implementations/liquidfun/world.hpp"
#include "scenes.hpp"

#include <cstdlib>

namespace {
// Flood below the rim so that the open sky does not connect sealed compartments.
// A splash may rise above the rim. It must not land in a dry cavity.
std::vector<int> compartments(const sbx::Scene &scene, int &count) {
    const auto &grid = scene.materiaux;
    const int w = scene.largeur, h = scene.hauteur;
    const auto firstRock = std::find(grid.begin(), grid.end(), SBX_ROCHE);
    const int rim = int(firstRock - grid.begin()) / w;
    std::vector<int> labels(grid.size()), queue;
    std::fill_n(labels.begin(), rim * w, -1);
    count = 0;
    for (int i = rim * w; i < w * h; ++i) {
        if (grid[i] != SBX_EAU || labels[i])
            continue;
        ++count;
        queue.assign(1, i);
        labels[i] = count;
        auto visit = [&](int k) {
            if (grid[k] != SBX_ROCHE && !labels[k]) {
                labels[k] = count;
                queue.push_back(k);
            }
        };
        for (size_t j = 0; j < queue.size(); ++j) {
            const int k = queue[j], x = k % w, y = k / w;
            if (x > 0)
                visit(k - 1);
            if (x + 1 < w)
                visit(k + 1);
            if (y > rim)
                visit(k - w);
            if (y + 1 < h)
                visit(k + w);
        }
    }
    return labels;
}

void leveling(int w, int h, bool closed, bool dryRight) {
    const char *name = closed ? "u-ferme" : "u-ouvert";
    auto scene = sbx::construireScene(*sbx::trouverScene(name), w, h, 1);
    if (dryRight)
        for (int y = 0; y < h; ++y) {
            auto row = scene.materiaux.begin() + y * w;
            // A modest head in the single-arm control avoids a real overflow.
            std::replace(row + (y < h / 2 ? 0 : w / 2), row + w, SBX_EAU, SBX_AIR);
        }
    auto fail = [&](const char *why, int step, int x, int y) {
        std::fprintf(stderr, "%s %dx%d, droite %s, pas %d, pixel (%d, %d) : %s\n", name, w, h,
                     dryRight ? "sèche" : "remplie", step, x, y, why);
        std::exit(1);
    };
    int components;
    const auto labels = compartments(scene, components);
    if (components != (closed && !dryRight ? 2 : 1))
        fail("géométrie initiale du tube", 0, -1, -1);
    std::vector<std::pair<int, int>> drySpans;
    for (int i = 0; i < w * h;) {
        if (labels[i]) {
            ++i;
            continue;
        }
        const int start = i;
        while (i < w * h && !labels[i])
            ++i;
        drySpans.emplace_back(start, i);
    }
    liquid::World world(scene.contrat(), nullptr);
    const auto volume = std::count(scene.materiaux.begin(), scene.materiaux.end(), SBX_EAU);
    std::vector<int> origin(world.waterParticleCount());
    std::vector<bool> previousRight(origin.size());
    std::vector<uint8_t> frame(labels.size());
    bool reachedRight = false, crossedPassage = false;
    for (int step = 0; step <= 800; ++step) {
        if (step)
            world.step();
        int64_t total = 0, right = 0;
        world.visitWater([&](int i, multi::Vec p, int64_t pixels) {
            if (!(p.x >= 0 && p.x < world.domain.nx && p.y >= 0 && p.y < world.domain.ny))
                fail("particule hors du domaine", step, -1, -1);
            const int x = int(p.x * world.domain.dx), y = int(p.y * world.domain.dy);
            const int compartment = labels[y * w + x];
            if (!compartment)
                fail("particule dans la roche ou une zone sèche", step, x, y);
            if (!step && compartment <= 0)
                fail("particule initiale hors du tube", step, x, y);
            if (!step)
                origin[i] = compartment;
            if (compartment > 0 && origin[i] != compartment)
                fail("particule passée dans l’autre compartiment", step, x, y);
            if (step && !previousRight[i] && x >= w / 2 && labels[y * w + w / 2] > 0)
                crossedPassage = true;
            previousRight[i] = x >= w / 2;
            total += pixels;
            if (x >= 3 * w / 4)
                right += pixels;
        });
        if (total != volume)
            fail("volume d’eau modifié", step, -1, -1);
        if (!step && dryRight && right)
            fail("bras initialement humide", step, -1, -1);
        reachedRight |= right > volume / 100;
        world.draw(frame.data());
        for (const auto &[start, end] : drySpans) {
            const auto it = std::find(frame.begin() + start, frame.begin() + end, SBX_EAU);
            if (it != frame.begin() + end) {
                const int k = int(it - frame.begin());
                fail("pixel d’eau visible en zone sèche", step, k % w, k / w);
            }
        }
    }
    if (dryRight && !closed && !(reachedRight && crossedPassage))
        fail("le bras ouvert ne reçoit pas d’eau", 800, -1, -1);
}
// A vertical wall through the interior of a mesh cell also separates source
// samples, a brush stroke, and both forms of the rendered water surface.
void thinWall(int wall, int material, bool brush, bool both) {
    constexpr int w = 641, h = 256, r = 8;
    std::vector<uint8_t> grid(w * h, SBX_AIR), frame(grid.size());
    int64_t expected[2]{};
    const int cx = both ? wall : wall - r;
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x) {
            if (x == wall) {
                grid[y * w + x] = SBX_ROCHE;
                continue;
            }
            const int dx = x - cx, dy = y - h / 4;
            const bool supplied = brush ? dx * dx + dy * dy <= r * r
                                        : y > h / 2 && x >= wall - 25 && x < (both ? wall + 17 : wall);
            if (supplied) {
                ++expected[x > wall];
                if (!brush)
                    grid[y * w + x] = material;
            }
        }
    liquid::World world({w, h, grid.data(), nullptr, nullptr, 1}, nullptr);
    if (brush)
        world.add(cx, h / 4, r, material);
    for (int step = 0; step <= 200; ++step) {
        if (step)
            world.step();
        auto fail = [&](const char *why, int x, int y) {
            std::fprintf(stderr, "cloison x=%d, %s, %s, pas %d, pixel (%d, %d) : %s\n", wall,
                         material == SBX_EAU ? "eau" : "sable", brush ? "pinceau" : "scène", step, x, y, why);
            std::exit(1);
        };
        int64_t actual[2]{};
        auto sample = [&](multi::Vec p, int64_t pixels) {
            const int x = int(p.x * world.domain.dx);
            if (x == wall)
                fail("centre dans la roche", x, int(p.y * world.domain.dy));
            actual[x > wall] += pixels;
        };
        if (material == SBX_EAU)
            world.visitWater([&](int, multi::Vec p, int64_t n) { sample(p, n); });
        else
            world.visitSand(sample);
        if (actual[0] != expected[0] || actual[1] != expected[1])
            fail("volume transféré entre les deux côtés", -1, -1);
        world.draw(frame.data());
        for (int y = 0; y < h; ++y) {
            auto row = frame.begin() + y * w;
            if (!both) {
                const auto leak = std::find(row + wall + 1, row + w, material);
                if (leak != row + w)
                    fail("matière visible du côté sec", int(leak - row), y);
            }
            for (int x = wall - 1; x <= wall + 1; ++x)
                if (world.pixel(x, y).materiau != row[x])
                    fail("désaccord entre l’inspecteur et l’image", x, y);
        }
    }
}
} // namespace

int main() {
    for (int material : {SBX_EAU, SBX_SABLE}) {
        thinWall(255, material, false, false);
        thinWall(251, material, false, true);
        thinWall(251, material, true, true);
        thinWall(255, material, true, false);
    }
    for (bool closed : {false, true}) {
        leveling(320, 180, closed, false);
        leveling(960, 540, closed, false);
        leveling(960, 540, closed, true);
        leveling(1920, 1080, closed, false);
    }
}
