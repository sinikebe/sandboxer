// The engine's public getter: the internal table translated to the public
// contract (sandboxer/sandboxer.h). Kept in its own file like the other
// engines, so the engine code is compiled independently of the export.
#include "contract.hpp"
extern "C" const SbxMoteur sbx_moteur_multi_echelle;
// A scene without temperatures starts at the engine's default (20 degrees),
// not at the zeros the common export would supply.
SBX_EXPORT_ENGINE_ABSENT_STATE(multiscale, sbx_moteur_multi_echelle, 3)
