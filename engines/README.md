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
| `sandboxer::multiscale` | `<sandboxer/multiscale.h>` | `sbx_multiscale_engine()` | monde à plusieurs niveaux de détail pour les grandes cartes (identifiant `multi-echelle`) |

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
- `rules_version` versionne les règles physiques de chaque moteur, y compris les interactions facultatives. Une modification d’une règle facultative peut conserver les empreintes du témoin. Sur le principal, le build 147 a livré le mouillage (version 2), le 148 le transport de l’eau retenue (version 3), le 150 les appuis (version 4) et le cycle de l’eau porte les règles à la version 5. CFD-DEM, Granule-in-Cell, LGCA, LiquidFun et MPM intégraient déjà ce transport dans leur dynamique native. Ces moteurs archivés ont atteint la version 3 avec les appuis.

Pour rejouer un monde, enregistrer l’identifiant du moteur, sa `rules_version`, ses réglages et le masque `sbx_scene.interactions`, avec la scène initiale, la graine et les commandes de l’hôte à chaque pas. Pour comparer deux relevés de l’application, identifier aussi le build de la scène et des personnages. Par exemple, la forme des semelles du build 150 change les matériaux déplacés sur Confluence en 144 × 81, même en mode témoin. Les builds distribués avant la borne de pression acceptaient aussi des charges positives supérieures à 1 024. Pour reproduire un ancien enregistrement contenant une telle charge, conserver le build exact du SDK. La branche [archive](https://github.com/sinikebe/sandboxer/tree/archive) contient celui du build 150.

`sbx_scene.interactions` combine les bits connus avec `|` à la création du monde. Zéro sélectionne le témoin. L’ABI 5 ignore les bits inconnus. Les quatre fonctions de bilan (`water_storage`, `wetting_energy`, `sand_load_energy` et `retained_transport_energy`) valent `NULL` si le moteur ne fournit pas la mesure. Un appel renvoie 1 dès que la mesure est disponible, y compris pour un résultat nul. Un retour 0 signale un échec, par exemple si le monde ou la sortie vaut `NULL`. Lire la sortie uniquement après un succès.

`water_storage` donne les quantités d’eau libre et retenue dans une même unité propre au moteur. Quand le cycle est actif, ajouter la vapeur et le condensat en suspension pour obtenir le stock total. Sans cycle, leur somme égale `water_mass(world) * units_per_water_mass` pour les moteurs qui exposent la masse. Principal et Margolus utilisent 64 unités par pixel d’eau plein aussi bien pour `water_mass` que pour `water_storage`, même en mode témoin. Le multiplicateur vaut donc 1. PBF utilise 256 unités de stockage par pixel d’eau. Quand l’absorption et le cycle sont désactivés, toute l’eau est libre, la saturation et les bilans du mouillage et du transport d’eau retenue valent zéro. `read_sand_saturation` remplit une image de `width * height` octets. La valeur 255 correspond à un grain saturé et `inspect` expose la même valeur dans `sand_saturation`.

`wetting_energy` donne les variations cumulées de pesanteur, de mouvement, d’énergie de surface et de chaleur dues au mouillage depuis la création du monde. Les quatre valeurs utilisent une même unité propre au moteur. La diminution de l’énergie de surface fournit le travail capillaire. Dans un système fermé, la somme des quatre variations est nulle à la précision du solveur. Pour la période où l’eau se déplace déjà avec le sable, les moteurs qui portent cette eau séparément fournissent aussi `retained_transport_energy`. Il indique les variations de pesanteur, d’énergie cinétique et de chaleur ainsi que le travail reçu du squelette granulaire et de l’extérieur. Dans Tuyaux, un glissement du lit change aussi la hauteur de l’eau libre qui le recouvre. Le bilan de transport inclut ce déplacement et le travail fourni par le sable. Les moteurs qui incorporent l’eau retenue directement dans la masse de leurs particules traitent sa dynamique dans le solveur natif.

Avec `SBX_SAND_FOOTPRINTS`, le jeu transmet la charge de chaque semelle par `apply_sand_loads` avant le pas. Un segment couvre les pixels de support de `x0` inclus à `x1` exclu sur la ligne `y`. En coupe, il se situe sous les pieds. En vue de dessus, la pression agit dans la profondeur des colonnes. Une pression de 1 représente le poids par pixel d’une colonne de sable sec de la hauteur du monde. Le jeu répartit le poids sur les points d’appui et inclut l’impulsion d’une réception dans la charge du pas.

La pression doit être finie, strictement positive et inférieure ou égale à `SBX_MAX_SAND_LOAD_PRESSURE` (1 024). Ce plafond admet un choc valant mille fois le poids d’une colonne. Dans le moteur principal, le travail d’un appui sur un pixel vaut au plus `1024 × hauteur × 512` unités pour un déplacement d’une ligne. Même à la hauteur maximale d’un entier signé 32 bits, ce terme reste inférieur à 2⁵⁰, où un `double` distingue encore deux unités consécutives. Le moteur ignore chaque segment hors plage avant de modifier le terrain. Les autres segments du lot restent traités. Le résultat compte les segments soutenus par du sable. `sand_load_energy` donne le travail reçu par le terrain et sa répartition entre les formes d’énergie. Un appui immobile sur un sol durci peut soutenir le poids avec un travail nul. Quand les empreintes sont désactivées, le nombre d’appuis acceptés et les six valeurs du bilan restent à zéro.

## Cycle de l’eau du principal

Combiner `SBX_WATER_CYCLE` avec les autres bits dans `sbx_scene.interactions`. L’initialisation facultative `sbx_scene.cycle` fournit l’eau des pores, la vapeur et le condensat par pixel. Les tableaux peuvent être libérés dès le retour de `world_create`. Un pixel plein d’eau vaut 64 quanta, un grain de sable en retient jusqu’à 16. L’air démarre avec 64 quanta d’air sec par pixel accessible. Sans tableau de vapeur, l’humidité fournie (0 à 255) et la température locale déterminent sa masse initiale. Un grain déjà humide peut sécher avec le seul réglage Cycle. L’absorption active le remplissage de ses pores. Une face humide échange avec l’air toutes les deux visites au-dessus de la demi-saturation. À la moitié de la capacité ou en dessous, elle libère au plus un quantum en quatre visites. Le délai passe à huit visites au quart de la capacité, puis à seize pour le dernier quantum. L’humidité locale et la chaleur disponible peuvent encore ralentir le transfert.

Le modèle résout un volume d’air par pixel. La vapeur diffuse entre pixels d’air voisins et accompagne les déplacements du gaz. Les échanges de phase, de chaleur et la chute sont échelonnés sur quatre pas. À 0, 10, 20, 30 et 40 °C, un pixel d’air à saturation contient respectivement 5, 9, 16, 28 et 48 quanta de vapeur. Un groupe de moins de quatre quanta de condensat reste en suspension ou se réévapore. À partir de quatre, il peut tomber. Les films déposés sur les surfaces comptent dans l’eau libre avant même de remplir un pixel. Ce premier réglage représente la diffusion et la chute à deux dimensions. La roche conduit la chaleur. Les corps de l’hôte sont adiabatiques. Une bulle isolée peut remonter en échangeant sa place avec l’eau située au-dessus. Sous un grain ou un corps qui avance, elle peut repousser l’eau voisine vers une surface libre du même bassin. Un déplacement qui écraserait la dernière poche de gaz fermée peut être refusé. La vitesse d’évaporation, le seuil de pluie et la chaleur latente sont exprimés dans les unités du moteur.

`water_cycle_cell` donne la température en dixièmes de °C, l’humidité relative en pourcentage et les stocks locaux. `read_cycle_layers` fournit une image du condensat en suspension et une image du liquide libre ou déposé, avec un octet par pixel pour chaque sortie demandée. `water_cycle_budget` donne les quatre stocks d’eau, l’air sec et les transferts cumulés. La vaporisation consomme 480 unités d’énergie par quantum. L’énergie de mouillage d’un grain vaut (16 − eau retenue)². La chute met en jeu 4 unités de pesanteur par quantum d’eau et par ligne. Le bilan additionne thermique, latent, surface, pesanteur et cinétique. Sa variation égale la chaleur imposée, le travail reçu par le sous-système et l’énergie nette des frontières. La pesanteur et la cinétique de ce bilan portent sur l’eau. La chaleur sensible comprend celle des grains secs, de la roche et du gaz. Le compteur d’apport extérieur inclut le travail reçu du squelette porteur ou de l’hôte, la chaleur de frottement des appuis transmise au cycle et l’énergie apportée par la matière du pinceau. `sand_load_energy` donne le travail total du pied sur le terrain, y compris les variations mécaniques du sable sec. Par exemple, pour 1 536 unités de travail réparties entre 512 d’élévation du sable sec et 1 024 de chaleur, le bilan du cycle reçoit les 1 024 unités de chaleur. La tolérance de conservation est nulle en unités entières.

La frontière est fermée par défaut. `open_top` expose les pixels d’air du haut à la température et à l’humidité du réservoir extérieur. Un corps ou le pinceau qui occupe la dernière case d’une poche ouverte sur ce bord peut en expulser le gaz. Les entrées et sorties d’eau, d’air sec et d’énergie sont suivies séparément. `water_cycle_add_heat` applique une quantité signée de chaleur à un pixel. Pour mesurer un intervalle, soustraire les compteurs relevés aux deux extrémités. [Spécification et critères physiques](https://github.com/sinikebe/sandboxer/issues/77)

## Moteur multi-échelle

`sandboxer::multiscale` vise les grandes cartes : le coût et la mémoire suivent ce qui est regardé et ce qui bouge, pas la surface de la carte. Conception, limites et étapes suivantes : issue [#79](https://github.com/sinikebe/sandboxer/issues/79).

Le monde est découpé en régions de 64 × 64 pixels. Le jeu donne des rectangles d’intérêt (caméra, joueurs) avec `sbx_multiscale_set_focus`. Une région de la zone d’intérêt est simulée pixel par pixel avec la règle de blocs du principal, et s’endort après 96 pas sans mouvement vertical. Hors de la zone, une région au repos est gelée (pixels exacts compressés, aucun coût par pas), une région d’un seul matériau n’occupe rien, et une région où la matière bouge est simulée en mailles de 8 × 8 pixels qui portent une quantité de sable et d’eau, mises à jour tous les 8 pas. Chaque changement de niveau conserve exactement le nombre de pixels de chaque matériau. Le retour d’une région gelée rend ses pixels à l’identique ; le retour d’une région en mailles remplit chaque maille par le bas. Une région où une paroi plus fine qu’une maille coupe une maille en deux ne passe jamais en mailles, qui ne distingueraient pas ses deux côtés : elle est simulée en pixels tant que la matière y bouge.

```c
#include <sandboxer/multiscale.h>

sbx_focus camera = { x, y, 1920, 1080 };
sbx_world *world = sbx_multiscale_world_create(width, height, seed, my_source, my_data, &camera, 1, NULL);
const sbx_engine *engine = sbx_multiscale_engine();
camera.x += 8;
sbx_multiscale_set_focus(world, &camera, 1);
engine->step(world, 1);
sbx_multiscale_read_region(world, camera.x, camera.y, 1920, 1080, pixels);
```

- `sbx_multiscale_world_create` construit le monde sans tableau de la surface de la carte : `my_source` fournit les matériaux région par région. Le chargement garde deux rangées de régions en pixels à la fois, soit 128 octets par pixel de largeur. Le réglage `focus` y vaut toujours `hote`. `world_create` du contrat commun reste disponible ; la zone d’intérêt est alors le monde entier.
- La zone d’intérêt change au prochain tour des niveaux, tous les 8 pas. Une région devient fine à moins d’une région d’un rectangle et cesse de l’être à plus de deux.
- `read_materials` lit tout le monde, `sbx_multiscale_read_region` un rectangle. `read_shades` distingue les niveaux : 255 pour une région fine, 205 pour une région gelée ou uniforme, 170 pour une région en mailles.
- `water_mass` et `sand_mass` comptent des pixels et sont exacts à tous les niveaux. `sbx_multiscale_statistics` donne le nombre de régions par niveau et la mémoire.
- Réglages : `focus` (`tout`, `centre`, `aucun`, `hote`), `sommeil` et `niveau`. Avec le sommeil et la mise à niveau coupés et la zone d’intérêt sur tout le monde, la grille est celle d’une grille dense de la même règle ; ce mode de vérification parcourt toutes les régions à chaque pas, son coût suit donc la taille de la carte. Préréglages : `multi-echelle`, `multi-echelle-centre`, `multi-echelle-lointain`.
- Mise à niveau (`niveau`) : tous les 8 pas, les surfaces libres d’une même masse d’eau se rapprochent de la même hauteur, quel que soit le chemin qui les relie. L’eau remonte donc dans la branche basse d’un siphon, dans la zone fine comme au loin. Deux endroits font partie de la même masse d’eau seulement si des pixels d’eau qui se touchent les relient : une paroi d’un pixel sépare deux bassins. Seules les surfaces situées dans des mailles d’eau et d’air participent. L’eau et l’air échangent leurs places : l’eau ne monte quelque part que si l’air qui s’y trouve a un chemin jusqu’à la surface qui descend. Une poche d’air fermée n’est donc pas remplie, et un tube fermé en haut non plus. Ce chemin est cherché droit vers le haut puis en travers, sinon par une recherche de 4 096 mailles au plus (quatre recherches par masse d’eau et par mise à jour) ; sans chemin trouvé le transfert attend. Une grande masse d’eau est parcourue sur plusieurs mises à jour (4 096 mailles par mise à jour, 262 144 par parcours).
- Corps de l’hôte : `occupy` et `stir_water` du contrat commun. Les régions où un corps se trouve restent simulées en pixels tant qu’il y est, où que soit la zone d’intérêt ; une région où une pose a seulement déplacé de la matière passe en pixels pour cette pose et suit de nouveau la zone d’intérêt à la mise à jour suivante. L’eau et le sable des pixels où les corps entrent se déplacent comme dans les autres moteurs à pixels (`common/volumes.hpp`) : dans leur propre nappe, vers sa surface libre ou vers les pixels que les corps quittent, jamais à travers la roche, et l’eau jamais à travers le sable. S’il n’y a pas de place, la pose est refusée et rien ne change, à aucun niveau de détail. Les corps sont traités par groupes, où qu’ils soient sur la carte : des corps à moins de 256 pixels les uns des autres sont toujours dans le même groupe, des corps plus éloignés peuvent être séparés (des cellules de 256 pixels qui se touchent, coins compris, forment un groupe, et tout ce qui tient dans une fenêtre d’un million de pixels aussi). Chaque groupe a sa propre fenêtre de recherche (192 pixels autour de ses corps, jusqu’à 3 072 après un refus ou quand la surface libre est au-dessus de la fenêtre) ; deux fenêtres n’ont jamais de pixel en commun, et une fenêtre qui s’élargit absorbe les groupes qu’elle rencontre. Le refus d’un groupe refuse toute la demande. Un groupe dont la fenêtre dépasserait 16 millions de pixels est refusé : un seul corps de cette taille, une foule aussi dense sur une telle surface, ou une fenêtre qui devrait dépasser cette taille avec les groupes qu’elle rencontre. Après une demande refusée, l’eau qu’une demande suivante déplace peut aller à un autre endroit de la même nappe que si le refus n’avait pas eu lieu. Un corps qui se déplace dans l’eau coûte environ 0,3 ms par appel ; au-delà de 16 millions de pixels de fenêtres au total (de l’ordre de 100 groupes, selon la taille de leurs fenêtres), les fenêtres des groupes suivants sont refaites à chaque appel et le coût monte : jusqu’à 0,4 ms par corps pour 200 corps, environ 0,5 s par appel pour 1 000 corps et 1 s pour 2 000. Un corps qui quitte des pixels plus profonds que la plus haute fenêtre possible (3 072 pixels, moins là où elle dépasserait 16 millions de pixels) y laisse de l’air, qui remonte de lui-même ; une pose aussi profonde est planifiée deux ou trois fois (de l’ordre de 0,1 s, une fois).
- Chaleur : chaque pixel a une température (`sbx_scene.temperature` ; 20 °C quand ce tableau est absent et avec `sbx_multiscale_world_create`) et la même capacité thermique. Dans la zone fine, un pixel qui bouge garde sa température et la chaleur passe entre pixels voisins tous les 16 pas, lentement dans l’air, plus vite dans l’eau et la roche. La somme des températures ne change que par `sbx_multiscale_add_heat`. `inspect` et `sbx_multiscale_read_temperature` lisent les températures ; la chaleur ne change jamais le trajet de la matière. Une région fine dont les pixels n’ont pas tous la même température, ou qui touche une région plus chaude ou plus froide, garde 16 Ko de températures en plus de ses 4 Ko de pixels.
- Même résultat quel que soit le nombre de fils.
- Aucune fonction ne lève d’exception. Si la mémoire manque pendant un pas, le monde peut avoir perdu de la matière ou de la chaleur : le détruire.

Limites connues : la zone fine n’a ni les passes de surface et de flux du principal, ni humidité, ni absorption, ni empreintes, ni cycle de l’eau. Hors de la zone fine, la chaleur est gardée par maille et ne bouge pas : pas de conduction au loin ni à travers le bord de la zone fine, et la matière déplacée par les mailles n’emporte pas sa chaleur. L’eau déplacée par la mise à niveau ou par un corps prend la température du pixel d’arrivée. Une région hors zone qui se vide dans la zone fine par une ouverture étroite le fait lentement en fin de vidange, de l’ordre d’un pixel par pas. Dans l’application de test, le bouton MOTEUR (ou la touche Tab) passe du principal au multi-échelle ; le banc mesure le principal, et le multi-échelle quand il est affiché ou nommé avec `--moteurs`. Les essais sont dans `application/essais/multi_echelle.cpp` (`essai-multi-echelle --banc` pour les mesures sur de grandes cartes).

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
| `multiscale/` | moteur multi-échelle : règle de blocs (`rule.hpp`), régions et niveaux (`multiscale.cpp`) |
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
