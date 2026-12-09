#include "configuration.hpp"
#include "scenes.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <limits>
#include <memory>

namespace {
constexpr int w = 96, h = 64, surface = 34, gauche = 43, droite = 51;

sbx::Scene lit(bool eau) {
    sbx::Scene s;
    s.largeur = w;
    s.hauteur = h;
    s.materiaux.assign(w * h, SBX_AIR);
    s.humidite.assign(w * h, 0);
    s.temperature.assign(w * h, 0);
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x) {
            auto& m = s.materiaux[y * w + x];
            if (x < 3 || x >= w - 3 || y >= h - 4) m = SBX_ROCHE;
            else if (y >= surface) m = SBX_SABLE;
            else if (eau && y >= surface - 5) m = SBX_EAU;
        }
    return s;
}

int sommet(const std::vector<uint8_t>& image, int x) {
    for (int y = 0; y < h; ++y)
        if (image[y * w + x] == SBX_SABLE) return y;
    return h;
}

// Une surface granulaire peut être irrégulière. Chaque bande suit la surface
// réellement lue avant l'appui, comme les pieds dans la scène.
std::vector<SbxAppuiSable> bandes(const std::vector<uint8_t>& image, bool plan) {
    if (plan) return {{gauche, droite, surface + 5, .15f, 0}};
    std::vector<SbxAppuiSable> resultat;
    for (int x = gauche; x < droite; ++x) {
        const int y = sommet(image, x);
        if (y == h) continue;
        if (!resultat.empty() && resultat.back().y == y && resultat.back().x1 == x)
            ++resultat.back().x1;
        else resultat.push_back({x, x + 1, y, .15f, 0});
    }
    return resultat;
}

bool verifier(const sbx::Configuration& c, bool humide, bool gpu) {
    const auto& m = *c.moteur;
    const bool plan = m.capacites & SBX_VUE_DESSUS;
    const auto scene = lit(humide);
    const unsigned eau = humide ? SBX_ABSORPTION : 0;
    auto creer = [&](unsigned mode) {
        return std::unique_ptr<void, decltype(m.detruire)>(c.creer(scene.contrat(mode)), m.detruire);
    };
    auto essai = creer(eau | SBX_EMPREINTES), temoin = creer(eau);
    auto echec = [&](const char* motif) {
        std::fprintf(stderr, "%s lit %s : %s\n", c.id().c_str(), humide ? "humide" : "sec", motif);
        return false;
    };
    if (!essai || !temoin || !m.appuyer_sable || !m.energie_appuis || !m.bilan_eau_sable)
        return echec("contrat d’appui ou bilan absent");
    for (int i = 0; gpu && i < m.nb_reglages; ++i)
        if (std::string(m.reglages[i].id) == "gpu" && m.reglage(essai.get(), i, -1) != 1)
            return echec("GPU demandé indisponible");

    std::vector<uint8_t> image(w * h), reference(w * h);
    m.avancer(essai.get(), 32);
    m.avancer(temoin.get(), 32);
    SbxEauSable initial{};
    if (!m.bilan_eau_sable(essai.get(), &initial)) return echec("stock initial indisponible");
    const auto masseSable = [&](void* monde) -> int64_t {
        if (m.masse_sable) return m.masse_sable(monde);
        m.materiaux(monde, image.data());
        return std::count(image.begin(), image.end(), SBX_SABLE);
    };
    const auto sableInitial = masseSable(essai.get());
    const SbxAppuiSable invalides[] = {
        {0, 2, h - 1, 1, 0}, {gauche, droite, surface, 0, 0},
        {gauche, droite, surface, std::numeric_limits<float>::quiet_NaN(), 0},
        {0, 1, h, 1, 0}, {-1, 1, surface, 1, 0}, {w, w + 1, surface, 1, 0}
    };
    if (m.appuyer_sable(essai.get(), invalides, 6) != 0 ||
        m.appuyer_sable(essai.get(), nullptr, 1) != 0)
        return echec("appui sur roche ou segment invalide accepté");
    int acceptes = 0;
    for (int i = 0; i < 32; ++i) {
        m.materiaux(essai.get(), image.data());
        const auto contacts = bandes(image, plan);
        const int n = int(contacts.size());
        const int a = m.appuyer_sable(essai.get(), contacts.data(), n);
        if (a < 0 || a > n || m.appuyer_sable(temoin.get(), contacts.data(), n) != 0)
            return echec("nombre de segments acceptés incorrect");
        acceptes += a;
        m.avancer(essai.get(), 1);
        m.avancer(temoin.get(), 1);
    }
    // Le pied a été retiré. Lire à nouveau le substrat sans corps ni dessin de pied.
    m.avancer(essai.get(), 3);
    m.avancer(temoin.get(), 3);
    if (!acceptes) return echec("aucun contact avec le lit");
    SbxEnergieAppui charge{}, sansCharge{};
    if (!m.energie_appuis(essai.get(), &charge) || !m.energie_appuis(temoin.get(), &sansCharge) ||
        sansCharge.external_work != 0 || !std::isfinite(charge.external_work))
        return echec("le bilan de travail et son témoin divergent");
    const double interne = charge.potential + charge.kinetic + charge.elastic + charge.surface + charge.thermal;
    const double somme = std::abs(charge.potential) + std::abs(charge.kinetic) + std::abs(charge.elastic) +
                         std::abs(charge.surface) + std::abs(charge.thermal) + std::abs(charge.external_work);
    if (!std::isfinite(interne) || std::abs(interne - charge.external_work) > 1e-6 * std::max(somme, 1e-20))
        return echec("le travail fourni ne se retrouve pas dans le terrain");
    SbxEauSable fin{};
    if (masseSable(essai.get()) != sableInitial || !m.bilan_eau_sable(essai.get(), &fin) ||
        initial.libre - fin.libre != fin.retenue - initial.retenue)
        return echec("perte de sable ou d’eau");
    if (!humide) {
        if (plan) {
            if (!m.nuances) return echec("hauteur de colonne illisible");
            m.nuances(essai.get(), image.data());
            m.nuances(temoin.get(), reference.data());
            const int debut = (surface + 5) * w + gauche;
            if (std::equal(image.begin() + debut, image.begin() + debut + droite - gauche, reference.begin() + debut))
                return echec("aucun relief local après retrait de la charge");
        } else {
            m.materiaux(essai.get(), image.data());
            m.materiaux(temoin.get(), reference.data());
            int creux = 0;
            for (int x = gauche; x < droite; ++x) creux += sommet(image, x) - sommet(reference, x);
            if (creux <= 0) return echec("la surface sous le pied ne baisse pas par rapport au témoin");
        }
    }
    return true;
}
}

int main(int argc, char** argv) {
    sbx_fixer_fils(1);
    const bool gpu = argc == 2 && std::string(argv[1]) == "--exiger-gpu";
    const std::string selection = argc == 2 && !gpu ? argv[1] : "";
    int nombre = 0;
    bool succes = true;
    for (const auto& c : sbx::matrice()) {
        if (!selection.empty() && selection != c.moteur->id && selection != c.id()) continue;
        if ((c.reglages().find("gpu=oui") != std::string::npos) != gpu) continue;
        succes &= verifier(c, false, gpu);
        succes &= verifier(c, true, gpu);
        ++nombre;
    }
    std::printf("%d configurations, appuis sur sol sec et humide\n", nombre);
    return nombre && succes ? 0 : 1;
}
