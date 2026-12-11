// Présente un moteur du contrat public (sbx_engine, en anglais) sous la forme
// de la table `SbxMoteur` qu'utilise l'application de test.
//
// L'application ne touche les bibliothèques des moteurs que par ici : elle
// exerce donc le même contrat qu'un jeu. Un monde reste le pointeur opaque
// rendu par le moteur ; seuls les noms des champs sont traduits.
#pragma once
#include "sbx_moteur.h"

#include <cstdint>
#include <vector>

namespace sbx {

template <const sbx_engine* (*Obtenir)()> struct Adaptateur {
    // Initialisé à la compilation : remplir() peut donc s'exécuter avant les
    // constructeurs des objets statiques de l'application.
    static inline const sbx_engine* e = nullptr;
    // Les listes traduites sont construites à leur premier accès, avec la
    // table qui pointe dessus, et non à un moment qui dépend de l'ordre
    // d'initialisation entre fichiers.
    struct Listes {
        std::vector<SbxReglage> reglages;
        std::vector<SbxPrereglage> prereglages;
    };
    static Listes& listes() {
        static Listes l;
        return l;
    }

    static sbx_world* m(void* monde) { return static_cast<sbx_world*>(monde); }
    static void* creer(const SbxScene* s, const int* valeurs) {
        if (!s) return nullptr;
        const sbx_scene scene{s->largeur, s->hauteur, s->materiaux, s->temperature, s->humidite,
                              s->graine, s->interactions, (s->interactions & SBX_CYCLE_EAU) ? s->cycle : nullptr};
        return e->world_create(&scene, valeurs);
    }
    static void detruire(void* monde) { e->world_destroy(m(monde)); }
    static void avancer(void* monde, int pas) { e->step(m(monde), pas); }
    static void deposer(void* monde, int x, int y, int rayon, int materiau) { e->deposit(m(monde), x, y, rayon, materiau); }
    static void materiaux(void* monde, std::uint8_t* sortie) { e->read_materials(m(monde), sortie); }
    static int inspecter(void* monde, int x, int y, SbxPixel* p) {
        if (!p) return 0;
        sbx_pixel q{};
        const int r = e->inspect(m(monde), x, y, &q);
        if (r) *p = SbxPixel{q.material, q.has_state, q.temperature, q.humidity, q.sand_saturation};
        return r;
    }
    static void statistique(void* monde, char* texte, int taille) { e->statistics(m(monde), texte, taille); }
    static int reglage(void* monde, int indice, int nouveau) { return e->setting(m(monde), indice, nouveau); }
    static std::int64_t masseEau(void* monde) { return e->water_mass(m(monde)); }
    static SbxGrille grillePhysique(void* monde) {
        const sbx_grid_size g = e->physical_grid(m(monde));
        return SbxGrille{g.width, g.height};
    }
    static std::int64_t masseSable(void* monde) { return e->sand_mass(m(monde)); }
    static void remuerEau(void* monde, const SbxContactEau* contacts, int nombre) {
        enum { LOT = 16 };
        sbx_water_contact lot[LOT];
        for (int i = 0; i < nombre;) {
            int k = 0;
            for (; k < LOT && i < nombre; ++k, ++i)
                lot[k] = sbx_water_contact{contacts[i].x, contacts[i].y, contacts[i].rayon, contacts[i].sens};
            e->stir_water(m(monde), lot, k);
        }
    }
    static int occuper(void* monde, const SbxBande* bandes, int nombre) { return e->occupy(m(monde), bandes, nombre); }
    static int reliefEau(void* monde) { return e->water_relief(m(monde)); }
    static void nuances(void* monde, std::uint8_t* sortie) { e->read_shades(m(monde), sortie); }
    static int bilanEauSable(void* monde, SbxEauSable* sortie) {
        sbx_water_storage b{};
        if (!sortie || !e->water_storage(m(monde), &b)) return 0;
        *sortie = {b.free_water, b.retained_water, b.units_per_water_mass};
        return 1;
    }
    static void saturationsSable(void* monde, std::uint8_t* sortie) { e->read_sand_saturation(m(monde), sortie); }
    static int energieMouillage(void* monde, SbxEnergieMouillage* sortie) {
        return e->wetting_energy(m(monde), sortie);
    }
    static int appuyerSable(void* monde, const SbxAppuiSable* appuis, int nombre) {
        if (!monde || !appuis || nombre <= 0) return 0;
        sbx_sand_load lot[16];
        int acceptes = 0;
        for (int i = 0; i < nombre;) {
            int n = 0;
            for (; n < 16 && i < nombre; ++n, ++i) {
                const auto& a = appuis[i];
                lot[n] = {a.x0, a.x1, a.y, a.pression, a.sens};
            }
            acceptes += e->apply_sand_loads(m(monde), lot, n);
        }
        return acceptes;
    }
    static int energieAppuis(void* monde, SbxEnergieAppui* sortie) {
        return e->sand_load_energy(m(monde), sortie);
    }

    static int energieTransport(void* monde, SbxEnergieTransport* sortie) {
        return e->retained_transport_energy(m(monde), sortie);
    }

    static int cycleEau(void* monde, sbx_cycle_budget* sortie) { return e->water_cycle_budget(m(monde), sortie); }
    static int cycleLocal(void* monde, int x, int y, sbx_cycle_cell* sortie) {
        return e->water_cycle_cell(m(monde), x, y, sortie);
    }
    static int cycleChaleur(void* monde, int x, int y, int chaleur) {
        return e->water_cycle_add_heat(m(monde), x, y, chaleur);
    }
    static void cycleImage(void* monde, std::uint8_t* condensat, std::uint8_t* depot, std::uint8_t* pluie) {
        e->read_weather_layers(m(monde), condensat, depot, pluie);
    }

    // Remplit la table de l'application. Faux si la bibliothèque a été
    // construite pour une autre version du contrat.
    static bool remplir(SbxMoteur& t) {
        e = Obtenir();
        if (!e || e->abi_version != SBX_ABI_VERSION) return false;
        auto& [reglages, prereglages] = listes();
        reglages.clear();
        prereglages.clear();
        for (int i = 0; i < e->setting_count; ++i) {
            const sbx_setting& r = e->settings[i];
            reglages.push_back(SbxReglage{r.id, r.name, r.value_count, r.values, r.labels, r.hot});
        }
        for (int i = 0; i < e->preset_count; ++i)
            prereglages.push_back(SbxPrereglage{e->presets[i].id, e->presets[i].name, e->presets[i].values});
        t = SbxMoteur{};
        t.id = e->id;
        t.nom = e->name;
        t.capacites = e->capabilities;
        t.materiaux_scene = e->scene_materials;
        t.materiaux_pinceau = e->brush_materials;
        t.nb_reglages = e->setting_count;
        t.reglages = reglages.empty() ? nullptr : reglages.data();
        t.nb_prereglages = e->preset_count;
        t.prereglages = prereglages.empty() ? nullptr : prereglages.data();
        t.parametres = e->parameters;
        t.creer = creer;
        t.detruire = detruire;
        t.avancer = avancer;
        t.deposer = deposer;
        t.materiaux = materiaux;
        t.inspecter = e->inspect ? inspecter : nullptr;
        t.statistique = e->statistics ? statistique : nullptr;
        t.reglage = e->setting ? reglage : nullptr;
        t.masse_eau = e->water_mass ? masseEau : nullptr;
        t.grille_physique = e->physical_grid ? grillePhysique : nullptr;
        t.masse_sable = e->sand_mass ? masseSable : nullptr;
        t.remuer_eau = e->stir_water ? remuerEau : nullptr;
        t.occuper = e->occupy ? occuper : nullptr;
        t.relief_eau = e->water_relief ? reliefEau : nullptr;
        t.nuances = e->read_shades ? nuances : nullptr;
        t.bilan_eau_sable = e->water_storage ? bilanEauSable : nullptr;
        t.saturations_sable = e->read_sand_saturation ? saturationsSable : nullptr;
        t.energie_mouillage = e->wetting_energy ? energieMouillage : nullptr;
        t.energie_transport = e->retained_transport_energy ? energieTransport : nullptr;
        t.cycle_eau = e->water_cycle_budget ? cycleEau : nullptr;
        t.cycle_local = e->water_cycle_cell ? cycleLocal : nullptr;
        t.cycle_chaleur = e->water_cycle_add_heat ? cycleChaleur : nullptr;
        t.cycle_image = e->read_weather_layers ? cycleImage : nullptr;
        t.appuyer_sable = e->apply_sand_loads ? appuyerSable : nullptr;
        t.energie_appuis = e->sand_load_energy ? energieAppuis : nullptr;
        return true;
    }
};

} // namespace sbx
