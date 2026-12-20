#include <sandboxer/principal.h>

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <memory>
#include <stdexcept>
#include <utility>
#include <vector>

namespace {
const sbx_engine& moteur = *sbx_principal_engine();
int modePose = 0;

void verifier(bool condition, const char* message) {
    if (!condition) throw std::runtime_error(message);
}

// Les quantités et l'énergie sont entières. Même un seul quantum perdu échoue.
int64_t eau(const sbx_cycle_budget& b) { return b.free_water + b.retained_water + b.vapor + b.condensate; }
int64_t energie(const sbx_cycle_budget& b) { return b.thermal + b.latent + b.surface + b.potential + b.kinetic; }
int64_t apport(const sbx_cycle_budget& b) {
    return b.heat_input + b.external_work + b.boundary_energy_in - b.boundary_energy_out;
}

struct Enceinte {
    int w, h;
    std::vector<uint8_t> mat, pores;
    std::vector<uint16_t> vapeur, gouttes;
    std::vector<int16_t> temperature;
    unsigned graine = 1;
    bool ouverte = false;
    int16_t temperatureDehors = 200;
    uint8_t humiditeDehors = 0;
    Enceinte(int largeur, int hauteur, int16_t t = 200)
        : w(largeur), h(hauteur), mat(w*h, SBX_AIR), pores(w*h), vapeur(w*h), gouttes(w*h), temperature(w*h, t) {}
    int i(int x, int y) const { return y * w + x; }
    void rectangle(int x0, int y0, int x1, int y1, int materiau) {
        for (int y = y0; y < y1; ++y)
            for (int x = x0; x < x1; ++x) mat[i(x, y)] = static_cast<uint8_t>(materiau);
    }
};

struct Monde {
    std::unique_ptr<sbx_world, decltype(moteur.world_destroy)> monde{nullptr, moteur.world_destroy};
    sbx_cycle_budget initial;
    int w, h;
    explicit Monde(const Enceinte& e, unsigned options = SBX_WATER_CYCLE, int modeClimat = 0) : w(e.w), h(e.h) {
        const sbx_cycle_setup climat{e.pores.data(), e.vapeur.data(), e.gouttes.data(), e.ouverte,
                                     e.temperatureDehors, e.humiditeDehors};
        const sbx_scene s{w, h, e.mat.data(), e.temperature.data(), nullptr, e.graine, options, &climat};
        const int reglages[] = {modeClimat, modePose};
        monde.reset(moteur.world_create(&s, modeClimat || modePose ? reglages : nullptr));
        verifier(monde != nullptr, "création du monde");
        verifier(moteur.setting(monde.get(), 0, -1) == modeClimat, "réglage du climat");
        verifier(moteur.setting(monde.get(), 1, -1) == modePose &&
                 moteur.setting(monde.get(), 1, 1 - modePose) == modePose, "pose fixée au chargement");
        initial = budget();
    }
    sbx_cycle_budget budget() const {
        sbx_cycle_budget b{};
        verifier(moteur.water_cycle_budget(monde.get(), &b) != 0, "lecture du budget");
        return b;
    }
    sbx_cycle_cell local(int x, int y) const {
        sbx_cycle_cell c{};
        verifier(moteur.water_cycle_cell(monde.get(), x, y, &c) != 0, "lecture du pixel");
        return c;
    }
    void pas(int n) { moteur.step(monde.get(), n); }
    void chaleur(int x, int y, int q) {
        verifier(moteur.water_cycle_add_heat(monde.get(), x, y, q) != 0, "chauffage/refroidissement refusé");
    }
    void bilan() const {
        const auto b = budget();
        verifier(eau(b) == eau(initial) + b.boundary_water_in - b.boundary_water_out + b.added_water,
                 "bilan d'eau après échanges");
        verifier(b.dry_air == initial.dry_air + b.boundary_air_in - b.boundary_air_out, "bilan d'air sec");
        verifier(energie(b) - energie(initial) == apport(b) - apport(initial), "bilan d'énergie");
        sbx_water_storage stocks{};
        verifier(moteur.water_storage(monde.get(), &stocks) && stocks.free_water == b.free_water &&
                 stocks.retained_water == b.retained_water && moteur.water_mass(monde.get()) == eau(b),
                 "désaccord entre stocks publics");
        int64_t v = 0, d = 0, a = 0, libre = 0;
        std::vector<uint8_t> image(w*h), depots(w*h);
        moteur.read_cycle_layers(monde.get(), image.data(), depots.data());
        for (int y = 0; y < h; ++y) for (int x = 0; x < w; ++x) {
            const auto c = local(x, y);
            v += c.vapor; d += c.condensate; a += c.dry_air; libre += c.deposited_water;
            verifier(image[y*w+x] == std::min(c.condensate, uint32_t(255)) &&
                     depots[y*w+x] == std::min(c.deposited_water, uint32_t(255)), "images du condensat et des dépôts");
        }
        verifier(v == b.vapor && d == b.condensate && a == b.dry_air && libre == b.free_water,
                 "la somme des stocks locaux diffère du bilan");
    }
};

void sechageEtEquilibre() {
    // Une coupelle d'un pixel, accessible uniquement par la face du dessus.
    Enceinte sec(9, 7);
    sec.rectangle(0, 4, 9, 7, SBX_ROCK);
    const int grain = sec.i(4,4);
    sec.mat[grain] = SBX_SAND; sec.pores[grain] = 16;
    auto humide = sec;
    std::fill(humide.vapeur.begin(), humide.vapeur.end(), 16);  // air à l'équilibre à 20 °C
    Monde a(sec), b(humide);
    a.pas(12); b.pas(12);
    verifier(a.budget().evaporated_retained > b.budget().evaporated_retained, "l'air sec doit favoriser le séchage");
    std::vector<uint8_t> mat(sec.mat.size());
    moteur.read_materials(a.monde.get(), mat.data());
    verifier(a.budget().vapor > 0 && a.budget().retained_water < 16 && std::count(mat.begin(), mat.end(), SBX_SAND) == 1,
             "l'eau évaporée doit quitter le grain et rejoindre l'air");
    verifier(a.local(4,4).temperature < 200, "le séchage doit refroidir la surface");
    sbx_pixel grainSec{};
    verifier(moteur.inspect(a.monde.get(),4,4,&grainSec) && grainSec.material == SBX_SAND &&
             grainSec.sand_saturation < 255, "saturation du grain après séchage sans absorption");
    a.bilan(); b.bilan();

    auto enfoui = sec;
    enfoui.mat[sec.i(4,3)] = SBX_ROCK;
    Monde isole(enfoui); isole.pas(128); isole.bilan();
    verifier(isole.budget().retained_water == 16 && !isole.budget().evaporated_retained, "grain isolé de l'air");

    humide.mat[grain] = SBX_WATER; humide.pores[grain] = 0;
    Monde equilibre(humide); equilibre.pas(160); equilibre.bilan();
    verifier(equilibre.budget().free_water == 64 && equilibre.budget().vapor == equilibre.initial.vapor &&
             !equilibre.budget().condensate, "surface d'eau à l'équilibre");
    std::fill(humide.vapeur.begin(), humide.vapeur.end(), 0);
    Monde libre(humide); libre.pas(4); libre.bilan();
    const auto f = libre.budget();
    verifier(f.evaporated_free > 0 && f.latent - libre.initial.latent == (f.vapor - libre.initial.vapor) * 480 &&
             f.thermal < libre.initial.thermal, "quantité et signe de la chaleur latente d'évaporation");
    humide.mat[grain] = SBX_ROCK;
    Monde temoin(humide); temoin.pas(300); temoin.bilan();
    verifier(!eau(temoin.budget()) && !temoin.budget().condensed, "un témoin sec doit rester sec");
}

void roseeEtPluie() {
    Enceinte chambre(13, 14);
    chambre.rectangle(0, 12, 13, 14, SBX_ROCK);
    std::fill(chambre.vapeur.begin(), chambre.vapeur.end(), 12);
    auto froide = chambre;
    for (int x = 2; x < 11; ++x) froide.temperature[froide.i(x,12)] = -100;
    Monde temoin(chambre), paroi(froide);
    verifier(paroi.local(6,11).relative_humidity < 100, "air initial sous le point de saturation");
    temoin.pas(3); paroi.pas(3); temoin.bilan(); paroi.bilan();
    verifier(paroi.budget().dew > 0 && !temoin.budget().dew && paroi.budget().free_water > 0,
             "rosée sur paroi froide sous 100 % d'humidité ambiante");
    const auto dep = paroi.budget();
    verifier(dep.latent - paroi.initial.latent == 480 * (dep.vapor - paroi.initial.vapor) &&
             dep.thermal > paroi.initial.thermal, "chaleur libérée par condensation");

    std::fill(chambre.vapeur.begin(), chambre.vapeur.end(), 0);
    chambre.gouttes[chambre.i(6,4)] = 2;
    Monde fines(chambre); fines.pas(64); fines.bilan();
    verifier(!fines.budget().rain_deposited && (fines.budget().evaporated_drops || fines.budget().condensate),
             "une goutte fine doit rester suspendue ou se réévaporer");
    chambre.gouttes[chambre.i(6,4)] = 48;
    Monde pluie(chambre);
    bool chute = false;
    for (int i = 0; i < 80; ++i) {
        pluie.pas(1);
        const auto b = pluie.budget();
        if (b.kinetic > pluie.initial.kinetic && b.potential < pluie.initial.potential) chute = true;
        if (b.rain_deposited) break;
    }
    pluie.bilan();
    verifier(chute && pluie.budget().rain_deposited > 0 && pluie.budget().free_water > 0,
             "chute, énergie du mouvement et dépôt des grosses gouttes à même hauteur");
}

void pluieSurDuSable() {
    Enceinte e(1, 2);
    e.mat[1] = SBX_SAND; e.vapeur[0] = 16; e.gouttes[0] = 96;
    for (const bool absorption : {false, true}) {
        Monde m(e, SBX_WATER_CYCLE | (absorption ? unsigned(SBX_SAND_ABSORPTION) : 0u));
        int64_t maximum = 0;
        for (int i = 0; i < 128; ++i) {
            m.pas(1);
            const auto b = m.budget();
            maximum = std::max(maximum, b.retained_water);
            m.bilan();
        }
        verifier(maximum == (absorption ? 16 : 0) && m.budget().rain_deposited >= 64 && m.budget().free_water > 0,
                 "la pluie doit respecter la capacité des pores et conserver le surplus en eau libre");
    }
}

void chauffageEtFrontiere() {
    Enceinte air(8, 8);
    std::fill(air.vapeur.begin(), air.vapeur.end(), 8);
    Monde ferme(air);
    const auto avant = ferme.local(4,4);
    ferme.chaleur(4,4,8192);
    const auto chaud = ferme.local(4,4);
    verifier(chaud.vapor == avant.vapor && chaud.temperature > avant.temperature &&
             chaud.relative_humidity < avant.relative_humidity && ferme.budget().heat_input == 8192,
             "humidité relative à masse fixe après chauffage");
    ferme.chaleur(4,4,-8192);
    verifier(ferme.local(4,4).temperature == avant.temperature && !ferme.budget().heat_input, "retrait de chaleur");
    ferme.pas(128); ferme.bilan();
    verifier(!ferme.budget().boundary_water_in && !ferme.budget().boundary_water_out, "enceinte fermée");
    air.ouverte = true;
    Monde sortie(air); sortie.pas(128); sortie.bilan();
    verifier(sortie.budget().boundary_water_out > 0 && eau(sortie.budget()) < eau(sortie.initial) &&
             sortie.budget().boundary_air_out > 0 && sortie.budget().boundary_energy_out != 0,
             "vapeur, air et énergie sortants");
    std::fill(air.vapeur.begin(), air.vapeur.end(), 0);
    air.humiditeDehors = 220; air.temperatureDehors = 300;
    Monde entree(air); entree.pas(128); entree.bilan();
    verifier(entree.budget().boundary_water_in > 0 && eau(entree.budget()) > 0 &&
             entree.budget().boundary_air_in > 0 && entree.budget().boundary_energy_in != 0,
             "vapeur, air et énergie entrants");
}

void filmSurParoi() {
    Enceinte e(1, 2);
    e.mat[1] = SBX_ROCK; e.temperature[1] = 0; e.vapeur[0] = 7;
    Monde m(e);
    m.pas(4);
    const auto froid = m.budget();
    verifier(froid.dew && froid.free_water == froid.dew && froid.vapor == 7 - froid.dew &&
             !froid.evaporated_free, "la rosée doit rester sur la paroi froide sous le point de rosée");
    m.chaleur(0, 1, 48000);
    m.pas(40);
    verifier(m.budget().evaporated_free > froid.evaporated_free && m.budget().free_water < froid.free_water,
             "une paroi réchauffée doit permettre au film de sécher");
    m.bilan();
}

void energieDuTransport() {
    for (const int t : {-2732, -2500}) {
        Enceinte e(1, 2, static_cast<int16_t>(t));
        e.vapeur[1] = 1;
        Monde m(e);
        bool passage = false;
        for (int i = 0; i < 96; ++i) {
            m.pas(1);
            const auto b = m.budget();
            verifier(b.thermal >= 0 && !apport(b), "la montée de vapeur ne peut emprunter de chaleur sous le plancher");
            m.bilan();
            passage |= m.local(0,0).vapor != 0;
        }
        verifier(passage == (t > -2732), "la vapeur peut prendre de la hauteur quand sa pesanteur est financée");
    }
}

void cyclesDeChauffage() {
    // Colonne fermée à deux pixels. À chaque impulsion, suivre la phase
    // vapeur, puis attendre l'équilibre après avoir retiré la même chaleur.
    Enceinte e(1, 2);
    e.mat[1] = SBX_WATER;
    e.vapeur[0] = 16;
    Monde m(e);
    for (int rep = 0; rep < 2; ++rep) {
        const auto debut = m.budget();
        m.chaleur(0, 1, 22000);
        m.pas(160);
        const auto chaud = m.budget();
        verifier(chaud.vapor > debut.vapor && chaud.evaporated_free > debut.evaporated_free &&
                 energie(chaud) == energie(debut) + 22000, "évaporation à la suite du chauffage");
        m.chaleur(0, 1, -22000);
        m.pas(640);
        const auto froid = m.budget();
        m.pas(640);
        const auto stable = m.budget();
        verifier(froid.condensed > chaud.condensed && froid.vapor == m.initial.vapor &&
                 froid.free_water == m.initial.free_water && !froid.condensate && !froid.heat_input,
                 "retour à l'équilibre après le retrait de chaleur");
        verifier(froid.vapor == stable.vapor && froid.free_water == stable.free_water &&
                 froid.condensed == stable.condensed && froid.evaporated_free == stable.evaporated_free,
                 "les stocks et les flux doivent rester stables à l'équilibre");
        m.bilan();
    }
}

void resistanceDuSable() {
    Enceinte e(17, 16);
    e.rectangle(0, 7, e.w, 12, SBX_SAND);
    e.rectangle(0, 12, e.w, e.h, SBX_ROCK);
    e.pores[e.i(8,7)] = 8;
    Monde m(e, SBX_WATER_CYCLE | SBX_SAND_FOOTPRINTS);
    // À cette charge la friction du sable sec autorise une empreinte et les
    // ponts capillaires du grain à demi-saturation la retiennent.
    const sbx_sand_load pied{8, 9, 7, 720.f / (512 * e.h), 1};
    auto appuyer = [&] {
        sbx_sand_load_energy energie{};
        verifier(moteur.apply_sand_loads(m.monde.get(), &pied, 1) == 1, "appui sur le sable");
        verifier(moteur.sand_load_energy(m.monde.get(), &energie) != 0, "lecture du travail des appuis");
        return energie.external_work;
    };
    verifier(appuyer() == 0, "le grain humide doit résister à la petite charge");
    m.pas(256);
    verifier(!m.budget().retained_water && appuyer() > 0, "la même charge doit laisser une empreinte après séchage");
    m.bilan();
}

void deplacementsEtOutils() {
    Enceinte e(24,16);
    e.rectangle(11, 0, 12, e.h, SBX_ROCK);
    for (int y = 0; y < e.h; ++y)
        for (int x = 0; x < 11; ++x) e.vapeur[e.i(x,y)] = 8;
    Monde m(e);
    const auto initial = m.budget();
    const sbx_span corps{6, 2, 8, 0};
    verifier(moteur.occupy(m.monde.get(), &corps, 1), "placement du corps dans l'air humide");
    for (int x = 2; x < 8; ++x) {
        const auto c = m.local(x,6);
        verifier(!c.vapor && !c.dry_air && !c.condensate, "gaz encore présent dans un corps");
    }
    m.bilan();
    verifier(moteur.occupy(m.monde.get(), nullptr, 0), "retrait du corps");
    moteur.deposit(m.monde.get(),4,4,1,SBX_WATER);
    m.pas(160); m.bilan();
    const auto b = m.budget();
    verifier(b.added_water > 0 && eau(b) == eau(initial) + b.added_water, "eau ajoutée au pinceau");
    for (int y = 0; y < e.h; ++y) for (int x = 12; x < e.w; ++x) {
        const auto c = m.local(x,y);
        verifier(!c.vapor && !c.condensate && !c.deposited_water, "fuite à travers le mur lors d'un déplacement");
    }
    const auto sensible = b.heat_input;
    verifier(!moteur.water_cycle_add_heat(m.monde.get(), 15, 5, -2000000000) &&
             m.budget().heat_input == sensible, "refroidissement impossible compté comme apport");
    sbx_cycle_cell c{};
    verifier(!moteur.water_cycle_cell(m.monde.get(), -1, 0, &c) &&
             !moteur.water_cycle_add_heat(m.monde.get(), e.w, e.h, 1), "position hors de la scène");
}

void piston(bool miroir, int mode = 0) {
    Enceinte e(6, 1);
    auto x = [&](int i) { return miroir ? e.w - 1 - i : i; };
    for (int i = 0; i < 3; ++i) e.vapeur[x(i)] = 8;
    Monde m(e, SBX_WATER_CYCLE, mode);
    auto placer = [&](int i) {
        const sbx_span corps{0, x(i), x(i) + 1, SBX_SPAN_MOVING};
        return moteur.occupy(m.monde.get(), &corps, 1);
    };
    auto gaz = [&](int debut, int fin) {
        std::pair<int64_t, int64_t> somme{};
        for (int i = debut; i < fin; ++i) {
            const auto c = m.local(x(i), 0);
            somme.first += c.dry_air; somme.second += c.vapor;
        }
        return somme;
    };
    verifier(placer(3), "pose du piston étanche");
    const auto gauche = gaz(0, 3), droite = gaz(4, 6);
    verifier(placer(2), "déplacement du piston");
    verifier(gaz(0, 2) == gauche && gaz(3, 6) == droite && !m.local(x(2),0).dry_air,
             "du gaz a traversé le piston en mouvement");
    verifier(placer(1), "compression de la poche dans sa dernière case");
    verifier(!placer(0) && gaz(0, 1) == gauche && gaz(2, 6) == droite && !m.local(x(1),0).dry_air,
             "la suppression de la dernière poche doit être refusée sans transfert");
    if (mode) {
        m.pas(64);
        verifier(m.budget().condensed > 0 && !gaz(2, 6).second,
                 "un piston doit condenser l'air humide comprimé dans sa poche étanche");
    }
    m.bilan();
}

void bulleDansUnBassin(bool surfaceLibre) {
    Enceinte e(7, 6);
    e.rectangle(0, surfaceLibre ? 1 : 0, e.w, e.h, SBX_WATER);
    const int bulle = e.i(3,3);
    e.mat[bulle] = SBX_AIR; e.vapeur[bulle] = 8;
    Monde m(e);
    const sbx_span pied{3, 3, 4, SBX_SPAN_MOVING};
    const bool accepte = moteur.occupy(m.monde.get(), &pied, 1) != 0;
    verifier(accepte == surfaceLibre, "déplacer une bulle contre une nappe qui dispose d'une surface libre");
    int64_t vapeurSousEau = 0, airSousEau = 0;
    for (int y = 2; y < e.h; ++y) for (int x = 0; x < e.w; ++x) {
        const auto c = m.local(x,y);
        vapeurSousEau += c.vapor; airSousEau += c.dry_air;
    }
    const auto centre = m.local(3,3);
    verifier(vapeurSousEau == 8 && airSousEau == 64 && centre.vapor == (accepte ? 0u : 8u),
             "la bulle doit rester du côté immergé et conserver son gaz");
    m.bilan();
}

void grainAuDessusDuGaz(bool bassinCommunicant) {
    Enceinte e(6, 5);
    e.rectangle(0, 0, e.w, e.h, SBX_ROCK);
    e.rectangle(1, 3, 6, 4, SBX_WATER);
    e.rectangle(3, 0, 6, 3, SBX_AIR);
    e.mat[e.i(1,0)] = SBX_AIR;
    e.mat[e.i(1,1)] = SBX_SAND;
    e.mat[e.i(1,2)] = SBX_AIR;
    if (!bassinCommunicant) e.mat[e.i(2,3)] = SBX_ROCK;
    std::fill(e.vapeur.begin(), e.vapeur.end(), 16);
    Monde m(e);
    std::vector<uint8_t> mat(e.mat.size());
    for (int i = 0; i < 160; ++i) {
        m.pas(1); m.bilan();
        if (!bassinCommunicant) {
            const auto poche = m.local(1,2);
            verifier(poche.dry_air == 64 && poche.vapor == 16,
                     "la nappe séparée par une paroi ne peut recevoir le gaz du grain");
        }
    }
    moteur.read_materials(m.monde.get(), mat.data());
    verifier(mat[e.i(1, bassinCommunicant ? 3 : 1)] == SBX_SAND,
             "le grain doit atteindre le fond quand la bulle peut repousser l'eau vers la surface libre");
}

void remonteeDuneBulle() {
    Enceinte e(3, 6);
    e.rectangle(0, 1, e.w, e.h, SBX_WATER);
    e.mat[e.i(1,3)] = SBX_AIR;
    std::fill(e.vapeur.begin(), e.vapeur.end(), 16);
    Monde m(e);
    m.pas(160); m.bilan();
    int64_t airProfond = 0;
    for (int y = 3; y < e.h; ++y) for (int x = 0; x < e.w; ++x) airProfond += m.local(x,y).dry_air;
    verifier(!airProfond && !m.budget().external_work, "remontée spontanée d'une bulle sous une nappe libre");
}

void evacuationParLeHaut(bool ouverte, bool pinceau) {
    Enceinte e(1, 2);
    e.mat[1] = SBX_ROCK;
    e.vapeur[0] = 16;
    e.ouverte = ouverte;
    Monde m(e);
    if (pinceau) {
        moteur.deposit(m.monde.get(), 0, 0, 0, SBX_WATER);
    } else {
        const sbx_span piston{0, 0, 1, SBX_SPAN_MOVING};
        verifier((moteur.occupy(m.monde.get(), &piston, 1) != 0) == ouverte, "occupation de la dernière case de gaz");
    }
    const auto b = m.budget();
    // 20 °C, seize quanta de vapeur et une ligne au-dessus du fond.
    constexpr int energieGaz = (64 + 16) * (200 + 2732) + 16 * 480 + 16 * 4;
    verifier(b.boundary_air_out == (ouverte ? 64 : 0) && b.boundary_water_out == (ouverte ? 16 : 0) &&
             b.boundary_energy_out == (ouverte ? energieGaz : 0) && b.added_water == (ouverte && pinceau ? 64 : 0),
             "l'air, la vapeur et leur énergie doivent sortir par la frontière ouverte sous l'effet d'un déplacement");
    const auto c = m.local(0,0);
    verifier(c.dry_air == (ouverte ? 0u : 64u) && c.vapor == (ouverte ? 0u : 16u),
             "le gaz reste dans la cheminée fermée");
    m.bilan();
}

void pistonDevantUneBulle() {
    for (const bool sortie : {false, true}) {
        Enceinte e(5, 1);
        e.mat[2] = SBX_WATER; e.vapeur[1] = 8;
        if (!sortie) e.mat[4] = SBX_ROCK;
        Monde m(e);
        const sbx_span depart{0, 0, 1, SBX_SPAN_MOVING}, avance{0, 1, 2, SBX_SPAN_MOVING};
        verifier(moteur.occupy(m.monde.get(), &depart, 1), "pose du piston devant une bulle");
        const auto bulle = m.local(1,0), gazSortie = m.local(3,0);
        verifier((moteur.occupy(m.monde.get(), &avance, 1) != 0) == sortie, "exutoire du liquide entre deux poches d'air");
        const auto bulleFinale = m.local(sortie ? 2 : 1, 0);
        verifier(bulleFinale.vapor == bulle.vapor && bulleFinale.dry_air == bulle.dry_air &&
                 !m.local(0,0).vapor && m.local(sortie ? 3 : 2, 0).deposited_water == 64,
                 "la poussée du piston doit déplacer l'interface et garder les deux poches séparées");
        verifier(sortie ? m.local(4,0).dry_air == gazSortie.dry_air + 64 : m.local(3,0).dry_air == gazSortie.dry_air,
                 "la poche de gaz à la sortie du liquide doit conserver sa masse");
        m.bilan();
    }
}

void continuiteDuGaz() {
    Enceinte couloir(3, 2, 200);
    couloir.rectangle(0, 1, 3, 2, SBX_ROCK);
    couloir.temperature[couloir.i(1,1)] = 0;
    couloir.vapeur[0] = 12; couloir.vapeur[1] = 12; couloir.vapeur[2] = 4;
    Monde film(couloir);
    film.pas(4);
    const auto c = film.local(1,0);
    std::vector<uint8_t> materiaux(6);
    moteur.read_materials(film.monde.get(), materiaux.data());
    verifier(c.deposited_water > 0 && c.deposited_water < 64 && c.dry_air && materiaux[1] == SBX_AIR,
             "un film sous-pixel ne doit pas boucher un passage d'air");
    film.bilan();

    Enceinte bassin(3, 2);
    bassin.rectangle(0, 1, 3, 2, SBX_ROCK);
    std::fill(bassin.vapeur.begin(), bassin.vapeur.end(), 16);
    bassin.gouttes[1] = 96;
    Monde averse(bassin);
    averse.pas(8); averse.bilan();
    moteur.read_materials(averse.monde.get(), materiaux.data());
    verifier(averse.budget().free_water >= 64 && std::count(materiaux.begin(), materiaux.end(), SBX_WATER) > 0,
             "un dépôt suffisant doit former un pixel d'eau dans le bassin");

    for (const bool miroir : {false, true}) {
        Enceinte colonne(6, 1);
        auto x = [&](int i) { return miroir ? colonne.w - 1 - i : i; };
        for (int i = 1; i < 4; ++i) colonne.mat[x(i)] = SBX_SAND;
        colonne.vapeur[x(4)] = colonne.vapeur[x(5)] = 8;
        Monde appui(colonne, SBX_WATER_CYCLE | SBX_SAND_FOOTPRINTS);
        const sbx_sand_load charge{x(1), x(1) + 1, 0, 1.0f, miroir ? -1 : 1};
        verifier(moteur.apply_sand_loads(appui.monde.get(), &charge, 1) == 1, "appui dans le couloir");
        moteur.read_materials(appui.monde.get(), materiaux.data());
        verifier(materiaux[x(1)] == SBX_AIR && materiaux[x(4)] == SBX_SAND, "déplacement de la rangée de sable");
        const auto gauche = appui.local(x(0),0), nouvelleCase = appui.local(x(1),0), droite = appui.local(x(5),0);
        verifier(!gauche.vapor && !nouvelleCase.vapor && gauche.dry_air + nouvelleCase.dry_air == 64 &&
                 droite.vapor == 16 && droite.dry_air == 128, "du gaz a traversé une rangée de sable poussée par un appui");
        appui.bilan();
    }
}

void chuteDansUnTube() {
    Enceinte e(1, 6);
    e.rectangle(0, 1, 1, 4, SBX_SAND);
    e.vapeur[4] = e.vapeur[5] = 8;
    Monde m(e);
    std::vector<uint8_t> materiaux(6);
    for (int pas = 0; pas < 16; ++pas) {
        m.pas(1); m.bilan();
        moteur.read_materials(m.monde.get(), materiaux.data());
        const auto premier = std::find(materiaux.begin(), materiaux.end(), SBX_SAND);
        const auto dernier = std::find(materiaux.rbegin(), materiaux.rend(), SBX_SAND);
        verifier(std::count(materiaux.begin(), materiaux.end(), SBX_SAND) == 3, "masse du bouchon de sable");
        int64_t vapeurDessous = 0, airDessus = 0;
        for (int y = 0; y < premier - materiaux.begin(); ++y) {
            verifier(!m.local(0,y).vapor, "le gaz a traversé le sable pendant la chute native");
            airDessus += m.local(0,y).dry_air;
        }
        for (int y = int(dernier.base() - materiaux.begin()); y < e.h; ++y)
            vapeurDessous += m.local(0,y).vapor;
        verifier(vapeurDessous == 16 && airDessus == 64, "perte d'air d'une poche fermée sous les grains");
    }
}

void deuxBacs(bool passage) {
    Enceinte e(34, 17, 350);
    e.rectangle(0, 0, e.w, e.h, SBX_ROCK);
    // Quatre étagères de sable donnent une grande surface humide. La sortie
    // du premier bac monte au-dessus de toutes les étagères.
    for (int y : {2, 5, 8, 11}) {
        e.rectangle(1, y, 23, y + 1, SBX_AIR);
        e.rectangle(1, y + 1, 23, y + 2, SBX_SAND);
        for (int x = 1; x < 23; ++x) e.pores[e.i(x, y + 1)] = 16;
    }
    e.rectangle(23, 1, 24, 12, SBX_AIR);
    if (passage) e.rectangle(24, 1, 27, 2, SBX_AIR);
    e.rectangle(26, 1, 27, 4, SBX_AIR);
    e.rectangle(26, 3, 33, 14, SBX_AIR);
    // Deux gouttières latérales isolent le collecteur suspendu des parois.
    e.rectangle(27, 10, 32, 11, SBX_ROCK);
    for (int y = 3; y <= 9; ++y)
        for (int x = 26; x <= 32; ++x) e.temperature[e.i(x, y)] = -200;
    Monde m(e);
    verifier(eau(m.initial) == m.initial.retained_water && eau(m.initial) == 4 * 22 * 16,
             "source unique dans les pores");
    bool airHumide = false, brouillard = false, recueilli = false;
    for (int t = 0; t < 3000 && !recueilli; ++t) {
        if (t % 4 == 0) {
            // La thermostatisation échange de la chaleur avec le monde et
            // figure dans son bilan. Aucun de ces appels ne fournit de l'eau.
            for (int y = 4; y <= 9; ++y) for (int x = 26; x <= 32; ++x) {
                const int temperature = m.local(x, y).temperature;
                if (temperature > -200) m.chaleur(x, y, -(temperature + 200) * 24);
            }
            for (int y = 1; y <= 14; ++y) for (int x = 25; x < e.w; ++x) {
                if (e.mat[e.i(x, y)] != SBX_ROCK) continue;
                const int temperature = m.local(x, y).temperature;
                if (temperature < 350) m.chaleur(x, y, (350 - temperature) * 82);
            }
        }
        m.pas(1);
        const auto col = m.local(25, 1);
        verifier(!col.deposited_water && !col.condensate, "seule la vapeur doit franchir le col");
        for (int y = 3; y < 14; ++y) for (int x = 26; x <= 32; ++x) {
            const auto c = m.local(x, y);
            airHumide |= c.vapor != 0;
            brouillard |= c.condensate != 0;
            if (x >= 27 && x <= 31 && y == 9 && c.deposited_water) {
                verifier(m.local(x, 10).temperature > 250, "collecteur du bac récepteur resté chaud");
                recueilli = true;
            }
        }
        if (t % 32 == 0) m.bilan();
    }
    m.bilan();
    verifier(airHumide == passage && brouillard == passage && recueilli == passage,
             passage ? "le séchage du sable doit alimenter la pluie dans le bac voisin" : "le bac fermé doit rester sec");
    if (passage) verifier(m.budget().evaporated_retained && m.budget().rain_deposited && !m.budget().dew,
                          "passage par la vapeur et la pluie avant toute formation de rosée");
}
// Références du parcours dense du build 155. Le hash encode les valeurs
// entières champ par champ pour être identique sur Android, Windows et Linux.
std::uint64_t signatureClimat(const Monde& m) {
    std::uint64_t h = 14695981039346656037ull;
    const auto ajouter = [&](std::uint64_t v) { h = (h ^ v) * 1099511628211ull; };
    for (int y = 0; y < m.h; ++y) for (int x = 0; x < m.w; ++x) {
        const auto c = m.local(x,y);
        sbx_pixel p{};
        verifier(moteur.inspect(m.monde.get(), x, y, &p), "inspection de la tuile");
        ajouter(p.material); ajouter(p.sand_saturation); ajouter(c.temperature); ajouter(c.relative_humidity);
        ajouter(c.vapor); ajouter(c.condensate); ajouter(c.dry_air); ajouter(c.deposited_water);
    }
    const auto b = m.budget();
    for (auto v : {b.free_water, b.retained_water, b.vapor, b.condensate, b.dry_air,
                   b.evaporated_free, b.evaporated_retained, b.evaporated_drops, b.condensed, b.dew,
                   b.rain_deposited, b.thermal, b.latent, b.surface, b.potential, b.kinetic, b.heat_input,
                   b.boundary_water_in, b.boundary_water_out, b.boundary_air_in, b.boundary_air_out,
                   b.boundary_energy_in, b.boundary_energy_out, b.added_water, b.external_work}) ajouter(v);
    return h;
}

void reveilDesTuiles(bool ouverte) {
    Enceinte e(131,99,-30);
    e.ouverte = ouverte;
    e.temperatureDehors = -30;
    e.rectangle(88,65,112,68,SBX_ROCK);
    e.mat[e.i(95,64)] = SBX_SAND; e.pores[e.i(95,64)] = 1;
    e.vapeur[e.i(33,32)] = 1;
    e.gouttes[e.i(97,4)] = 7;
    Monde m(e, SBX_WATER_CYCLE | SBX_SAND_ABSORPTION | SBX_SAND_FOOTPRINTS);
    m.pas(97);
    // Le chauffage, le pinceau et le corps touchent plusieurs tuiles
    // précédemment au repos. Les dimensions laissent des tuiles partielles.
    m.chaleur(63,31,24000);
    moteur.deposit(m.monde.get(), 32, 63, 2, SBX_WATER);
    const sbx_span corps{32,62,69,SBX_SPAN_MOVING};
    verifier(moteur.occupy(m.monde.get(), &corps, 1), "pose du corps au coin des tuiles");
    constexpr std::uint64_t attendu[2][4] = {
        {0x8eb3bcda0d76fbfdull, 0x5468d523b0a29424ull, 0xf481812cf10f0857ull, 0x6041f08fd503d5b0ull},
        {0x8b7352bb217bb8b1ull, 0x289a75af8d5e25ccull, 0xee19bf73f130b493ull, 0x7318f0913c399f08ull},
    };
    int i = 0;
    for (int pas : {1, 3, 32, 128}) {
        m.pas(pas);
        if (i == 1) verifier(moteur.occupy(m.monde.get(), nullptr, 0), "retrait du corps au coin des tuiles");
        verifier(signatureClimat(m) == attendu[ouverte][i++], "réveil différent du parcours dense du build 155");
    }
    m.bilan();
}

void lignesClimatiquesActives(bool ouverte, int fils) {
    sbx_set_thread_count(fils);
    Enceinte e(321, 213);
    e.ouverte = ouverte;
    e.humiditeDehors = 110;
    e.rectangle(28, 63, 117, 78, SBX_WATER);
    e.rectangle(161, 96, 235, 113, SBX_SAND);
    e.rectangle(0, 204, e.w, e.h, SBX_ROCK);
    for (int y = 0; y < e.h; ++y) for (int x = 0; x < e.w; ++x) {
        const int i = e.i(x, y);
        e.temperature[i] = int16_t((5*x + 13*y) % 1200 - 350);
        e.vapeur[i] = uint16_t((x + 3*y) % 43);
        e.gouttes[i] = uint16_t((2*x + y) % 7);
        if (e.mat[i] == SBX_SAND) e.pores[i] = uint8_t(i % 17);
    }
    // Poches de gaz sous l'eau et sous le sable : les bulles pressées
    // retrouvent la priorité du parcours séquentiel après le travail des fils.
    for (int x : {43, 74, 106}) {
        e.mat[e.i(x, 71)] = SBX_AIR;
        e.mat[e.i(x, 74)] = SBX_AIR;
        e.mat[e.i(x, 73)] = SBX_SAND;
    }
    Monde m(e, SBX_WATER_CYCLE | SBX_SAND_ABSORPTION | SBX_SAND_FOOTPRINTS);
    // États locaux et 25 champs du bilan calculés avec le moteur du build 156.
    constexpr std::uint64_t attendu[2][3] = {
        {0x5feeaa1c37d769b5ull, 0xd40dfc46944c25e1ull, 0x114d9be8b597bfb1ull},
        {0x041e64337fd992d3ull, 0x1762a03ca6858f2full, 0x67116ee2e4653032ull},
    };
    int i = 0;
    for (int pas : {4, 17, 40}) {
        m.pas(pas);
        verifier(signatureClimat(m) == attendu[ouverte][i++], "lignes climatiques différentes du build 156");
        m.bilan();
    }
}

void pocheCondamneeEtAutreSortie(int climat) {
    Enceinte e(13, 8);
    e.rectangle(0, 0, e.w, e.h, SBX_ROCK);
    e.mat[e.i(3, 3)] = SBX_SAND;
    e.mat[e.i(3, 2)] = SBX_AIR;             // première destination, gaz isolé
    e.rectangle(3, 4, 4, 6, SBX_AIR);       // autre destination qui peut respirer
    e.mat[e.i(9, 3)] = SBX_AIR;             // autre poche, entièrement couverte
    e.vapeur[e.i(3, 2)] = 6;
    e.vapeur[e.i(9, 3)] = 11;
    Monde m(e, SBX_WATER_CYCLE, climat);
    const sbx_span corps[] = {{3, 3, 4, SBX_SPAN_MOVING}, {3, 9, 10, SBX_SPAN_MOVING}};
    const auto avant = signatureClimat(m);
    verifier(!moteur.occupy(m.monde.get(), corps, 2), "pose qui condamne la deuxième poche");
    verifier(signatureClimat(m) == avant, "un refus doit être sans effet sur la scène");
    verifier(moteur.occupy(m.monde.get(), corps, 1), "pose possible en gardant la deuxième poche ouverte");
    std::vector<uint8_t> materiaux(e.mat.size());
    moteur.read_materials(m.monde.get(), materiaux.data());
    verifier(materiaux[e.i(3, 4)] == SBX_SAND && m.local(3, 2).vapor == 6 &&
             m.local(9, 3).vapor == 11, "recherche de l'autre sortie après une pose refusée");
    m.bilan();
}

void poseSurPlusieursBulles() {
    Enceinte e(16, 11);
    e.rectangle(0, 0, e.w, e.h, SBX_ROCK);
    for (auto [x, y] : {std::pair{3,4}, {3,3}, {8,4}, {7,5}, {9,5}, {10,5}, {10,6}, {11,6}})
        e.mat[e.i(x,y)] = SBX_AIR;
    for (auto [x, y] : {std::pair{3,5}, {8,5}, {9,6}}) e.mat[e.i(x,y)] = SBX_SAND;
    e.pores[e.i(3,5)] = 3; e.pores[e.i(8,5)] = 9; e.pores[e.i(9,6)] = 15;
    Monde m(e, SBX_WATER_CYCLE | SBX_SAND_ABSORPTION);
    const sbx_span corps[] = {{5,3,4,SBX_SPAN_MOVING}, {5,8,9,SBX_SPAN_MOVING}, {6,9,10,SBX_SPAN_MOVING}};
    verifier(moteur.occupy(m.monde.get(), corps, 3), "pose devant deux poches de gaz isolées");
    // Les deux premières sorties du grain du milieu sont des bulles fermées.
    // Sa troisième sortie était celle du dernier grain, qui doit en changer.
    verifier(signatureClimat(m) == 0x64223315b2d2760bull, "sorties du sable différentes du build 157");
    m.bilan();
}

void climatPresquePartout(int fils) {
    sbx_set_thread_count(fils);
    Enceinte e(515, 509);
    for (int y = 0; y < e.h; ++y) for (int x = 0; x < e.w; ++x) {
        if (x < 100 && y < 100) continue;
        e.vapeur[e.i(x,y)] = uint16_t((3*x + y) % 39);
        e.gouttes[e.i(x,y)] = uint16_t((x + 5*y) % 7);
    }
    e.rectangle(95, 98, 141, 106, SBX_WATER);
    e.rectangle(120, 89, 134, 97, SBX_SAND);
    Monde m(e, SBX_WATER_CYCLE | SBX_SAND_ABSORPTION);
    // Le build 157 visite 268 des 272 tuiles au quatrième pas. Le chauffage
    // réveille ensuite l'intérieur du coin initialement au repos.
    m.pas(4);
    verifier(signatureClimat(m) == 0x71f3529b2ab5912cull, "climat du coin sec différent du build 157");
    m.chaleur(31, 31, 12500);
    m.pas(33);
    verifier(signatureClimat(m) == 0x257d144ceb855688ull, "climat après chauffage différent du build 157");
    m.bilan();
}

void visitesDerniereBande() {
    Enceinte e(512, 513);
    Monde m(e);
    m.pas(32);  // l'air uniforme est au repos
    for (int y = 0; y < e.h; y += 32) for (int x = 0; x < e.w; x += 32) {
        if (x || y) m.chaleur(x + 16, std::min(y + 16, e.h - 1), 24000);
    }
    m.pas(1);
    // La preuve visite 271 tuiles, dernière bande comprise. Le calcul visite
    // les 256 tuiles du haut, dont celle du coin qui manquait à la preuve.
    char stats[160]{};
    moteur.statistics(m.monde.get(), stats, sizeof(stats));
    verifier(std::strstr(stats, "CLIMAT 272/272") != nullptr, "union des tuiles contrôlées et parcourues");
}

void pistonLarge(int mode) {
    for (int w : {64, 128, 256, 512}) {
        Enceinte caisse(w,32);
        std::fill(caisse.vapeur.begin(), caisse.vapeur.end(), 4);
        Monde monde(caisse, SBX_WATER_CYCLE, mode);
        std::vector<sbx_span> plaque;
        for (int y = 0; y < 21; ++y) plaque.push_back({y,0,w,SBX_SPAN_MOVING});
        verifier(moteur.occupy(monde.monde.get(), plaque.data(), int(plaque.size())),
                 "première pose du piston large refusée");
        auto visites = [&] {
            char texte[160]{};
            moteur.statistics(monde.monde.get(), texte, sizeof texte);
            const auto* detente = std::strstr(texte, "DETENTE ");
            int n = -1;
            verifier(detente && std::sscanf(detente, "DETENTE %d", &n) == 1, "compteur de détente absent");
            return n;
        };
        verifier(visites() > 0 && visites() <= 11 * w, "détente répétée dans une même poche comprimée");
        for (auto& ligne : plaque) ++ligne.y;
        verifier(moteur.occupy(monde.monde.get(), plaque.data(), int(plaque.size())), "translation du piston large refusée");
        verifier(visites() <= 10 * w, "le piston a exploré sa face arrière ou revisité une case");
        monde.bilan();
    }
}

void melangeZonal(int mode) {
    // Une paroi d'un pixel se trouve à l'intérieur des deux partitions.
    // Deux cases en contact diagonal restent dans deux poches distinctes.
    Enceinte e(35, 23);
    e.rectangle(11, 0, 12, 23, SBX_ROCK);
    e.rectangle(19, 3, 25, 10, SBX_ROCK);
    e.mat[e.i(21,5)] = e.mat[e.i(22,6)] = SBX_AIR;
    e.vapeur[e.i(21,5)] = 6;
    for (int y = 0; y < e.h; ++y) e.vapeur[e.i(1,y)] = 14;
    Monde mur(e, SBX_WATER_CYCLE, mode);
    verifier(moteur.setting(mur.monde.get(), 0, -1) == mode &&
             moteur.setting(mur.monde.get(), 0, 0) == mode, "portée du climat fixée au chargement");
    mur.pas(193); mur.bilan();
    verifier(mur.local(9,8).vapor != 0, "la vapeur doit franchir la frontière d'une zone ouverte");
    for (int y = 0; y < e.h; ++y) for (int x = 12; x < e.w; ++x)
        verifier(mur.local(x,y).vapor == (x == 21 && y == 5 ? 6u : 0u),
                 "la vapeur a traversé une paroi ou un angle fermé");

    Enceinte fines(7, 7);
    fines.gouttes[fines.i(3,3)] = 6;
    Monde affiche(fines, SBX_WATER_CYCLE, mode);
    std::vector<uint8_t> air(49), pluieImage(49), depots(49);
    moteur.read_weather_layers(affiche.monde.get(), air.data(), depots.data(), pluieImage.data());
    verifier(air[fines.i(3,3)] == 6 && !pluieImage[fines.i(3,3)], "la brume dense est affichée comme de la pluie");

    Enceinte colonne(1,8);
    colonne.graine = 259;
    std::fill(colonne.vapeur.begin(), colonne.vapeur.end(), 16);
    std::fill(colonne.gouttes.begin(), colonne.gouttes.end(), 4);
    Monde emissions(colonne, SBX_WATER_CYCLE, mode);
    emissions.pas(1); emissions.bilan();
    verifier(emissions.budget().rain_deposited <= 4, "une goutte a traversé plusieurs lignes en un pas");

    Enceinte uniforme(8,8);
    std::fill(uniforme.vapeur.begin(), uniforme.vapeur.end(), 16);
    std::fill(uniforme.gouttes.begin(), uniforme.gouttes.end(), 1);
    Monde tiede(uniforme, SBX_WATER_CYCLE, mode);
    for (int y = 0; y < 8; ++y) for (int x = 0; x < 8; ++x) tiede.chaleur(x,y,40);
    tiede.pas(1); tiede.bilan();
    for (int y = 0; y < 8; ++y) for (int x = 0; x < 8; ++x)
        verifier(tiede.local(x,y).temperature == 200, "un mélange homogène a créé un gradient thermique");

    pocheCondamneeEtAutreSortie(mode);
    piston(false, mode); piston(true, mode); pistonLarge(mode);
    Enceinte brouillard(27, 21);
    std::fill(brouillard.vapeur.begin(), brouillard.vapeur.end(), 96);
    Monde ciel(brouillard, SBX_WATER_CYCLE, mode);
    bool brumeSeule = false, pluie = false;
    for (int t = 0; t < 180; ++t) {
        ciel.pas(1);
        const auto b = ciel.budget();
        if (b.condensate && !b.rain_deposited && !b.kinetic) brumeSeule = true;
        if (b.rain_deposited) pluie = true;
        if (t % 16 == 0) ciel.bilan();
    }
    ciel.bilan();
    verifier(brumeSeule && pluie, "la brume doit précéder les précipitations");

    Enceinte mouvement(48, 26);
    std::fill(mouvement.vapeur.begin(), mouvement.vapeur.end(), 4);
    mouvement.rectangle(0, 23, 48, 26, SBX_ROCK);
    Monde stable(mouvement, SBX_WATER_CYCLE, mode);
    for (int pas = 0; pas < 192; ++pas) {
        const int x = 3 + std::abs(pas % 64 - 32);
        const sbx_span aile{8, x, x + 5, SBX_SPAN_MOVING};
        verifier(moteur.occupy(stable.monde.get(), &aile, 1) != 0, "survol en air libre");
        stable.pas(1);
    }
    stable.bilan();
    verifier(!stable.budget().rain_deposited && !stable.budget().condensed,
             "un corps mobile dans l'air stable déclenche une précipitation");

    Enceinte paroi(25, 20);
    std::fill(paroi.vapeur.begin(), paroi.vapeur.end(), 12);
    paroi.rectangle(0,17,25,20,SBX_ROCK);
    for (int x = 7; x < 18; ++x) paroi.temperature[paroi.i(x,17)] = -100;
    Monde rose(paroi, SBX_WATER_CYCLE, mode);
    rose.pas(8); rose.bilan();
    verifier(rose.budget().dew && !rose.budget().rain_deposited &&
             rose.local(12,16).deposited_water && !rose.local(1,16).deposited_water,
             "la rosée doit rester attachée à la paroi froide");

    Enceinte front(577, 481);
    front.ouverte = true; front.temperatureDehors = 110; front.humiditeDehors = 70;
    std::fill(front.vapeur.begin(), front.vapeur.end(), 60);
    auto signature = [&](int fils) {
        sbx_set_thread_count(fils);
        Monde monde(front, SBX_WATER_CYCLE, mode);
        monde.pas(49); monde.bilan();
        return signatureClimat(monde);
    };
    const auto serie = signature(1);
    verifier(signature(4) == serie, "le climat de zone dépend du nombre de fils");
    sbx_set_thread_count(1);
}

}

int main(int argc, char** argv) {
    bool zones = false;
    for (int i = 1; i < argc; ++i) {
        if (!std::strcmp(argv[i], "--zones")) zones = true;
        else if (!std::strcmp(argv[i], "--poses-locales")) modePose = 1;
        else return 2;
    }
    try {
        verifier(moteur.setting_count == 2 && moteur.setting &&
                 !std::strcmp(moteur.settings[0].id, "climat") && !std::strcmp(moteur.settings[1].id, "poses"),
                 "réglages du principal");
        verifier(moteur.water_cycle_budget && moteur.water_cycle_cell && moteur.water_cycle_add_heat &&
                 moteur.read_cycle_layers && moteur.read_weather_layers, "API du cycle manquante");
        sbx_set_thread_count(1);
        if (zones) {
            for (int mode : {1, 2}) melangeZonal(mode);
            std::puts("Zones 8/16 : poches, survol, rosée, brume, pluie, bilans et fils vérifiés.");
            return 0;
        }
        sechageEtEquilibre(); roseeEtPluie(); pluieSurDuSable(); chauffageEtFrontiere();
        filmSurParoi(); energieDuTransport(); cyclesDeChauffage(); resistanceDuSable(); deplacementsEtOutils();
        piston(false); piston(true); bulleDansUnBassin(false); bulleDansUnBassin(true); pistonDevantUneBulle();
        remonteeDuneBulle(); grainAuDessusDuGaz(false); grainAuDessusDuGaz(true);
        for (bool ouverte : {false, true}) for (bool pinceau : {false, true}) evacuationParLeHaut(ouverte, pinceau);
        reveilDesTuiles(false); reveilDesTuiles(true);
        continuiteDuGaz(); chuteDansUnTube(); deuxBacs(false); deuxBacs(true);
        pocheCondamneeEtAutreSortie(0); poseSurPlusieursBulles();
        for (bool ouverte : {false, true}) for (int fils : {1, 4}) lignesClimatiquesActives(ouverte, fils);
        for (int fils : {1, 4}) climatPresquePartout(fils);
        visitesDerniereBande();
        std::puts("Cycle de l'eau : séchage, rosée, pluie, bacs, frontière et bilans vérifiés.");
    } catch (const std::exception& e) {
        std::fprintf(stderr, "Cycle de l'eau : %s\n", e.what());
        return 1;
    }
}
