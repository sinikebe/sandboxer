/* Les moteurs vus par l'application de test.
 *
 * Chaque moteur est une bibliothèque de engines/ (issue #72), que
 * l'application n'utilise que par le contrat public
 * engines/include/sandboxer/sandboxer.h. adaptateur.hpp présente chaque
 * moteur sous la forme d'une table `SbxMoteur` (noms français de
 * engines/common/sbx_interne.h), que la coquille, le banc et les essais
 * connaissent depuis toujours. La liste des moteurs livrés est dans
 * application/moteurs.cmake. */
#ifndef SBX_MOTEUR_H
#define SBX_MOTEUR_H
#include "sbx_interne.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Registre généré par CMake à partir de moteurs.cmake */
extern const SbxMoteur *const sbx_moteurs[];
extern const int sbx_nb_moteurs;

#ifdef __cplusplus
}
#endif
#endif
