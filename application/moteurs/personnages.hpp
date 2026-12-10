#pragma once
#include "sbx_moteur.h"

#include <cstdint>
#include <optional>
#include <vector>

namespace sbx {

// En coupe, les silhouettes déplacent la matière et produisent un sillage.
// En plan, x et y désignent la projection au sol et l'altitude porte le saut.
struct Personnage {
    SbxParcours parcours{};
    // Une pose refusée par le gaz garde la silhouette qui occupe encore le monde.
    std::optional<unsigned> pasDePose;
    double x = 0, y = 0, vitesseY = 0;  // milieu de la semelle, en pixels
    int cible = 1, sens = 1, attente = 0, passages = 0, sauts = 0;
    int pasContreSable = 0, attentePlacement = 0;
    bool appui = false, mouille = false, vueDessus = false;
    double altitude = 0, vitesseImpact = 0, aireLaterale = 0;
    int sensAppui = 0;
    const char* etat() const;
};

class Personnages {
public:
    // Fournir le moteur adapte les parcours au plan de ses colonnes de terrain.
    void charger(const SbxScene& scene, const SbxMoteur* moteur = nullptr);
    bool decorSeulEnVueDeDessus() const { return decorSeul_; }
    bool parcoursEnPlan() const { return enPlan_; }
    std::uint64_t appuisSable() const { return appuisSable_; }
    // Les objets extérieurs et les acteurs utilisent une seule union de volumes.
    void fixerObjets(std::vector<SbxBande> objets);
    bool placer(const SbxMoteur& moteur, void* monde);
    void avancer(const SbxMoteur& moteur, void* monde, int pas = 1);
    const std::vector<Personnage>& liste() const { return acteurs_; }
    unsigned pas() const { return pas_; }

private:
    bool occuper(const SbxMoteur& moteur, void* monde, const std::vector<Personnage>& corps,
                 const Personnage* mobile = nullptr);
    void transmettreAppuis(const SbxMoteur& moteur, void* monde, const uint8_t* grille);
    int largeur_ = 0, hauteur_ = 0;
    unsigned pas_ = 0;
    std::uint64_t appuisSable_ = 0;
    std::vector<SbxAppuiSable> appuis_;
    std::vector<Personnage> acteurs_;
    std::vector<SbxContactEau> contacts_;
    std::vector<SbxBande> bandes_, objets_, objetsEnPlace_;
    bool volumesAPlacer_ = false, volumesEnPlace_ = false;
    bool decorSeul_ = false, enPlan_ = false, empreintes_ = false;
    std::vector<Personnage> proposes_;
    std::vector<uint8_t> lecture_;  // repli pour un moteur sans inspection locale
};

} // namespace sbx
