#pragma once
#include "sbx_moteur.h"

#include <vector>

namespace sbx {

// Les personnages se croisent librement. Leur empreinte teste le sol et les
// obstacles. L'eau les freine et reçoit leur sillage ; ils ne sont pas un matériau.
struct Personnage {
    SbxParcours parcours{};
    double x = 0, y = 0, vitesseY = 0;  // milieu de la semelle, en pixels
    int cible = 1, sens = 1, attente = 0, passages = 0, sauts = 0;
    bool appui = false, mouille = false;
    const char* etat() const;
};

class Personnages {
public:
    void charger(const SbxScene& scene);
    void avancer(const SbxMoteur& moteur, void* monde, int pas = 1);
    const std::vector<Personnage>& liste() const { return acteurs_; }
    unsigned pas() const { return pas_; }

private:
    int largeur_ = 0, hauteur_ = 0;
    unsigned pas_ = 0;
    std::vector<Personnage> acteurs_;
    std::vector<SbxContactEau> contacts_;
    std::vector<uint8_t> lecture_;  // repli pour un moteur sans inspection locale
};

} // namespace sbx
