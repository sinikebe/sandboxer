# Moteurs livrés dans l'application : une bibliothèque de engines/ par modèle
# physique (issue #72), ses variantes sont des réglages (issue #33). Retirer un
# moteur = retirer sa ligne. Le premier est celui qu'ouvre l'application.
# Chaque nom désigne la cible sandboxer::<nom>, l'en-tête <sandboxer/<nom>.h>
# et la fonction sbx_<nom>_engine().
set(SBX_MOTEURS
    principal
    margolus
    pixels
    lbm
    mpm
    liquidfun
    cfd_dem
    gic
    lgca
    pipes
    grid
    pbf
)
