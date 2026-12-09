#pragma once
#include "sbx_moteur.h"

#include <vector>

namespace sbx {

// Les personnages se croisent librement. Leur silhouette exclut la matière.
// Le terrain les porte, l'eau les freine et leurs mouvements produisent un sillage.
struct Personnage {
    SbxParcours parcours{};
    double x = 0, y = 0, vitesseY = 0;  // milieu de la semelle, en pixels
    int cible = 1, sens = 1, attente = 0, passages = 0, sauts = 0;
    int pasContreSable = 0, attentePlacement = 0;
    bool appui = false, mouille = false;
    const char* etat() const;
};

class Personnages {
public:
    // Sans occupation volumique, une vue de dessus utilise le décor seul :
    // les parcours définis en coupe ne sont pas des parcours sur le plan.
    void charger(const SbxScene& scene, const SbxMoteur* moteur = nullptr);
    bool decorSeulEnVueDeDessus() const { return decorSeul_; }
    // Les objets extérieurs et les acteurs utilisent une seule union de volumes.
    void fixerObjets(std::vector<SbxBande> objets);
    bool placer(const SbxMoteur& moteur, void* monde);
    void avancer(const SbxMoteur& moteur, void* monde, int pas = 1);
    const std::vector<Personnage>& liste() const { return acteurs_; }
    unsigned pas() const { return pas_; }

private:
    bool occuper(const SbxMoteur& moteur, void* monde, const std::vector<Personnage>& corps,
                 const Personnage* mobile = nullptr);
    int largeur_ = 0, hauteur_ = 0;
    unsigned pas_ = 0;
    std::vector<Personnage> acteurs_;
    std::vector<SbxContactEau> contacts_;
    std::vector<SbxBande> bandes_, objets_, objetsEnPlace_;
    bool volumesAPlacer_ = false, decorSeul_ = false;
    std::vector<Personnage> proposes_;
    std::vector<uint8_t> lecture_;  // repli pour un moteur sans inspection locale
};

} // namespace sbx
