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

- `abi_version` : version du contrat ; à comparer avec `SBX_ABI_VERSION` avant tout usage.
- `rules_version` : version de la règle physique du moteur. Elle doit augmenter dès que les empreintes du moteur changent (`application/essais/empreintes-reference.tsv`) : les mondes et les rejeux ne sont comparables que pour la même valeur.

Le champ `sbx_scene.interactions` sélectionne les règles à la création du monde. La valeur zéro sert de témoin. Avec `SBX_SAND_ABSORPTION`, `water_storage` donne les quantités d’eau libre et retenue dans une même unité propre au moteur. Leur somme égale `water_mass(world) * units_per_water_mass` pour les moteurs qui exposent la masse. PBF utilise ainsi 256 unités de stockage par pixel d’eau. `read_sand_saturation` remplit une image de `width * height` octets. La valeur 255 correspond à un grain saturé et `inspect` expose la même valeur dans `sand_saturation`.

`wetting_energy` donne les variations cumulées de pesanteur, de mouvement, d’énergie de surface et de chaleur dues au mouillage depuis la création du monde. Les quatre valeurs utilisent une même unité propre au moteur. La diminution de l’énergie de surface fournit le travail capillaire. Dans un système fermé, la somme des quatre variations est nulle à la précision du solveur. Pour la période où l’eau se déplace déjà avec le sable, les moteurs qui portent cette eau séparément fournissent aussi `retained_transport_energy`. Il indique les variations de pesanteur, d’énergie cinétique et de chaleur ainsi que le travail reçu du squelette granulaire et de l’extérieur. Dans Tuyaux, un glissement du lit change aussi la hauteur de l’eau libre qui le recouvre. Le bilan de transport inclut ce déplacement et le travail fourni par le sable. Les moteurs qui incorporent l’eau retenue directement dans la masse de leurs particules traitent sa dynamique dans le solveur natif.

Avec `SBX_SAND_FOOTPRINTS`, le jeu transmet la charge de chaque semelle par `apply_sand_loads` avant le pas. Un segment couvre les pixels de support de `x0` inclus à `x1` exclu sur la ligne `y`. En coupe, il se situe sous les pieds. En vue de dessus, la pression agit dans la profondeur des colonnes. Une pression de 1 représente le poids par pixel d’une colonne de sable sec de la hauteur du monde. Le jeu répartit le poids sur les points d’appui et inclut l’impulsion d’une réception dans la charge du pas. Le moteur renvoie le nombre de segments soutenus par le sable. `sand_load_energy` donne le travail reçu par le terrain et sa répartition entre les formes d’énergie. Un appui immobile sur un sol durci peut soutenir le poids avec un travail nul.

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
