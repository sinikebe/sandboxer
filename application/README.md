# Application de test Sandboxer

Une seule application par plateforme qui contient tous les moteurs du simulateur, avec les mêmes scènes, le même pinceau et le même banc de mesure. Suivi : issue [#7](https://github.com/sinikebe/sandboxer/issues/7). Conception : [conception/application-de-test.md](../conception/application-de-test.md).

## Moteurs

| Identifiant | Moteur | Source |
|---|---|---|
| `cpp-pixels` | C++ pixels (« Sable et eau ») | `implementations/cpp-sdl2` |
| `cpp-margolus-etat` | C++ Margolus avec état local et tuiles | `implementations/margolus-etat` |
| `cpp-vases` | C++ vases communicants | `implementations/vases-communicants` |
| `claude-margolus` | Claude Margolus (version CPU) | `prototypes/claude` |
| `claude-pression` | Claude Margolus + passe de pression | `prototypes/claude-pression` |
| `claude-lbm` | Claude LBM à surface libre, sable en pixels | `prototypes/claude-lbm` |

Chaque moteur se branche par l’interface C [`moteurs/sbx_moteur.h`](moteurs/sbx_moteur.h). La liste des moteurs livrés est dans [`moteurs.cmake`](moteurs.cmake) : retirer un moteur revient à retirer sa ligne.

## Scènes communes

Toutes les scènes sont communes à tous les moteurs ([`moteurs/scenes.cpp`](moteurs/scenes.cpp)) : besoin, chute de sable, nuage dense, barrage, U ouvert, U fermé. Une scène fixe les dimensions, le matériau et l’état initial de chaque pixel et la graine. Si un moteur ne sait pas représenter un matériau de la scène, l’application l’affiche (exemple : Claude LBM remplace la roche par de l’air).

## Utilisation

- Boutons du haut : pause, un pas, vitesse, matériau du pinceau, taille de la grille, mesure.
- Deuxième rangée : moteur. Troisième rangée : scène, et le mode propre au moteur s’il en a un.
- Clic ou glisser dans la vue : déposer le matériau dans l’air. Molette : zoom. Touches : espace, N, R, M, 0, 1, 2.
- Le bas de la fenêtre montre le pixel survolé (matériau, température, humidité) et la version : branche, numéro de build, commit.
- « À propos » affiche la version et le commit (lien vers GitHub), un lien vers la note de mise à jour de la release, et l’historique des commits avec la note de chacun (clic pour la déplier). L’historique est intégré au binaire et se lit hors ligne.
- « Mesurer » lance le banc sur toutes les combinaisons moteur × scène du banc et copie le rapport dans le presse-papiers.

Ligne de commande : `sandboxer [--moteur id] [--scene id] [--taille 960X540] [--fils N] [--version] [--smoke-test]`.

## Banc de mesure

`sandboxer-banc` mesure chaque moteur sans fenêtre : par défaut 960 × 540, graine 1, scènes `chute` et `nuage`, 200 pas d’échauffement puis 1 000 pas mesurés un par un hors rendu. Il donne la médiane, le 95e percentile et la moyenne du temps par pas, et l’empreinte de la grille à la fin, identique pour tous les moteurs.

```sh
sandboxer-banc [--largeur 960] [--hauteur 540] [--echauffement 200] [--mesures 1000] \
               [--scenes chute,nuage] [--moteurs claude-margolus,cpp-vases] [--fils N] [--graine 1]
```

## Compiler

Linux (paquet `libsdl2-dev`) :

```sh
cmake -S application -B application/build && cmake --build application/build -j
```

Windows depuis Linux (paquet `mingw-w64` et SDK SDL2 MinGW) :

```sh
cmake -S application -B application/build-windows -DCMAKE_TOOLCHAIN_FILE=application/cmake/mingw-w64.cmake \
      -DSBX_SDL2_MINGW=<SDL2>/x86_64-w64-mingw32 -DSDL2_DIR=<SDL2>/x86_64-w64-mingw32/lib/cmake/SDL2 -DSBX_SDL_STATIQUE=ON
cmake --build application/build-windows -j
```

Web (emsdk) : `emcmake cmake -S application -B application/build-web && cmake --build application/build-web -j`.

La version affichée vient des options CMake `SBX_BUILD`, `SBX_BRANCHE` et `SBX_COMMIT`, fournies par l’intégration continue ; en local, la branche et le commit sont lus dans git et le build vaut `local`.
