#include "../../engines/lgca/world.hpp"
#include "../../engines/multiphase/verify.hpp"
#include "configuration.hpp"
#include "scenes.hpp"
#include "appui_granulaire.hpp"

namespace lgca {
struct NativeTrial {
    static std::vector<int64_t> rightIsland(const World &world) {
        std::vector<int64_t> state;
        for (int k = 0; k < world.mesh.size(); ++k) {
            if (world.mesh.patches[k].x0 < 38) continue;
            for (int q = 0; q <= 4; ++q) {
                const auto &s = world.grid[k].sand[q], &w = world.grid[k].water[q];
                state.insert(state.end(), {s.count, s.heat, w.count, w.heat});
            }
        }
        return state;
    }
    static void run(int drop, Direction from, Direction to, bool pore, bool accepted) {
        constexpr int h = 8;
        std::vector<uint8_t> air(h*h, SBX_AIR);
        World world({h, h, air.data(), nullptr, nullptr, 1, nullptr, 0, SBX_ABSORPTION}, nullptr);
        const int row = 4;
        const int src = world.mesh.at(4, row), dst = world.mesh.at(4, row + drop);
        auto &a = world.grid[src], &b = world.grid[dst];
        auto &donor = pore ? a.sand[from] : a.water[from];
        donor = {1, pore ? 84 : 21}; // 21 units of heat for each unit of donor mass
        if (pore) { a.ns = 1; world.pores[src][from] = {1, 1}; }
        else a.nw = 1;
        b.sand[to] = {1, 117};
        b.ns = 1;
        world.pores[dst][to] = {1, 0};
        // Read stocks directly from integer channel populations, material masses,
        // geometry and internal heat, separately from level(), budget() and the ledger.
        const auto stocks = [&] {
            SbxEnergieMouillage s{};
            for (int k : {src, dst}) for (int q = 0; q < 5; ++q) {
                const auto &site = world.grid[k];
                const int bound = world.pores[k][q].filled;
                const int mass = site.water[q].count + 3 * site.sand[q].count + bound;
                s.potential += mass * 2 * (h - 1 - (k == src ? row : row + drop));
                s.kinetic += mass * (q != rest);
                s.surface -= 8 * bound;
                s.thermal += site.water[q].heat + site.sand[q].heat;
            }
            return s;
        };
        const auto start = stocks();
        const auto donorHeat = donor.heat;
        const int n = world.takeWater(src, dst, 1, pore);
        const auto end = stocks(), log = world.wettingEnergy();
        multi::require(n == int(accepted) && world.pores[dst][to].filled == n &&
                           donorHeat - donor.heat == 21 * n && a.ns + b.ns == (pore ? 2 : 1) &&
                           a.nw + world.pores[src][from].filled + world.pores[dst][to].filled == 1,
                       "le paquet LGCA emporte sa chaleur et sa masse");
        multi::require(log.potential == end.potential - start.potential && log.potential == -2 * drop * n &&
                           log.kinetic == end.kinetic - start.kinetic && log.kinetic == ((to != rest) - (from != rest)) * n &&
                           log.surface == end.surface - start.surface && log.surface == (pore ? 0 : -8 * n) &&
                           log.thermal == end.thermal - start.thermal &&
                           log.thermal + log.potential + log.kinetic + log.surface == 0,
                       "les quatre stocks LGCA se compensent à l’unité près");
    }
};
} // namespace lgca

namespace {
void impact() {
    constexpr int w = 12, h = 48;
    std::vector<uint8_t> grid(w * h, SBX_AIR);
    grid[2 * w + 5] = SBX_SABLE;
    SbxScene scene{w, h, grid.data(), nullptr, nullptr, 1};
    lgca::World gas(scene, nullptr);
    const auto initial = gas.budget();
    for (int i = 0; i < 100; ++i) {
        gas.step();
        multi::require(gas.budget().energy == initial.energy,
                       "conservation entière à chaque collision et propagation");
    }
    bool heated = false;
    for (int x = 0; x < w; ++x) {
        const auto p = gas.pixel(x, h - 1);
        heated |= p.materiau == SBX_SABLE && p.temperature > 200;
    }
    multi::require(heated, "conversion de la chute en chaleur après impact");
}

void brush() {
    constexpr int w = 960, h = 540, cx = 480, cy = 100;
    std::vector<uint8_t> initial(w * h, SBX_AIR), frame(initial.size());
    initial[(cy + 1) * w + cx + 2] = SBX_ROCHE;
    auto expected = initial;
    lgca::World world({w, h, initial.data(), nullptr, nullptr, 1}, nullptr);
    auto paint = [&](int x, int m) {
        for (int y = cy - 2; y <= cy + 2; ++y)
            for (int i = x - 2; i <= x + 2; ++i)
                if ((i - x) * (i - x) + (y - cy) * (y - cy) <= 4 && expected[y * w + i] == SBX_AIR)
                    expected[y * w + i] = m;
        world.add(x, cy, 2, m);
        world.draw(frame.data());
        multi::require(frame == expected, "géométrie du pinceau en pause");
        const auto b = world.budget();
        multi::require(b.water == std::count(expected.begin(), expected.end(), SBX_EAU) * multi::quantum &&
                           b.sand == std::count(expected.begin(), expected.end(), SBX_SABLE) * multi::quantum,
                       "masse des disques superposés");
        for (int j = cy - 5; j <= cy + 5; ++j)
            for (int i = cx - 5; i <= cx + 7; ++i) {
                const auto p = world.pixel(i, j);
                multi::require(p.materiau == expected[j * w + i], "inspecteur du pinceau");
                if (p.materiau == SBX_EAU || p.materiau == SBX_SABLE)
                    multi::require(p.a_etat && p.temperature == (p.materiau == SBX_EAU ? 180 : 220),
                                   "température du pinceau");
            }
    };
    for (int click = 0; click < 12; ++click)
        paint(cx, SBX_EAU);
    multi::require(world.budget().water == 13 * multi::quantum, "13 pixels au douzième clic");
    paint(cx + 2, SBX_SABLE);
    paint(cx + 3, SBX_EAU);
    const auto before = world.budget();
    for (int i = 0; i < 120; ++i)
        world.step();
    world.draw(frame.data());
    multi::require(std::count(frame.begin(), frame.end(), SBX_EAU) * multi::quantum == before.water &&
                       std::count(frame.begin(), frame.end(), SBX_SABLE) * multi::quantum == before.sand &&
                       world.budget().energy == before.energy,
                   "volumes visibles et énergie après la chute");
    multi::require(world.pixel(cx, cy).materiau == SBX_AIR, "le dépôt peut quitter le disque");
}

void consolidatedBed() {
    constexpr int w = 96, h = 64, top = 34, x = 47;
    std::vector<uint8_t> grid(w*h, SBX_AIR);
    std::fill(grid.begin() + top*w, grid.end(), SBX_SABLE);
    lgca::World world({w, h, grid.data(), nullptr, nullptr, 1, nullptr, 0, SBX_EMPREINTES}, nullptr);
    const auto bedTop = [&] {
        int y = top - 4;
        while (y < h && world.pixel(x, y).materiau != SBX_SABLE) ++y;
        return y;
    };
    auto press = [&] {
        const SbxAppuiSable load{x, x+1, bedTop(), .15f, 0};
        const double before = world.sandLoadEnergy().external_work;
        multi::require(world.loadSand(&load, 1) == 1, "contact de la couche porteuse LGCA");
        return world.sandLoadEnergy().external_work - before;
    };
    for (int n = 0; n < 8; ++n) press();
    multi::require(world.sandLoadEnergy().external_work > 0 && press() == 0, "la colonne est durcie");
    world.add(x, 5, 0, SBX_SABLE);
    multi::require(press() == 0, "un dépôt distant ne modifie pas la portance du sol");
    const SbxAppuiSable upper{x, x+1, 5, .15f, 0};
    world.loadSand(&upper, 1);
    multi::require(press() == 0, "les deux couches d’une colonne gardent leurs propres appuis");
    const int exposed = bedTop();
    world.add(x, exposed-1, 0, SBX_SABLE);
    multi::require(press() > 0 && press() == 0,
                   "un grain neuf sur le sol durci offre une seule nouvelle couche meuble");
}

void depositedAndFallingGrain() {
    constexpr int w = 96, h = 64, x = 47, top = 34;
    std::vector<uint8_t> grid(w*h, SBX_AIR);
    for (int y = 0; y < h; ++y) for (int i = 0; i < w; ++i)
        grid[y*w+i] = i < 3 || i >= w-3 || y >= h-4 ? SBX_ROCHE : y >= top ? SBX_SABLE : SBX_AIR;
    const auto run = [&](int release, int source, bool settled) {
        lgca::World world({w,h,grid.data(),nullptr,nullptr,1,nullptr,0,SBX_EMPREINTES}, nullptr);
        const auto surface = [&] {
            int y = top - 4;
            while (y < h && world.pixel(x, y).materiau != SBX_SABLE) ++y;
            return y;
        };
        const auto press = [&] {
            const SbxAppuiSable foot{x, x+1, surface(), .15f, 0};
            const auto before = world.sandLoadEnergy();
            multi::require(world.loadSand(&foot, 1) == 1, "semelle sur le lit LGCA");
            return world.sandLoadEnergy().external_work - before.external_work;
        };
        for (int i = 0; i < 12; ++i) press();
        if (source == 1) world.add(x, release, 0, SBX_SABLE);
        for (int i = release; i < top + int(settled); ++i) world.step();
        if (source == 2) world.add(x, top, 0, SBX_SABLE);
        multi::require(surface() == top + (source == 0) && world.pixel(x, top+1).materiau == SBX_SABLE,
                       "arrivée du grain supplémentaire sur la couche durcie");
        const double kinetic = world.budget().kinetic;
        const double work = press();
        const double dK = world.budget().kinetic - kinetic;
        multi::require((work > 0) == (source != 0) && press() == 0,
                       "seul le grain neuf peut céder, après une chute ou un dépôt sur place");
        return std::pair<double,double>{work, work - dK};
    };
    for (int release : {5, 15}) for (bool settled : {false, true}) {
        run(release, 0, settled);
        const auto fallen = run(release, 1, settled), brushed = run(release, 2, settled);
        multi::require(fallen.second == brushed.second && (!settled || fallen.first == brushed.first),
                       "à vitesse égale le travail est indépendant du mode d’arrivée du grain");
    }
}

void transportSansAppui() {
    constexpr int w = 72, h = 42;
    std::vector<uint8_t> grid(w*h, SBX_AIR), ref(w*h), measured(w*h);
    for (int y = h/2; y < h; ++y) for (int x = 0; x < w; ++x)
        grid[y*w+x] = y > 2*h/3 ? SBX_SABLE : x < w/2 ? SBX_EAU : SBX_AIR;
    for (unsigned flags : {0u, unsigned(SBX_ABSORPTION)}) {
        SbxScene scene{w,h,grid.data(),nullptr,nullptr,1,nullptr,0,flags};
        lgca::World plain(scene, nullptr);
        scene.interactions |= SBX_EMPREINTES;
        lgca::World tracked(scene, nullptr);
        for (int tick = 0; tick < 64; ++tick) {
            for (auto *world : {&plain, &tracked}) {
                if (tick >= 8 && tick % 8 == 0) world->add(24 + tick/8, 5, 1, SBX_SABLE);
                if (tick % 7 == 0) {
                    const SbxBande body{h/2 + tick%3, 18 + tick%4, 22 + tick%4, SBX_BANDE_MOBILE};
                    multi::require(multi::Bridge<lgca::World>::occupy(world, &body, 1), "corps dans le témoin LGCA");
                }
                world->step();
            }
            plain.draw(ref.data()); tracked.draw(measured.data());
            multi::require(measured == ref, "même transport LGCA avec ou sans suivi de la terre meuble");
            plain.readSaturation(ref.data()); tracked.readSaturation(measured.data());
            const auto a = plain.budget(), b = tracked.budget();
            multi::require(ref == measured && a.water == b.water && a.sand == b.sand && a.energy == b.energy &&
                               a.kinetic == b.kinetic && a.potential == b.potential && a.thermal == b.thermal,
                           "mêmes stocks détaillés sur les chemins LGCA spécialisés");
        }
    }
}

void wettingEnergy() {
    lgca::NativeTrial::run(-1, lgca::south, lgca::rest, false, true);
    lgca::NativeTrial::run(1, lgca::rest, lgca::east, false, true);
    lgca::NativeTrial::run(1, lgca::north, lgca::east, true, true);
    lgca::NativeTrial::run(-1, lgca::north, lgca::rest, true, false);
    constexpr int w = 48, h = 28;
    std::vector<uint8_t> material(w * h, SBX_AIR), frame(w * h);
    std::vector<int16_t> temperature(w * h, 100);
    for (int y = h / 2; y < h; ++y)
        for (int x = 0; x < w; ++x) {
            material[y * w + x] = y < 3 * h / 4 ? SBX_EAU : SBX_SABLE;
            if (material[y * w + x] == SBX_SABLE) temperature[y * w + x] = 270;
        }
    SbxScene scene{w, h, material.data(), temperature.data(), nullptr, 1, nullptr, 0, SBX_ABSORPTION};
    lgca::World world(scene, nullptr);
    const auto initial = world.budget();
    for (int step = 0; step < 80; ++step) {
        world.step();
        const auto b = world.budget();
        const auto water = world.waterStorage();
        multi::require(b.energy == initial.energy && b.sand == initial.sand && b.water == initial.water,
                       "énergie entière et masses pendant le mouillage");
        world.draw(frame.data());
        multi::require(std::count(frame.begin(), frame.end(), SBX_EAU) * multi::quantum == water.libre &&
                           water.retenue > 0 && water.libre + water.retenue == b.water &&
                           water.retenue <= initial.sand / 4,
                       "le stock lié provient des paquets libres et respecte le volume poreux");
    }
}

void thermalFingerprint() {
    constexpr int w = 12, h = 8, i = (h - 1) * w + 7;
    sbx::Configuration config;
    multi::require(sbx::lireConfiguration("lgca-thermique", config), "préréglage thermique");
    std::vector<uint8_t> material(w * h, SBX_AIR), frame(w * h);
    std::vector<int16_t> temperature(w * h, 180);
    const SbxScene scene{w, h, material.data(), temperature.data(), nullptr, 1};
    const auto &m = *config.moteur;
    auto state = [&] {
        void *world = config.creer(scene);
        multi::require(world != nullptr, "création du monde thermique");
        m.avancer(world, 1);
        m.materiaux(world, frame.data());
        const auto hash = sbx::empreinteEtat(m, world, w, h);
        m.detruire(world);
        return hash;
    };
    multi::require(state() == 0, "monde d’air sans état");
    material[i] = SBX_EAU;
    const auto cold = state();
    const auto coldFrame = frame;
    temperature[i] += 100;
    const auto warm = state();
    multi::require(cold && warm && cold != warm && frame == coldFrame,
                   "la température seule change l’empreinte même lorsque (0,0) est de l’air");
}

void tube(int w, bool closed, bool dryArm) {
    const int h = w * 9 / 16;
    auto scene = sbx::construireScene(*sbx::trouverScene(closed ? "u-ferme" : "u-ouvert"), w, h);
    if (dryArm)
        for (int y = 0; y < h; ++y)
            for (int x = w / 2; x < w; ++x)
                if (scene.materiaux[y * w + x] == SBX_EAU)
                    scene.materiaux[y * w + x] = SBX_AIR;
    lgca::World world(scene.contrat(), nullptr);
    const auto initial = world.budget();
    std::vector<uint8_t> frame(scene.materiaux.size());
    auto top = [&](int x0, int x1) {
        std::vector<int> ys;
        for (int x = x0; x < x1; ++x) {
            int y = 0;
            while (y < h && frame[y * w + x] != SBX_EAU)
                ++y;
            ys.push_back(y);
        }
        std::sort(ys.begin(), ys.end());
        return ys[ys.size() / 2];
    };
    const int left0 = h / 4, right0 = dryArm ? h : h * 3 / 5;
    for (int t = 0; t <= 1500; ++t) {
        if (t)
            world.step();
        if (t % 50)
            continue;
        world.draw(frame.data());
        const auto b = world.budget();
        multi::require(b.water == initial.water && b.sand == 0 && b.energy == initial.energy,
                       "masse et énergie exactes dans le U");
        multi::require(std::count(frame.begin(), frame.end(), SBX_EAU) * multi::quantum == b.water,
                       "volume visible dans le U");
        int left = top(w / 5, w / 4), right = top(w * 3 / 4, w * 4 / 5);
        if (closed) {
            multi::require(std::abs(left - left0) <= std::ceil(world.domain.dy) &&
                               std::abs(right - right0) <= std::ceil(world.domain.dy),
                           "cloison étanche du U");
            if (dryArm)
                for (int y = 0; y < h; ++y)
                    multi::require(std::find(frame.begin() + y * w + w / 2, frame.begin() + (y + 1) * w,
                                             SBX_EAU) == frame.begin() + (y + 1) * w,
                                   "bras fermé et sec à chaque contrôle");
        } else if (t == 1500)
            multi::require(right < h && std::abs(left - right) <= std::ceil(world.domain.dy),
                           "le passage ouvert met les deux bras à niveau");
    }
}
} // namespace

int main() {
    wettingEnergy();
    essai::appuiGranulaire<lgca::World>(0.);
    essai::cheminGranulaire<lgca::World>(lgca::NativeTrial::rightIsland);
    consolidatedBed();
    depositedAndFallingGrain();
    transportSansAppui();
    multi::verify<lgca::World>();
    impact();
    brush();
    thermalFingerprint();
    for (bool closed : {false, true})
        for (bool dry : {false, true})
            for (int w : {160, 960})
                tube(w, closed, dry);
}
