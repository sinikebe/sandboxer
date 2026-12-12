// Banc de mesure commun : chaque moteur sur les mêmes scènes, même taille,
// même graine, même protocole (échauffement puis pas mesurés un par un, hors
// rendu). Le travail est découpé en tranches pour que la coquille reste
// réactive pendant la mesure.
#pragma once
#include "configuration.hpp"
#include "scenes.hpp"
#include "personnages.hpp"

#include <memory>
#include <string>
#include <vector>

namespace sbx {

struct ModeInteraction {
    unsigned masque;
    std::string nom;
};
const std::vector<ModeInteraction>& modesBanc();

struct ProtocoleBanc {
    int largeur = 960, hauteur = 540;
    int echauffement = 200, mesures = 1000;
    std::uint32_t graine = 1;
    std::vector<std::string> scenes{sbx::scenes().front().id};
    // Sans sélection explicite, mesurer tous les réglages du moteur principal.
    std::vector<std::string> moteurs;
    // Sans filtre, mesurer le témoin et toutes les combinaisons de fonctionnalités.
    std::vector<unsigned> interactions;
    bool echelleCycle = false;
};

struct ResultatBanc {
    std::string moteur, reglages, scene, remarque;  // moteur : identifiant de la configuration
    bool ok = false;
    // Vrai si l'appareil ou le moteur ne permet pas la mesure (GPU, corps) :
    // elle figure au rapport avec sa raison et ne compte pas comme un échec.
    bool indisponible = false;
    double mediane = 0, p95 = 0, moyenne = 0;  // ms par pas
    std::uint32_t empreinte = 0;
    unsigned interactions = 0;
    double tuilesParPas = 0;
    int tuilesTotales = 0;
    std::uint32_t empreinteBassin = 0;
    std::int64_t memoireKio = -1;
    SbxEauSable debut{}, fin{};
    bool bilanEau = false;
    bool bilanCycle = false;
    sbx_cycle_budget cycleDebut{}, cycleFin{};
    SbxEnergieMouillage energie{};
    bool bilanMouillage = false;
    SbxEnergieTransport transport{};
    bool bilanTransport = false;
    std::uint64_t appuisMesures = 0;
    double travailAppuis = 0;
    bool bilanAppuis = false;
};

struct InfoVersion {
    std::string build, branche, commit, plateforme;
};
InfoVersion infoVersion();

class Banc {
public:
    explicit Banc(ProtocoleBanc protocole);
    ~Banc();
    // Avance la mesure pendant au plus `budget` secondes. Renvoie vrai à la fin.
    bool travailler(double budget);
    bool fini() const;
    bool reussi() const;             // toutes les mesures demandées ont réussi
    double progression() const;      // 0..1
    std::string etape() const;       // "CLAUDE LBM / NUAGE DENSE"
    const std::vector<ResultatBanc>& resultats() const { return resultats_; }
    std::string rapport() const;
    // Lignes attendues (configuration × scène) absentes des résultats ; vide si
    // la mesure couvre tout ce qui était demandé. Une combinaison impossible
    // compte comme présente : elle a sa ligne, avec sa raison.
    std::vector<std::string> manquants() const;

private:
    struct Tache {
        Configuration config;
        const DefinitionScene* scene;
        unsigned interactions;
        int largeur, hauteur;
        std::string nom;
    };
    void demarrer();
    void terminer();
    std::size_t echecs() const;
    ProtocoleBanc p_;
    std::vector<Tache> taches_;
    std::vector<std::string> attendus_;
    std::vector<ResultatBanc> resultats_;
    std::size_t courante_ = 0;
    void* monde_ = nullptr;
    Personnages personnages_;
    int pas_ = 0;
    std::uint64_t tuilesVisitees_ = 0;
    int tuilesTotales_ = 0;
    std::vector<double> temps_;
    SbxEauSable eauInitiale_{}, eauApresEchauffement_{};
    sbx_cycle_budget cycleInitial_{}, cycleApresEchauffement_{};
    bool cycleInitialValide_ = false, cycleEchauffeValide_ = false;
    std::uint64_t appuisApresEchauffement_ = 0;
    SbxEnergieAppui energieAppuisInitiale_{};
    bool bilanAppuisInitial_ = false;
    bool bilanInitial_ = false, bilanEchauffe_ = false;
    SbxEnergieMouillage energieApresEchauffement_{};
    bool energieEchauffee_ = false;
    SbxEnergieTransport transportApresEchauffement_{};
    bool transportEchauffe_ = false;
};

} // namespace sbx
