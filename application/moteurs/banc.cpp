#include "banc.hpp"
#include "gpu.hpp"
#include "version.h"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <numeric>
#include <set>

#if defined(__linux__)
#include <unistd.h>
#elif defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <psapi.h>
#endif

namespace sbx {
const std::vector<ModeInteraction>& modesBanc() {
    static const std::vector<ModeInteraction> modes = [] {
        const ModeInteraction fonctionnalites[] = {{SBX_ABSORPTION, "absorption"}, {SBX_EMPREINTES, "empreintes"},
                                                 {SBX_CYCLE_EAU, "cycle-eau"}};
        std::vector<ModeInteraction> combinaisons{{0, "temoin"}};
        for (const auto& ajout : fonctionnalites) {
            const auto nombre = combinaisons.size();
            for (std::size_t i = 0; i < nombre; ++i) {
                const auto& base = combinaisons[i];
                auto nom = base.masque == 0 ? ajout.nom : base.nom + "+" + ajout.nom;
                combinaisons.push_back({base.masque | ajout.masque, std::move(nom)});
            }
        }
        return combinaisons;
    }();
    return modes;
}

namespace {
// La matrice énumère en dernier les deux poses de chaque climat. Les garder
// côte à côte, en alternant la première pose et le premier climat pour
// répartir la chauffe de l'appareil entre les réglages.
void alternerReglages(std::vector<Configuration>& configs) {
    if (configs.size() < 2) return;
    const auto& m = *configs.front().moteur;
    if (m.nb_reglages && !std::strcmp(m.reglages[m.nb_reglages - 1].id, "poses") &&
        m.reglages[m.nb_reglages - 1].nb_valeurs == 2 && configs.size() % 2 == 0) {
        for (std::size_t i = 0; i < configs.size(); i += 2)
            std::swap(configs[i], configs[i + 1]);
        std::rotate(configs.begin(), configs.begin() + 2, configs.end());
    } else {
        std::rotate(configs.begin(), configs.begin() + 1, configs.end());
    }
}

// Instantané de la mémoire résidente de tout le processus, hors chronométrage.
std::int64_t memoireResidenteKio() {
#if defined(__linux__)
    long pages = 0;
    if (auto* f = std::fopen("/proc/self/statm", "r")) {
        const int lu = std::fscanf(f, "%*d %ld", &pages);
        std::fclose(f);
        const long taille = sysconf(_SC_PAGESIZE);
        if (lu == 1 && taille > 0) return std::int64_t(pages) * taille / 1024;
    }
#elif defined(_WIN32)
    PROCESS_MEMORY_COUNTERS mem{};
    if (GetProcessMemoryInfo(GetCurrentProcess(), &mem, sizeof mem)) return mem.WorkingSetSize / 1024;
#endif
    return -1;
}

double maintenant() {
    using namespace std::chrono;
    return duration<double>(steady_clock::now().time_since_epoch()).count();
}
const char* nomInteractions(unsigned interactions) {
    for (const auto& mode : modesBanc())
        if (mode.masque == interactions) return mode.nom.c_str();
    return "inconnu";
}

// Les stocks sont lus hors chronométrage. Les flux du pas et les apports du
// monde extérieur se comparent par différence entre deux relevés cumulatifs.
enum class LectureCycle { debut, fin, variation };
struct ColonneCycle {
    const char* nom;
    std::int64_t sbx_cycle_budget::*champ;
    LectureCycle lecture = LectureCycle::variation;
};
constexpr ColonneCycle colonnesCycle[] = {
    {"vapeur début", &sbx_cycle_budget::vapor, LectureCycle::debut},
    {"vapeur fin", &sbx_cycle_budget::vapor, LectureCycle::fin},
    {"condensat début", &sbx_cycle_budget::condensate, LectureCycle::debut},
    {"condensat fin", &sbx_cycle_budget::condensate, LectureCycle::fin},
    {"air sec début", &sbx_cycle_budget::dry_air, LectureCycle::debut},
    {"air sec fin", &sbx_cycle_budget::dry_air, LectureCycle::fin},
    {"évaporation eau libre", &sbx_cycle_budget::evaporated_free},
    {"évaporation pores", &sbx_cycle_budget::evaporated_retained},
    {"réévaporation gouttes", &sbx_cycle_budget::evaporated_drops},
    {"condensation", &sbx_cycle_budget::condensed},
    {"rosée", &sbx_cycle_budget::dew},
    {"pluie déposée", &sbx_cycle_budget::rain_deposited},
    {"Δ cycle thermique", &sbx_cycle_budget::thermal},
    {"Δ cycle latent", &sbx_cycle_budget::latent},
    {"Δ cycle surface", &sbx_cycle_budget::surface},
    {"Δ cycle pesanteur", &sbx_cycle_budget::potential},
    {"Δ cycle cinétique", &sbx_cycle_budget::kinetic},
    {"chaleur imposée", &sbx_cycle_budget::heat_input},
    {"travail extérieur cycle", &sbx_cycle_budget::external_work},
    {"eau entrante", &sbx_cycle_budget::boundary_water_in},
    {"eau sortante", &sbx_cycle_budget::boundary_water_out},
    {"air sec entrant", &sbx_cycle_budget::boundary_air_in},
    {"air sec sortant", &sbx_cycle_budget::boundary_air_out},
    {"énergie entrante", &sbx_cycle_budget::boundary_energy_in},
    {"énergie sortante", &sbx_cycle_budget::boundary_energy_out},
    {"eau du pinceau", &sbx_cycle_budget::added_water},
};

std::int64_t eauInterieure(const sbx_cycle_budget& b) {
    return b.free_water + b.retained_water + b.vapor + b.condensate
           - b.boundary_water_in + b.boundary_water_out - b.added_water;
}
std::int64_t airInterieur(const sbx_cycle_budget& b) {
    return b.dry_air - b.boundary_air_in + b.boundary_air_out;
}
std::int64_t energieInterieure(const sbx_cycle_budget& b) {
    return b.thermal + b.latent + b.surface + b.potential + b.kinetic - b.heat_input
           - b.external_work - b.boundary_energy_in + b.boundary_energy_out;
}

// Même fenêtre autour du bassin pour les trois hauteurs. Le reste de la
// carte entre dans les bilans globaux. Aucun de ces relevés n'est chronométré.
std::uint32_t empreinteBassin(const SbxMoteur& m, void* monde) {
    std::uint32_t h = 2166136261u;
    const auto ajouter = [&](std::uint32_t valeur) { h = (h ^ valeur) * 16777619u; };
    for (int y = 0; y < 128; ++y) for (int x = 0; x < 128; ++x) {
        SbxPixel p{};
        sbx_cycle_cell c{};
        m.inspecter(monde, x, y, &p);
        m.cycle_local(monde, x, y, &c);
        ajouter(p.materiau); ajouter(p.saturation); ajouter(c.temperature); ajouter(c.relative_humidity);
        ajouter(c.dry_air); ajouter(c.vapor); ajouter(c.condensate); ajouter(c.deposited_water);
    }
    return h;
}

bool memeEvolution(const ResultatBanc& a, const ResultatBanc& b) {
    if (a.empreinteBassin != b.empreinteBassin || a.debut.libre != b.debut.libre || a.fin.libre != b.fin.libre ||
        a.debut.retenue != b.debut.retenue || a.fin.retenue != b.fin.retenue) return false;
    for (const auto& col : colonnesCycle) {
        const auto champ = col.champ;
        // La carte ajoutée apporte un stock initial d'air sec et de chaleur,
        // et décale l'origine de la pesanteur. Leurs variations sont comparables.
        if (a.cycleFin.*champ - a.cycleDebut.*champ != b.cycleFin.*champ - b.cycleDebut.*champ) return false;
    }
    return true;
}

std::string cle(const std::string& moteur, const std::string& scene, unsigned interactions) {
    return moteur + "\t" + scene + "\t" + nomInteractions(interactions);
}

ResultatBanc ligne(const std::string& moteur, const std::string& reglages,
                   const std::string& scene, unsigned interactions, const std::string& remarque = {}) {
    ResultatBanc r{moteur, reglages, scene, remarque};
    r.interactions = interactions;
    return r;
}
}

InfoVersion infoVersion() { return {SBX_BUILD, SBX_BRANCHE, SBX_COMMIT, SBX_PLATEFORME}; }

Banc::Banc(ProtocoleBanc protocole) : p_(std::move(protocole)) {
    if (p_.echelleCycle) {
        std::vector<Configuration> configs;
        for (const auto& c : matrice())
            if (!std::strcmp(c.moteur->id, "principal")) configs.push_back(c);
        for (int hauteur : {192, 768, 3072}) {
            for (const auto& scene : scenesClimat()) {
                const auto nom = std::string(scene.id) + " (192x" + std::to_string(hauteur) + ")";
                for (const auto& c : configs) {
                    attendus_.push_back(cle(c.id(), nom, SBX_CYCLE_EAU));
                    taches_.push_back({c, &scene, SBX_CYCLE_EAU, 192, hauteur, nom});
                }
                alternerReglages(configs);
            }
        }
        return;
    }
    if (p_.interactions.empty()) {
        for (const auto& mode : modesBanc()) p_.interactions.push_back(mode.masque);
    }
    std::vector<Configuration> configs;
    if (p_.moteurs.empty()) configs = matrice();
    else for (const auto& id : p_.moteurs) {
        Configuration c;
        std::string erreur;
        if (lireConfiguration(id, c, &erreur)) configs.push_back(c);
        else {
            for (const auto& s : p_.scenes)
                for (unsigned interaction : p_.interactions) {
                    attendus_.push_back(cle(id, s, interaction));
                    resultats_.push_back(ligne(id, "", s, interaction, "CONFIGURATION INCONNUE (" + erreur + ")"));
                }
        }
    }
    for (const auto& id : p_.scenes)
        for (unsigned interaction : p_.interactions) {
            for (const auto& c : configs) {
                attendus_.push_back(cle(c.id(), id, interaction));
                if (auto* s = trouverSceneBanc(id)) taches_.push_back({c, s, interaction, p_.largeur, p_.hauteur, id});
                else resultats_.push_back(ligne(c.id(), c.reglages(), id, interaction, "SCENE INCONNUE"));
            }
            if (p_.moteurs.empty()) alternerReglages(configs);
        }
}

std::vector<std::string> Banc::manquants() const {
    std::multiset<std::string> absents(attendus_.begin(), attendus_.end());
    for (const auto& r : resultats_) {
        const auto ligne = absents.find(cle(r.moteur, r.scene, r.interactions));
        if (ligne != absents.end()) absents.erase(ligne);
    }
    return {absents.begin(), absents.end()};
}

std::size_t Banc::echecs() const {
    return std::count_if(resultats_.begin(), resultats_.end(), [](const ResultatBanc& r) { return !r.ok && !r.indisponible; });
}

bool Banc::reussi() const {
    return fini() && !attendus_.empty() && manquants().empty() && echecs() == 0;
}

Banc::~Banc() { if (monde_) taches_[courante_].config.moteur->detruire(monde_); }

bool Banc::fini() const { return courante_ >= taches_.size(); }

double Banc::progression() const {
    if (taches_.empty()) return 1;
    const double total = p_.echauffement + p_.mesures;
    return (courante_ + (fini() ? 0 : pas_ / total)) / taches_.size();
}

std::string Banc::etape() const {
    if (fini()) return "TERMINE";
    return taches_[courante_].config.nom() + " / " + (p_.echelleCycle ? taches_[courante_].nom : taches_[courante_].scene->bouton);
}

void Banc::demarrer() {
    const auto& t = taches_[courante_];
    const Scene scene = construireScene(*t.scene, t.largeur, t.hauteur, p_.graine);
    const SbxScene contrat = scene.contrat(t.interactions);
    personnages_.charger(contrat, t.config.moteur);
    monde_ = t.config.creer(contrat);
    pas_ = 0;
    temps_.clear();
    temps_.reserve(std::size_t(p_.mesures));
    if (monde_ && !personnages_.placer(*t.config.moteur, monde_)) {
        t.config.moteur->detruire(monde_);
        monde_ = nullptr;
        resultats_.push_back(ligne(t.config.id(), t.config.reglages(), t.nom, t.interactions,
                                   "VOLUME INDISPONIBLE POUR LES CORPS"));
        // Un moteur sans la fonction `occuper` (vue de dessus) ne peut pas
        // recevoir de corps : la ligne est notée indisponible, pas en échec.
        // Le refus d'un moteur qui a cette fonction reste un échec.
        if (!t.config.moteur->occuper) {
            resultats_.back().remarque = "CORPS NON PRIS EN CHARGE PAR CE MOTEUR";
            resultats_.back().indisponible = true;
        }
        ++courante_;
        return;
    }
    if (!monde_) {
        resultats_.push_back(ligne(t.config.id(), t.config.reglages(), t.nom, t.interactions,
                                   "CREATION IMPOSSIBLE (MEMOIRE OU TAILLE NON PRISE EN CHARGE PAR CES REGLAGES)"));
        ++courante_;
        return;
    }
    // Un réglage « gpu » demandé mais refusé par le monde (pas de carte, pas de
    // pilote) : mesurer le CPU sous le nom du GPU fausserait le rapport.
    const SbxMoteur& m = *t.config.moteur;
    for (int i = 0; m.reglage && i < m.nb_reglages; ++i) {
        if (std::string(m.reglages[i].id) != "gpu" || m.reglage(monde_, i, -1) == t.config.valeurs[std::size_t(i)]) continue;
        auto r = ligne(t.config.id(), t.config.reglages(), t.nom, t.interactions, gpu::description());
        r.indisponible = true;
        resultats_.push_back(r);
        m.detruire(monde_);
        monde_ = nullptr;
        ++courante_;
        return;
    }
    bilanInitial_ = m.bilan_eau_sable && m.bilan_eau_sable(monde_, &eauInitiale_);
    cycleInitialValide_ = (t.interactions & SBX_CYCLE_EAU) && m.cycle_eau && m.cycle_eau(monde_, &cycleInitial_);
    cycleEchauffeValide_ = false;
    tuilesVisitees_ = 0; tuilesTotales_ = 0;
    bilanEchauffe_ = false;
    energieEchauffee_ = false;
    transportEchauffe_ = false;
}

void Banc::terminer() {
    const auto& t = taches_[courante_];
    const SbxMoteur& moteur = *t.config.moteur;
    auto r = ligne(t.config.id(), t.config.reglages(), t.nom, t.interactions);
    std::vector<std::uint8_t> m(std::size_t(t.largeur) * t.hauteur);
    moteur.materiaux(monde_, m.data());
    r.empreinte = empreinte(m.data(), m.size());
    r.debut = eauApresEchauffement_;
    r.appuisMesures = personnages_.appuisSable() - appuisApresEchauffement_;
    SbxEnergieAppui energieAppuis{};
    r.bilanAppuis = bilanAppuisInitial_ && moteur.energie_appuis(monde_, &energieAppuis);
    if (r.bilanAppuis) r.travailAppuis = energieAppuis.external_work - energieAppuisInitiale_.external_work;
    r.bilanEau = bilanInitial_ && bilanEchauffe_ && moteur.bilan_eau_sable(monde_, &r.fin);
    if (t.interactions & SBX_CYCLE_EAU) {
        r.cycleDebut = cycleApresEchauffement_;
        r.bilanCycle = cycleInitialValide_ && cycleEchauffeValide_ && moteur.cycle_eau(monde_, &r.cycleFin);
    }
    SbxEnergieMouillage finale{};
    r.bilanMouillage = energieEchauffee_ && moteur.energie_mouillage(monde_, &finale);
    if (r.bilanMouillage) {
        const auto& d = energieApresEchauffement_;
        r.energie = {finale.potential - d.potential, finale.kinetic - d.kinetic,
                     finale.surface - d.surface, finale.thermal - d.thermal};
    }
    SbxEnergieTransport transportFinal{};
    r.bilanTransport = transportEchauffe_ && moteur.energie_transport(monde_, &transportFinal);
    if (r.bilanTransport) {
        const auto& d = transportApresEchauffement_;
        r.transport = {transportFinal.potential - d.potential, transportFinal.kinetic - d.kinetic,
                       transportFinal.thermal - d.thermal, transportFinal.carrier_work - d.carrier_work,
                       transportFinal.external_work - d.external_work};
    }
    const SbxGrille grille = moteur.grille_physique ? moteur.grille_physique(monde_) : SbxGrille{};
    // Avec le réglage « gpu » : quelques pas de plus, hors mesure et après
    // l'empreinte, où chaque passe est attendue une à une pour dire où part le
    // temps. L'attente ajoute un coût fixe à chaque passe : comparer les passes
    // entre elles, pas leur somme à la médiane.
    std::string passes;
    for (int i = 0; moteur.reglage && i < moteur.nb_reglages; ++i) {
        if (std::string(moteur.reglages[i].id) != "gpu" || moteur.reglage(monde_, i, -1) != 1) continue;
        const int pas = 10;
        gpu::profiler(true);
        for (int k = 0; k < pas; ++k) moteur.avancer(monde_, 1);
        gpu::profiler(false);
        passes = gpu::profil(pas);
    }
    if (p_.echelleCycle) {
        if (std::string(t.scene->id) == "bassin-local") r.empreinteBassin = empreinteBassin(moteur, monde_);
        r.tuilesTotales = tuilesTotales_;
        if (!temps_.empty()) r.tuilesParPas = double(tuilesVisitees_) / temps_.size();
        r.memoireKio = memoireResidenteKio();
    }
    moteur.detruire(monde_);
    monde_ = nullptr;
    if (!temps_.empty()) {
        std::vector<double> tri = temps_;
        std::sort(tri.begin(), tri.end());
        r.mediane = tri[tri.size() / 2] * 1000;
        r.p95 = tri[std::min(tri.size() - 1, std::size_t(tri.size() * 0.95))] * 1000;
        r.moyenne = std::accumulate(tri.begin(), tri.end(), 0.0) / tri.size() * 1000;
        r.ok = true;
    }
    const Scene scene = construireScene(*t.scene, t.largeur, t.hauteur, p_.graine);
    r.remarque = decrireIncompatibilites(moteur, incompatibilites(scene, moteur));
    auto noter = [&](const char* texte) {
        if (!r.remarque.empty()) r.remarque += " / ";
        r.remarque += texte;
    };
    if (p_.echelleCycle && r.tuilesTotales <= 0) { r.ok = false; noter("COMPTE DES TUILES INDISPONIBLE"); }
    if (p_.echelleCycle && std::string(t.scene->id) == "bassin-local") {
        const auto temoin = std::find_if(resultats_.begin(), resultats_.end(), [&](const ResultatBanc& autre) {
            return autre.moteur == r.moteur && autre.scene == "bassin-local (192x192)";
        });
        if (temoin != resultats_.end() && (!temoin->ok || !memeEvolution(r, *temoin))) {
            r.ok = false;
            noter("LE BASSIN DIFFERE DU TEMOIN 192x192");
        }
    }
    if (personnages_.parcoursEnPlan()) noter("Vue de dessus, parcours au sol");
    else if (personnages_.decorSeulEnVueDeDessus()) noter("Vue de dessus, decor sans personnages");
    if (!personnages_.liste().empty() && !personnages_.parcoursEnPlan() && !moteur.remuer_eau)
        noter("SILLAGE INDISPONIBLE");
    if (grille.largeur > 0 && grille.hauteur > 0) {
        char resolution[120];
        std::snprintf(resolution, sizeof resolution, "Grille physique %d x %d mailles (%.1f x %.1f pixels/maille)",
                      grille.largeur, grille.hauteur, double(t.largeur) / grille.largeur,
                      double(t.hauteur) / grille.hauteur);
        if (!r.remarque.empty()) r.remarque += " / ";
        r.remarque += resolution;
    }
    if (!passes.empty()) {
        if (!r.remarque.empty()) r.remarque += " / ";
        r.remarque += passes;
    }
    const auto conserve = [&](const SbxEauSable& e) {
        return e.libre >= 0 && e.retenue >= 0 &&
               eauInitiale_.libre - e.libre == e.retenue - eauInitiale_.retenue;
    };
    if (!r.bilanEau) {
        noter("BILAN EAU INDISPONIBLE");
        r.ok = false;
    } else if (t.interactions & SBX_CYCLE_EAU) {
        if (!r.bilanCycle) {
            noter("BILAN CYCLE INDISPONIBLE");
            r.ok = false;
        } else {
            auto verifier = [&](const sbx_cycle_budget& b, const SbxEauSable& liquide) {
                if (b.free_water != liquide.libre || b.retained_water != liquide.retenue ||
                    b.free_water < 0 || b.retained_water < 0 || b.vapor < 0 || b.condensate < 0 ||
                    eauInterieure(b) != eauInterieure(cycleInitial_)) {
                    noter("BILAN EAU NON CONSERVE");
                    r.ok = false;
                }
                if (b.dry_air < 0 || airInterieur(b) != airInterieur(cycleInitial_)) {
                    noter("BILAN AIR SEC NON CONSERVE");
                    r.ok = false;
                }
                if (energieInterieure(b) != energieInterieure(cycleInitial_)) {
                    noter("BILAN ENERGIE DU CYCLE NON CONSERVE");
                    r.ok = false;
                }
            };
            verifier(r.cycleDebut, r.debut);
            verifier(r.cycleFin, r.fin);
            if (r.cycleFin.evaporated_retained == r.cycleDebut.evaporated_retained)
                noter("Aucun séchage des pores pendant les pas chronométrés");
            if (r.cycleFin.evaporated_free == r.cycleDebut.evaporated_free)
                noter("Aucune évaporation d'eau libre pendant les pas chronométrés");
            if (r.cycleFin.condensed == r.cycleDebut.condensed)
                noter("Aucune condensation pendant les pas chronométrés");
            if (r.cycleFin.rain_deposited == r.cycleDebut.rain_deposited)
                noter("Aucune pluie déposée pendant les pas chronométrés");
        }
    } else if (!conserve(r.debut) || !conserve(r.fin)) {
        noter("BILAN EAU NON CONSERVE");
        r.ok = false;
    }
    if ((r.interactions & SBX_ABSORPTION) && r.bilanEau && r.bilanMouillage &&
        r.fin.retenue == r.debut.retenue && r.energie.potential == 0 && r.energie.kinetic == 0 &&
        r.energie.surface == 0 && r.energie.thermal == 0) {
        if (!r.remarque.empty()) r.remarque += " / ";
        r.remarque += "Aucune variation de mouillage mesurable pendant les pas chronométrés";
    }
    if ((r.interactions & SBX_EMPREINTES) && !r.appuisMesures)
        noter("Aucun appui sur le sable pendant les pas chronométrés");
    else if ((r.interactions & SBX_EMPREINTES) && r.bilanAppuis && r.travailAppuis == 0)
        noter("Appuis portés, travail net nul pendant les pas chronométrés");
    resultats_.push_back(r);
    ++courante_;
}

bool Banc::travailler(double budget) {
    const double fin = maintenant() + budget;
    while (!fini()) {
        if (!monde_) { demarrer(); if (!monde_) continue; }
        const auto& t = taches_[courante_];
        while (pas_ < p_.echauffement + p_.mesures) {
            if (pas_ == p_.echauffement) {
                const SbxMoteur& m = *t.config.moteur;
                if (t.interactions & SBX_CYCLE_EAU)
                    cycleEchauffeValide_ = m.cycle_eau && m.cycle_eau(monde_, &cycleApresEchauffement_);
                transportEchauffe_ = m.energie_transport && m.energie_transport(monde_, &transportApresEchauffement_);
                energieEchauffee_ = m.energie_mouillage && m.energie_mouillage(monde_, &energieApresEchauffement_);
                bilanEchauffe_ = m.bilan_eau_sable && m.bilan_eau_sable(monde_, &eauApresEchauffement_);
                appuisApresEchauffement_ = personnages_.appuisSable();
                bilanAppuisInitial_ = m.energie_appuis && m.energie_appuis(monde_, &energieAppuisInitiale_);
            }
            const double a = maintenant();
            personnages_.avancer(*t.config.moteur, monde_);
            const double b = maintenant();
            if (pas_ >= p_.echauffement) {
                temps_.push_back(b - a);
                if (p_.echelleCycle) {
                    char stats[128]{};
                    t.config.moteur->statistique(monde_, stats, sizeof stats);
                    int visites = 0;
                    int total = 0;
                    const char* climat = std::strstr(stats, "CLIMAT ");
                    if (!climat || std::sscanf(climat, "CLIMAT %d/%d", &visites, &total) != 2 ||
                        visites < 0 || visites > total || total <= 0) tuilesTotales_ = -1;
                    else if (tuilesTotales_ >= 0) { tuilesTotales_ = total; tuilesVisitees_ += visites; }
                }
            }
            ++pas_;
            if (b >= fin) return false;
        }
        terminer();
        if (maintenant() >= fin) return fini();
    }
    return true;
}

std::string Banc::rapport() const {
    const auto v = infoVersion();
    char ligne[4096];
    std::string t;
    std::snprintf(ligne, sizeof ligne,
                  "Banc Sandboxer\nVersion : %s · %s (%s)\nPlateforme : %s\nFils : %d\n"
                  "Protocole : %d x %d, graine %u, %d pas d'échauffement, %d pas mesurés hors rendu\n",
                  v.branche.c_str(), v.build.c_str(), v.commit.c_str(), v.plateforme.c_str(), sbx_fils(),
                  p_.largeur, p_.hauteur, unsigned(p_.graine), p_.echauffement, p_.mesures);
    if (p_.echelleCycle) {
        std::snprintf(ligne, sizeof ligne, "Banc d’échelle du cycle de l’eau\nVersion : %s · %s (%s)\nPlateforme : %s\nFils : %d\n"
                      "Protocole : 192 pixels de large, 192 / 768 / 3072 lignes, graine %u, %d pas d’échauffement, %d mesurés hors rendu\n"
                      "Tuiles distinctes vérifiées pour le repos ou parcourues par la physique, comptées une fois par pas et moyennées. Mémoire résidente du processus à la fin de chaque essai.\n",
                      v.branche.c_str(), v.build.c_str(), v.commit.c_str(), v.plateforme.c_str(), sbx_fils(),
                      unsigned(p_.graine), p_.echauffement, p_.mesures);
    }
    t += ligne;
    bool aGpu = false;
    for (const auto& r : resultats_) aGpu |= r.reglages.find("gpu=oui") != std::string::npos;
    if (aGpu) t += std::string("GPU : ") + gpu::description() + "\n";
    if (aGpu && !gpu::sonde().empty()) t += "Sonde GPU, ms par passe (64 passes enchainees, cible, format, lectures) : " + gpu::sonde() + "\n";
    for (int k = 0; k < sbx_nb_moteurs; ++k)
        if (sbx_moteurs[k]->parametres) t += std::string("Paramètres ") + sbx_moteurs[k]->id + " : " + sbx_moteurs[k]->parametres + "\n";
    t += "\nEau libre et retenue hors chronométrage (64 unités par pixel plein pour principal).\n";
    t += "Les segments d’appui comptent les contacts acceptés pendant la mesure. Le travail reçu par le terrain est en unités natives.\n";
    t += "Variations d’énergie dues au mouillage pendant la mesure, en unités propres au moteur.\n";
    t += "Cycle de l’eau : stocks en quanta, flux et variations d’énergie pendant les seuls pas mesurés. La rosée fait partie de la condensation.\n";
    t += "Les colonnes de transport décrivent l’énergie emportée par l’eau retenue.\n";
    t += "\nmoteur\tréglages\tscène\tmédiane ms\tp95 ms\tmoyenne ms\tempreinte\tremarque\tinteractions\teau libre début\teau retenue début\teau libre fin\teau retenue fin\tsegments d’appui\ttravail des appuis\tΔ pesanteur\tΔ cinétique\tΔ surface\tΔ thermique\ttransport pesanteur\ttransport cinétique\ttransport thermique\ttravail du squelette\ttravail extérieur transport";
    for (const auto& colonne : colonnesCycle) { t += '\t'; t += colonne.nom; }
    if (p_.echelleCycle) t += "\ttuiles visitées/pas\ttuiles totales\tmémoire résidente Kio\tempreinte climat du bassin 128x128";
    t += '\n';
    for (const auto& r : resultats_) {
        if (r.ok)
            std::snprintf(ligne, sizeof ligne, "%s\t%s\t%s\t%.3f\t%.3f\t%.3f\t%08x\t%s", r.moteur.c_str(), r.reglages.c_str(),
                          r.scene.c_str(), r.mediane, r.p95, r.moyenne, unsigned(r.empreinte), r.remarque.c_str());
        else
            std::snprintf(ligne, sizeof ligne, "%s\t%s\t%s\t-\t-\t-\t-\t%s", r.moteur.c_str(), r.reglages.c_str(),
                          r.scene.c_str(), r.remarque.c_str());
        t += ligne;
        t += "\t";
        t += nomInteractions(r.interactions);
        if (r.bilanEau)
            t += "\t" + std::to_string(r.debut.libre) + "\t" + std::to_string(r.debut.retenue)
               + "\t" + std::to_string(r.fin.libre) + "\t" + std::to_string(r.fin.retenue);
        else t += "\t-\t-\t-\t-";
        t += r.ok ? "\t" + std::to_string(r.appuisMesures) : "\t-";
        if (r.bilanAppuis) {
            std::snprintf(ligne, sizeof ligne, "\t%.9g", r.travailAppuis);
            t += ligne;
        } else t += "\t-";
        if (r.bilanMouillage) {
            std::snprintf(ligne, sizeof ligne, "\t%.9g\t%.9g\t%.9g\t%.9g",
                          r.energie.potential, r.energie.kinetic, r.energie.surface, r.energie.thermal);
            t += ligne;
        } else t += "\t-\t-\t-\t-";
        if (r.bilanTransport) {
            std::snprintf(ligne, sizeof ligne, "\t%.9g\t%.9g\t%.9g\t%.9g\t%.9g",
                          r.transport.potential, r.transport.kinetic, r.transport.thermal,
                          r.transport.carrier_work, r.transport.external_work);
            t += ligne;
        } else t += "\t-\t-\t-\t-\t-";
        for (const auto& colonne : colonnesCycle) {
            t += '\t';
            if (!r.bilanCycle) { t += '-'; continue; }
            const auto debut = r.cycleDebut.*colonne.champ, fin = r.cycleFin.*colonne.champ;
            switch (colonne.lecture) {
            case LectureCycle::debut: t += std::to_string(debut); break;
            case LectureCycle::fin: t += std::to_string(fin); break;
            case LectureCycle::variation: t += std::to_string(fin - debut); break;
            }
        }
        if (p_.echelleCycle) {
            std::snprintf(ligne, sizeof ligne, "\t%.2f\t%d", r.tuilesParPas, r.tuilesTotales);
            t += r.ok ? ligne : "\t-\t-";
            t += "\t" + (r.memoireKio >= 0 ? std::to_string(r.memoireKio) : "-");
            std::snprintf(ligne, sizeof ligne, "\t%08x", unsigned(r.empreinteBassin));
            t += r.scene.find("bassin-local (") == 0 ? ligne : "\t-";
        }
        t += '\n';
    }
    const auto absents = manquants();
    if (const auto n = echecs()) t += "\nMesures en échec : " + std::to_string(n) + "\n";
    if (const auto n = std::count_if(resultats_.begin(), resultats_.end(), [](const ResultatBanc& r) { return r.indisponible; }))
        t += "\nMesures indisponibles (motif dans la colonne remarque) : " + std::to_string(n) + "\n";
    std::snprintf(ligne, sizeof ligne, "\nCouverture : %d lignes attendues, %d manquantes\n", int(attendus_.size()), int(absents.size()));
    t += ligne;
    for (const auto& a : absents) t += "MANQUE\t" + a + "\n";
    return t;
}

} // namespace sbx
