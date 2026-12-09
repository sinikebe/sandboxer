// Seule fonction publique de la bibliothèque : la table interne du moteur,
// traduite vers le contrat public (sandboxer/sandboxer.h). Dans un fichier à
// part pour que le code du moteur soit compilé exactement comme avant.
#include "contract.hpp"
extern "C" const SbxMoteur sbx_moteur_margolus;
SBX_EXPORT_ENGINE(margolus, sbx_moteur_margolus, 2)
