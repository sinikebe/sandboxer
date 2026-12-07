# Moteurs livrés dans l'application : un moteur par modèle physique, ses
# variantes sont des réglages (issue #33). Retirer un moteur = retirer sa ligne.
# Format : <identifiant C du symbole sbx_moteur_<id>> <fichier source>
set(SBX_MOTEURS
    principal   moteurs/principal.cpp
    margolus    moteurs/margolus.cpp
    pixels      moteurs/pixels.cpp
    lbm         moteurs/lbm.c
    mpm         moteurs/mpm.cpp
    lf          moteurs/lf.cpp
    cfd_dem     moteurs/cfd_dem.cpp
    gic         moteurs/gic.cpp
    lgca        moteurs/lgca.cpp
    tuyaux      moteurs/tuyaux.cpp
    grille      moteurs/grille.cpp
    pbf         moteurs/pbf.cpp
)
