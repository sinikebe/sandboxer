// Scènes communes : chaque scène produit un contrat de scène (SbxScene) que
// tous les moteurs chargent. Il n'y a pas de scène propre à un moteur.
#pragma once
#include "sbx_moteur.h"

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace sbx {

struct ClimatInitial {
    std::vector<std::uint8_t> retenue;
    std::vector<std::uint16_t> vapeur;
    sbx_cycle_setup conditions{};
};

struct Scene {
    int largeur = 0, hauteur = 0;
    std::uint32_t graine = 1;
    std::vector<std::uint8_t> materiaux;
    std::vector<std::int16_t> temperature;
    std::vector<std::uint8_t> humidite;
    std::vector<SbxParcours> parcours;
    std::shared_ptr<const ClimatInitial> climat;
    SbxScene contrat(unsigned interactions = 0) const {
        return {largeur, hauteur, materiaux.data(), temperature.data(), humidite.data(), graine,
                parcours.data(), int(parcours.size()), interactions, climat ? &climat->conditions : nullptr};
    }
    unsigned materiauxPresents() const;
};

struct DefinitionScene {
    const char* id;      // "besoin", "chute"...
    const char* bouton;  // libellé du bouton (majuscules)
    void (*remplir)(Scene&);
    const DefinitionScene* temoin = nullptr;  // même décor sans personnages, réservé au banc
    void (*initialiserEtat)(Scene&) = nullptr;
    unsigned interactionsVisuelles = 0;
};

// La première scène du catalogue est celle qu'utilisent par défaut la coquille et le banc.
const std::vector<DefinitionScene>& scenes();
const std::vector<DefinitionScene>& scenesJouables();
const std::vector<DefinitionScene>& scenesClimat();
const DefinitionScene* trouverScene(const std::string& id);
const DefinitionScene* trouverSceneBanc(const std::string& id);
Scene construireScene(const DefinitionScene& def, int largeur, int hauteur, std::uint32_t graine = 1);

// Matériaux d'une scène qu'un moteur ne sait pas représenter (bits SBX_BIT).
unsigned incompatibilites(const Scene& scene, const SbxMoteur& moteur);
std::string decrireIncompatibilites(const SbxMoteur& moteur, unsigned manquants);

// Empreinte FNV-1a d'une grille de matériaux : identique pour tous les moteurs.
std::uint32_t empreinte(const std::uint8_t* materiaux, std::size_t n);

// Température et humidité de la grille, ou zéro si aucun pixel ne porte d’état.
std::uint32_t empreinteEtat(const SbxMoteur& moteur, void* monde, int largeur, int hauteur);

} // namespace sbx
