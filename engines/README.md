# Moteurs de Sandboxer

Chaque moteur de simulation est une bibliothèque à part : un jeu choisit le sien et n’embarque que celui-là. Conception : issue [#72](https://github.com/sinikebe/sandboxer/issues/72).

| Bibliothèque | En-tête | Fonction | Modèle |
|---|---|---|---|
| `sandboxer::principal` | `<sandboxer/principal.h>` | `sbx_principal_engine()` | moteur par défaut : blocs 2 × 2, état local, tuiles, mise à niveau par flux |
| `sandboxer::margolus` | `<sandboxer/margolus.h>` | `sbx_margolus_engine()` | blocs de Margolus, réglages état / tuiles / surface / niveau |
| `sandboxer::pixels` | `<sandboxer/pixels.h>` | `sbx_pixels_engine()` | solveur par pixels |
| `sandboxer::lbm` | `<sandboxer/lbm.h>` | `sbx_lbm_engine()` | Lattice Boltzmann à surface libre |
| `sandboxer::mpm` | `<sandboxer/mpm.h>` | `sbx_mpm_engine()` | points matériels biphasiques |
| `sandboxer::liquidfun` | `<sandboxer/liquidfun.h>` | `sbx_liquidfun_engine()` | particules LiquidFun et grains rigides |
| `sandboxer::cfd_dem` | `<sandboxer/cfd_dem.h>` | `sbx_cfd_dem_engine()` | fluide sur grille et grains rigides |
| `sandboxer::gic` | `<sandboxer/gic.h>` | `sbx_gic_engine()` | Granule-in-Cell |
| `sandboxer::lgca` | `<sandboxer/lgca.h>` | `sbx_lgca_engine()` | gaz sur réseau thermique |
| `sandboxer::pipes` | `<sandboxer/pipes.h>` | `sbx_pipes_engine()` | eau peu profonde, vue de dessus (identifiant `tuyaux`) |
| `sandboxer::grid` | `<sandboxer/grid.h>` | `sbx_grid_engine()` | fluide incompressible sur grille (identifiant `grille`) |
| `sandboxer::pbf` | `<sandboxer/pbf.h>` | `sbx_pbf_engine()` | eau en particules Position Based Fluids |

## Le contrat

Tous les moteurs exposent le même contrat C, en anglais : [`include/sandboxer/sandboxer.h`](include/sandboxer/sandboxer.h). La fonction du moteur rend une table `sbx_engine` : créer un monde à partir d’une scène, l’avancer, déposer de la matière, relire les matériaux, placer les corps du jeu. Les fonctions facultatives valent `NULL` quand le moteur ne les a pas. [`examples/minimal.c`](examples/minimal.c) montre l’usage complet en une page.

```c
#include <sandboxer/principal.h>

const sbx_engine *engine = sbx_principal_engine();
sbx_scene scene = { width, height, materials, NULL, NULL, 1, SBX_SAND_ABSORPTION };
sbx_world *world = engine->world_create(&scene, NULL);
engine->step(world, 1);
engine->read_materials(world, pixels);
engine->world_destroy(world);
```

- Comparer `abi_version` à `SBX_ABI_VERSION` avant tout appel.
- `rules_version` versionne les règles physiques de chaque moteur, y compris les interactions facultatives. Une modification d’une règle facultative peut conserver les empreintes du témoin. Sur le principal, le build 147 a livré le mouillage (version 2), le 148 le transport de l’eau retenue (version 3) et le 150 les appuis (version 4). CFD-DEM, Granule-in-Cell, LGCA, LiquidFun et MPM intégraient déjà ce transport dans leur dynamique native. Ces moteurs archivés ont atteint la version 3 avec les appuis.

Pour rejouer un monde, enregistrer l’identifiant du moteur, sa `rules_version`, ses réglages et le masque `sbx_scene.interactions`, avec la scène initiale, la graine et les commandes de l’hôte à chaque pas. Pour comparer deux relevés de l’application, identifier aussi le build de la scène et des personnages. Par exemple, la forme des semelles du build 150 change les matériaux déplacés sur Confluence en 144 × 81, même en mode témoin. Les builds distribués avant la borne de pression acceptaient aussi des charges positives supérieures à 1 024. Pour reproduire un ancien enregistrement contenant une telle charge, conserver le build exact du SDK. La branche [archive](https://github.com/sinikebe/sandboxer/tree/archive) contient celui du build 150.

`sbx_scene.interactions` combine les bits connus avec `|` à la création du monde. Zéro sélectionne le témoin. L’ABI 4 ignore les bits inconnus. Les quatre fonctions de bilan (`water_storage`, `wetting_energy`, `sand_load_energy` et `retained_transport_energy`) valent `NULL` si le moteur ne fournit pas la mesure. Un appel renvoie 1 dès que la mesure est disponible, y compris pour un résultat nul. Un retour 0 signale un échec, par exemple si le monde ou la sortie vaut `NULL`. Lire la sortie uniquement après un succès.

`water_storage` donne les quantités d’eau libre et retenue dans une même unité propre au moteur. Leur somme égale `water_mass(world) * units_per_water_mass` pour les moteurs qui exposent la masse. Principal et Margolus utilisent 64 unités par pixel d’eau plein aussi bien pour `water_mass` que pour `water_storage`, même en mode témoin. Le multiplicateur vaut donc 1. PBF utilise 256 unités de stockage par pixel d’eau. Quand l’absorption est désactivée, toute l’eau est libre, la saturation et les bilans du mouillage et du transport d’eau retenue valent zéro. `read_sand_saturation` remplit une image de `width * height` octets. La valeur 255 correspond à un grain saturé et `inspect` expose la même valeur dans `sand_saturation`.

`wetting_energy` donne les variations cumulées de pesanteur, de mouvement, d’énergie de surface et de chaleur dues au mouillage depuis la création du monde. Les quatre valeurs utilisent une même unité propre au moteur. La diminution de l’énergie de surface fournit le travail capillaire. Dans un système fermé, la somme des quatre variations est nulle à la précision du solveur. Pour la période où l’eau se déplace déjà avec le sable, les moteurs qui portent cette eau séparément fournissent aussi `retained_transport_energy`. Il indique les variations de pesanteur, d’énergie cinétique et de chaleur ainsi que le travail reçu du squelette granulaire et de l’extérieur. Dans Tuyaux, un glissement du lit change aussi la hauteur de l’eau libre qui le recouvre. Le bilan de transport inclut ce déplacement et le travail fourni par le sable. Les moteurs qui incorporent l’eau retenue directement dans la masse de leurs particules traitent sa dynamique dans le solveur natif.

Avec `SBX_SAND_FOOTPRINTS`, le jeu transmet la charge de chaque semelle par `apply_sand_loads` avant le pas. Un segment couvre les pixels de support de `x0` inclus à `x1` exclu sur la ligne `y`. En coupe, il se situe sous les pieds. En vue de dessus, la pression agit dans la profondeur des colonnes. Une pression de 1 représente le poids par pixel d’une colonne de sable sec de la hauteur du monde. Le jeu répartit le poids sur les points d’appui et inclut l’impulsion d’une réception dans la charge du pas.

La pression doit être finie, strictement positive et inférieure ou égale à `SBX_MAX_SAND_LOAD_PRESSURE` (1 024). Ce plafond admet un choc valant mille fois le poids d’une colonne. Dans le moteur principal, le travail d’un appui sur un pixel vaut au plus `1024 × hauteur × 512` unités pour un déplacement d’une ligne. Même à la hauteur maximale d’un entier signé 32 bits, ce terme reste inférieur à 2⁵⁰, où un `double` distingue encore deux unités consécutives. Le moteur ignore chaque segment hors plage avant de modifier le terrain. Les autres segments du lot restent traités. Le résultat compte les segments soutenus par du sable. `sand_load_energy` donne le travail reçu par le terrain et sa répartition entre les formes d’énergie. Un appui immobile sur un sol durci peut soutenir le poids avec un travail nul. Quand les empreintes sont désactivées, le nombre d’appuis acceptés et les six valeurs du bilan restent à zéro.

## Construire

```sh
cmake -S engines -B build && cmake --build build -j     # toutes les bibliothèques + un exemple par moteur
ctest --test-dir build                                  # chaque exemple n'est lié qu'à son moteur
cmake --install build --prefix <dossier>                # en-têtes, bibliothèques, paquet CMake
```

Dans un projet CMake : `add_subdirectory(engines)` ou, après installation, `find_package(sandboxer)`, puis `target_link_libraries(mon_jeu PRIVATE sandboxer::principal)`.

Le projet hôte peut être en C seul, en C++ seul ou dans les deux langages. Les archives statiques sont compilées en code indépendant de la position : elles se lient aussi dans un module partagé, par exemple une extension Godot. Le compilateur du jeu peut différer de celui du paquet (Clang avec un paquet construit par GCC) : le paquet lie par son nom la bibliothèque OpenMP avec laquelle il a été construit. Le Box2D de LiquidFun embarqué par `liquidfun`, `cfd_dem` et `gic` porte le préfixe `sbx_` sur tous ses noms (`third_party/liquidfun/sbx_prefix.h`, généré par `prefix.py`) : un jeu peut lier son propre Box2D dans le même programme. `engines/tests/sdk.sh` vérifie ces cas contre un paquet installé.

Options : `SBX_OPENMP` (fils de calcul, activé), `SBX_SHARED` (bibliothèques partagées au lieu de statiques), `SBX_EXAMPLES`.

## Organisation

| Dossier | Contenu |
|---|---|
| `include/sandboxer/` | le contrat public, seul visible d’un jeu |
| `common/` | code partagé : volumes des corps, sillage, fils, blocs 2 × 2 (`blocks/`), traduction vers le contrat (`contract.hpp`) |
| `multiphase/` | socle des moteurs à grains et à particules (mpm, liquidfun, cfd_dem, gic, lgca) |
| `gpu/` | socle GPU facultatif des moteurs `pipes`, `grid` et `pbf` ; sans carte ni pilote, ils calculent sur le processeur |
| `third_party/liquidfun/` | LiquidFun 1.1.0 (licence zlib), lié par `liquidfun`, `cfd_dem` et `gic` |
| un dossier par moteur | son code |

Le code interne des moteurs garde ses noms français (`common/sbx_interne.h`) ; `SBX_EXPORT_ENGINE` le traduit vers le contrat public à la fin de chaque moteur. Les identifiants des moteurs, des réglages et des préréglages (`tuyaux`, `niveau=flux`, `cpp-flux-tuile`…) sont inchangés : ils figurent dans les rapports, les empreintes et les réglages enregistrés.

## Limites connues

- Le nombre de fils est commun au processus (`sbx_set_thread_count`), pas encore propre à chaque monde. En bibliothèques partagées, chaque moteur exporte ces deux fonctions ; le réglage est commun tant que les moteurs partagent la même bibliothèque OpenMP (sous Windows, ne pas la lier en statique dans chaque DLL si le jeu charge plusieurs moteurs).
- Le socle GPU crée son propre contexte OpenGL ; il ne sait pas encore recevoir celui du jeu.
- Lire la grille recopie l’image (`read_materials`) ; pas encore de vue sans copie ni de liste des zones modifiées.
- Pas encore de sauvegarde d’un monde, ni de table de matériaux par propriétés.
- Pas encore de liaison Godot ni de construction MSVC.

## Licence

Sandboxer est sous licence MIT ([`LICENSE`](../LICENSE)). LiquidFun, embarqué dans `third_party/liquidfun/` et lié seulement par `liquidfun`, `cfd_dem` et `gic`, garde sa propre licence (zlib, [`third_party/liquidfun/LICENSE.txt`](third_party/liquidfun/LICENSE.txt)) : un jeu qui lie l’un de ces trois moteurs la joint à ses mentions.
