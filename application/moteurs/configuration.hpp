// Configuration : un moteur et une valeur pour chacun de ses réglages (issue #33).
//
// Écriture d'une configuration (ligne de commande, rapports) :
//   claude-pression                       un préréglage (les anciens identifiants de moteurs)
//   margolus                              le préréglage par défaut du moteur
//   margolus:etat=oui+niveau=flux         le préréglage par défaut, avec ces réglages changés
#pragma once
#include "sbx_moteur.h"

#include <string>
#include <vector>

namespace sbx {

struct Configuration {
    const SbxMoteur* moteur = nullptr;
    std::vector<int> valeurs;  // un indice de valeur par réglage du moteur

    int prereglage() const;            // indice du préréglage égal à cette configuration, ou -1
    std::string id() const;            // identifiant du préréglage, sinon « moteur:reglage=valeur+... »
    std::string reglages() const;      // « margolus etat=non tuiles=non surface=oui niveau=aucun »
    std::string nom() const;           // libellé affiché (majuscules, police bitmap)
    void* creer(const SbxScene& scene) const { return moteur->creer(&scene, valeurs.empty() ? nullptr : valeurs.data()); }
    bool operator==(const Configuration& o) const { return moteur == o.moteur && valeurs == o.valeurs; }
};

Configuration configurationDuPrereglage(const SbxMoteur& moteur, int prereglage);
// Lit une configuration. En cas d'échec, renvoie faux et décrit l'erreur.
bool lireConfiguration(const std::string& texte, Configuration& sortie, std::string* erreur = nullptr);
// Tous les préréglages de tous les moteurs, dans l'ordre historique des rapports.
std::vector<Configuration> prereglages();
// Toutes les combinaisons de réglages de tous les moteurs (matrice complète).
std::vector<Configuration> matrice();
std::vector<Configuration> matrice(int moteurs); // les `moteurs` premiers du registre
// Ce que le banc mesure sans sélection : le moteur par défaut, premier du
// registre, comparé à lui-même. Les autres se mesurent en les nommant.
std::vector<Configuration> matriceBanc();

} // namespace sbx
