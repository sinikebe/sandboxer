# Moteurs livrés dans l'application. Retirer un moteur = retirer sa ligne.
# Format : <identifiant C du symbole sbx_moteur_<id>> <fichier source>
set(SBX_MOTEURS
    cpp_pixels          moteurs/cpp_pixels.cpp
    cpp_margolus_etat   moteurs/cpp_margolus_etat.cpp
    cpp_vases           moteurs/cpp_vases.cpp
    cpp_flux_tuile      moteurs/cpp_flux_tuile.cpp
    claude_margolus     moteurs/claude_margolus.c
    claude_pression     moteurs/claude_pression.c
    claude_lbm          moteurs/claude_lbm.c
)
