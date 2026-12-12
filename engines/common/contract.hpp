// Traduction d'une table interne `SbxMoteur` vers le contrat public
// `sbx_engine` (sandboxer/sandboxer.h, issue #72).
//
// Chaque moteur a un fichier contract.cpp qui contient
//     SBX_EXPORT_ENGINE(nom, sbx_moteur_nom, version_de_regle)
// qui définit la seule fonction publique de sa bibliothèque,
// `const sbx_engine *sbx_nom_engine(void)`.
//
// Un monde public est le monde interne du moteur, sans enveloppe : seuls les
// noms des champs changent. Les scènes, pixels et contacts sont recopiés champ
// par champ ; les bandes des corps (sbx_span) sont le même type des deux côtés.
#pragma once
#include "sbx_interne.h"

#include <cstddef>
#include <cmath>
#include <cstdint>
#include <vector>

namespace sbx::contract {

// AbsentState : le moteur reçoit NULL pour un état initial que le jeu ne
// donne pas, et choisit sa valeur par défaut.
template <const SbxMoteur& M, bool AbsentState = false> struct Export {
    static sbx_world* create(const sbx_scene* s, const int* values) {
        if (!s || !s->materials || s->width < 1 || s->height < 1) return nullptr;
        // Les moteurs attendent un état initial : zéro partout quand le jeu
        // n'en donne pas, sauf ceux qui acceptent son absence.
        std::vector<std::int16_t> temperature;
        std::vector<std::uint8_t> humidity;
        const std::size_t n = std::size_t(s->width) * std::size_t(s->height);
        try {
            if (!AbsentState && !s->temperature) temperature.assign(n, 0);
            if (!AbsentState && !s->humidity) humidity.assign(n, 0);
        } catch (...) {
            return nullptr;
        }
        const unsigned supported = SBX_SAND_ABSORPTION | SBX_SAND_FOOTPRINTS |
                                   (M.cycle_eau ? unsigned(SBX_WATER_CYCLE) : 0u);
        const unsigned interactions = s->interactions & supported;
        const SbxScene scene{s->width, s->height, s->materials,
                             s->temperature || AbsentState ? s->temperature : temperature.data(),
                             s->humidity || AbsentState ? s->humidity : humidity.data(), s->seed, nullptr, 0,
                             interactions, (interactions & SBX_WATER_CYCLE) ? s->cycle : nullptr};
        return static_cast<sbx_world*>(M.creer(&scene, values));
    }
    static void destroy(sbx_world* w) { M.detruire(w); }
    static void step(sbx_world* w, int n) { M.avancer(w, n); }
    static void deposit(sbx_world* w, int x, int y, int r, int m) { M.deposer(w, x, y, r, m); }
    static void readMaterials(sbx_world* w, std::uint8_t* out) { M.materiaux(w, out); }
    static int inspect(sbx_world* w, int x, int y, sbx_pixel* p) {
        // La sortie n'est jamais lue (le jeu peut passer un pixel non
        // initialisé) et n'est écrite qu'après une inspection réussie.
        if (!p) return 0;
        SbxPixel f{};
        const int r = M.inspecter(w, x, y, &f);
        if (r) *p = sbx_pixel{f.materiau, f.a_etat, f.temperature, f.humidite, f.saturation};
        return r;
    }
    static void statistics(sbx_world* w, char* text, int size) { M.statistique(w, text, size); }
    static int setting(sbx_world* w, int index, int value) { return M.reglage(w, index, value); }
    static std::int64_t waterMass(sbx_world* w) { return M.masse_eau(w); }
    static sbx_grid_size physicalGrid(sbx_world* w) {
        const SbxGrille g = M.grille_physique(w);
        return sbx_grid_size{g.largeur, g.hauteur};
    }
    static std::int64_t sandMass(sbx_world* w) { return M.masse_sable(w); }
    static void stirWater(sbx_world* w, const sbx_water_contact* contacts, int n) {
        enum { LOT = 16 };
        SbxContactEau lot[LOT];
        for (int i = 0; i < n;) {
            int k = 0;
            for (; k < LOT && i < n; ++k, ++i)
                lot[k] = SbxContactEau{contacts[i].x, contacts[i].y, contacts[i].radius, contacts[i].direction};
            M.remuer_eau(w, lot, k);
        }
    }
    static int occupy(sbx_world* w, const sbx_span* spans, int n) { return M.occuper(w, spans, n); }
    static int waterRelief(sbx_world* w) { return M.relief_eau(w); }
    static void readShades(sbx_world* w, std::uint8_t* out) { M.nuances(w, out); }
    static int waterStorage(sbx_world* w, sbx_water_storage* out) {
        SbxEauSable b{};
        if (!w || !out || !M.bilan_eau_sable(w, &b)) return 0;
        *out = {b.libre, b.retenue, b.unites_par_masse ? b.unites_par_masse : 1u};
        return 1;
    }
    static void readSandSaturation(sbx_world* w, std::uint8_t* out) { M.saturations_sable(w, out); }
    static int wettingEnergy(sbx_world* w, sbx_wetting_energy* out) {
        return w && out && M.energie_mouillage(w, out);
    }
    static int applySandLoads(sbx_world* w, const sbx_sand_load* loads, int count) {
        if (!w || !loads || count <= 0) return 0;
        SbxAppuiSable batch[16];
        int accepted = 0;
        for (int i = 0; i < count;) {
            int n = 0;
            while (n < 16 && i < count) {
                const auto& l = loads[i++];
                if (l.x0 < 0 || l.x1 <= l.x0 || l.y < 0 || !std::isfinite(l.pressure) ||
                    l.pressure <= 0 || l.pressure > SBX_MAX_SAND_LOAD_PRESSURE ||
                    l.direction < -1 || l.direction > 1) continue;
                batch[n++] = {l.x0, l.x1, l.y, l.pressure, l.direction};
            }
            if (n) accepted += M.appuyer_sable(w, batch, n);
        }
        return accepted;
    }
    static int sandLoadEnergy(sbx_world* w, sbx_sand_load_energy* out) {
        return w && out && M.energie_appuis(w, out);
    }

    static int retainedTransportEnergy(sbx_world* w, sbx_retained_transport_energy* out) {
        return w && out && M.energie_transport(w, out);
    }

    static int cycleBudget(sbx_world* w, sbx_cycle_budget* out) {
        return w && out && M.cycle_eau(w, out);
    }
    static int cycleCell(sbx_world* w, int x, int y, sbx_cycle_cell* out) {
        return w && out && M.cycle_local(w, x, y, out);
    }
    static int cycleHeat(sbx_world* w, int x, int y, int heat) {
        return w && M.cycle_chaleur(w, x, y, heat);
    }
    static void cycleLayers(sbx_world* w, std::uint8_t* airborne, std::uint8_t* deposited) {
        if (w && (airborne || deposited)) M.cycle_image(w, airborne, deposited);
    }

    struct Tables {
        std::vector<sbx_setting> settings;
        std::vector<sbx_preset> presets;
        sbx_engine engine{};
        explicit Tables(std::uint32_t rules) {
            for (int i = 0; i < M.nb_reglages; ++i) {
                const SbxReglage& r = M.reglages[i];
                settings.push_back(sbx_setting{r.id, r.nom, r.nb_valeurs, r.valeurs, r.libelles, r.a_chaud});
            }
            for (int i = 0; i < M.nb_prereglages; ++i)
                presets.push_back(sbx_preset{M.prereglages[i].id, M.prereglages[i].nom, M.prereglages[i].valeurs});
            sbx_engine& e = engine;
            e.abi_version = SBX_ABI_VERSION;
            e.rules_version = rules;
            e.id = M.id;
            e.name = M.nom;
            e.capabilities = M.capacites;
            e.scene_materials = M.materiaux_scene;
            e.brush_materials = M.materiaux_pinceau;
            e.setting_count = M.nb_reglages;
            e.settings = settings.empty() ? nullptr : settings.data();
            e.preset_count = M.nb_prereglages;
            e.presets = presets.empty() ? nullptr : presets.data();
            e.parameters = M.parametres;
            e.world_create = create;
            e.world_destroy = destroy;
            e.step = step;
            e.deposit = deposit;
            e.read_materials = readMaterials;
            e.inspect = M.inspecter ? inspect : nullptr;
            e.statistics = M.statistique ? statistics : nullptr;
            e.setting = M.reglage ? setting : nullptr;
            e.water_mass = M.masse_eau ? waterMass : nullptr;
            e.physical_grid = M.grille_physique ? physicalGrid : nullptr;
            e.sand_mass = M.masse_sable ? sandMass : nullptr;
            e.stir_water = M.remuer_eau ? stirWater : nullptr;
            e.occupy = M.occuper ? occupy : nullptr;
            e.water_relief = M.relief_eau ? waterRelief : nullptr;
            e.read_shades = M.nuances ? readShades : nullptr;
            e.water_storage = M.bilan_eau_sable ? waterStorage : nullptr;
            e.read_sand_saturation = M.saturations_sable ? readSandSaturation : nullptr;
            e.wetting_energy = M.energie_mouillage ? wettingEnergy : nullptr;
            e.retained_transport_energy = M.energie_transport ? retainedTransportEnergy : nullptr;
            e.apply_sand_loads = M.appuyer_sable ? applySandLoads : nullptr;
            e.sand_load_energy = M.energie_appuis ? sandLoadEnergy : nullptr;
            e.water_cycle_budget = M.cycle_eau ? cycleBudget : nullptr;
            e.water_cycle_cell = M.cycle_local ? cycleCell : nullptr;
            e.water_cycle_add_heat = M.cycle_chaleur ? cycleHeat : nullptr;
            e.read_cycle_layers = M.cycle_image ? cycleLayers : nullptr;
        }
    };
    static const sbx_engine* get(std::uint32_t rules) {
        static const Tables tables(rules);
        return &tables.engine;
    }
};

} // namespace sbx::contract

#define SBX_EXPORT_ENGINE(name, table, rules)                                  \
    extern "C" SBX_API const sbx_engine* sbx_##name##_engine(void) {           \
        return sbx::contract::Export<table>::get(rules);                       \
    }
// Pour un moteur qui distingue un état initial absent d'un état à zéro.
#define SBX_EXPORT_ENGINE_ABSENT_STATE(name, table, rules)                     \
    extern "C" SBX_API const sbx_engine* sbx_##name##_engine(void) {           \
        return sbx::contract::Export<table, true>::get(rules);                 \
    }
