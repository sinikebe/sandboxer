#include "configuration.hpp"
#include "scenes.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <memory>

namespace {
// A raised, impermeable divider keeps the right-hand bed dry. The positive
// control supplies a second bed under the water in the left-hand compartment.
sbx::Scene cuve(bool sableAGauche) {
    sbx::Scene s;
    s.largeur = 112;
    s.hauteur = 64;
    const int w = s.largeur, h = s.hauteur;
    s.materiaux.assign(w * h, SBX_AIR);
    s.temperature.assign(w * h, 200);
    s.humidite.assign(w * h, 0);
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x) {
            auto& m = s.materiaux[y * w + x];
            if (y >= h - 4 || x < 3 || x >= w - 3 || (x >= w / 2 - 3 && x < w / 2 + 3))
                m = SBX_ROCHE;
            else if (y >= h / 2 && (x > w / 2 || sableAGauche))
                m = SBX_SABLE;
            else if (x < w / 2 && y >= h / 3)
                m = SBX_EAU;
        }
    return s;
}

bool verifier(const sbx::Configuration& c, bool contact, unsigned mode, bool gpu) {
    const auto& m = *c.moteur;
    const auto s = cuve(contact);
    const SbxScene scene = s.contrat(mode);
    std::unique_ptr<void, decltype(m.detruire)> monde(c.creer(scene), m.detruire);
    auto echec = [&](const char* motif, int pas) {
        std::fprintf(stderr, "%s mode %u contact %d pas %d : %s\n", c.id().c_str(), mode, contact, pas, motif);
        return false;
    };
    if (!monde || !m.bilan_eau_sable || !m.saturations_sable || !m.energie_mouillage || !m.inspecter)
        return echec("contrat de mesure ou monde absent", 0);
    if (gpu)
        for (int i = 0; i < m.nb_reglages; ++i)
            if (std::string(m.reglages[i].id) == "gpu" && m.reglage(monde.get(), i, -1) != 1)
                return echec("GPU demande mais indisponible", 0);
    const std::string famille = m.id;
    const bool transportSepare = famille == "principal" || famille == "margolus" || famille == "pixels" ||
                                 famille == "lbm" || famille == "grille" || famille == "pbf" || famille == "tuyaux";
    if (transportSepare && !m.energie_transport) return echec("bilan du transport de l'eau liee absent", 0);
    SbxEauSable initial{};
    if (!m.bilan_eau_sable(monde.get(), &initial) || initial.libre <= 0 || initial.retenue != 0)
        return echec("stock initial incorrect", 0);
    const bool doitMouiller = contact && mode == SBX_ABSORPTION;
    bool vuStock = false, vuGrain = false;
    std::vector<uint8_t> image(s.materiaux.size()), saturation(image.size());
    for (int pas = 0; pas <= 160; pas += 8) {
        if (pas) m.avancer(monde.get(), 8);
        SbxEauSable b{};
        if (!m.bilan_eau_sable(monde.get(), &b) || b.libre < 0 || b.retenue < 0 ||
            initial.libre - b.libre != b.retenue)
            return echec("eau libre + eau retenue varie sans echange", pas);
        if (!b.unites_par_masse || initial.unites_par_masse != b.unites_par_masse ||
            (m.masse_eau && m.masse_eau(monde.get()) * b.unites_par_masse != b.libre + b.retenue))
            return echec("les unites des stocks et de la masse totale divergent", pas);
        SbxEnergieMouillage energie{};
        if (!m.energie_mouillage(monde.get(), &energie))
            return echec("bilan du mouillage indisponible", pas);
        const double somme = energie.potential + energie.kinetic + energie.surface + energie.thermal;
        const double ampleur = std::abs(energie.potential) + std::abs(energie.kinetic) +
                               std::abs(energie.surface) + std::abs(energie.thermal);
        // Le contrat accepte les solveurs en simple précision. Les essais de
        // chaque famille contrôlent également la conversion à partir des états natifs.
        if (!std::isfinite(somme) || !std::isfinite(ampleur) ||
            std::abs(somme) > 1e-6 * std::max(ampleur, 1e-20))
            return echec("la nouvelle regle ne conserve pas l'energie", pas);
        if ((!b.retenue && ampleur != 0) || (b.retenue > 0 && !(energie.surface < 0)))
            return echec("l'energie de surface ne correspond pas au mouillage constate", pas);
        if (m.energie_transport) {
            SbxEnergieTransport transport{};
            if (!m.energie_transport(monde.get(), &transport))
                return echec("lecture du transport de l'eau liee impossible", pas);
            const double etat = transport.potential + transport.kinetic + transport.thermal;
            const double travail = transport.carrier_work + transport.external_work;
            const double norme = std::abs(transport.potential) + std::abs(transport.kinetic) +
                                 std::abs(transport.thermal) + std::abs(transport.carrier_work) +
                                 std::abs(transport.external_work);
            if (!std::isfinite(norme) || !(std::abs(etat - travail) <= 1e-6 * std::max(norme, 1e-20)) ||
                (!b.retenue && norme != 0))
                return echec("le transport d'eau liee ne rend pas compte du travail recu", pas);
        }
        vuStock |= b.retenue > 0;
        m.materiaux(monde.get(), image.data());
        std::fill(saturation.begin(), saturation.end(), 255);
        m.saturations_sable(monde.get(), saturation.data());
        for (int i = 0; i < int(image.size()); ++i) {
            if (!saturation[i]) continue;
            const int x = i % s.largeur, y = i / s.largeur;
            if (image[i] != SBX_SABLE || x >= s.largeur / 2 || !b.retenue)
                return echec("saturation sur un materiau sec ou de l'autre cote du mur", pas);
            SbxPixel pixel{};
            if (!m.inspecter(monde.get(), x, y, &pixel) || pixel.materiau != SBX_SABLE ||
                pixel.saturation != saturation[i])
                return echec("l'inspection et la carte de saturation divergent", pas);
            vuGrain = true;
        }
    }
    if (doitMouiller != vuStock || doitMouiller != vuGrain)
        return echec("l'essai humide ou son temoin ne donne pas l'effet attendu", 160);
    return true;
}
}

int main(int argc, char** argv) {
    sbx_fixer_fils(1);
    const bool gpu = argc == 2 && std::string(argv[1]) == "--exiger-gpu";
    const std::string selection = argc == 2 && !gpu ? argv[1] : "";
    int configurations = 0;
    bool succes = true;
    for (const auto& c : sbx::matrice()) {
        if (!selection.empty() && selection != c.moteur->id && selection != c.id()) continue;
        if ((c.reglages().find("gpu=oui") != std::string::npos) != gpu) continue;
        ++configurations;
        succes &= verifier(c, true, SBX_ABSORPTION, gpu);
        succes &= verifier(c, true, 0, gpu);
        succes &= verifier(c, false, SBX_ABSORPTION, gpu);
    }
    std::printf("%d configurations, contact eau-sable, temoin et cloison etanche\n", configurations);
    return succes && configurations ? 0 : 1;
}
