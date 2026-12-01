# Prototype Claude n° 2 : eau en Lattice Boltzmann, sable en pixels

Prototype **non définitif**. Il répond à la question laissée ouverte par le premier prototype ([../claude/](../claude/README.md)) et par la [comparaison avec le C++](../claude/comparaison/README.md) : aucun des deux moteurs ne met l'eau à niveau à grande échelle. Ici, l'eau est simulée par une méthode de Boltzmann sur réseau (LBM) à surface libre, qui transporte la pression ; le sable reste en pixels. Les documents de conception communs n'ont pas été modifiés.

## Ce qui est simulé

| Brique | Option testée |
|---|---|
| Eau | LBM D2Q9, collision BGK (τ = 0,6), gravité par décalage de vitesse, propagation « tirée » à deux tampons |
| Surface libre | Méthode de Körner et al. (2005) : chaque cellule est gaz, interface ou fluide. L'interface porte une masse partielle, se remplit ou se vide, et la surface avance d'une cellule à la fois |
| Masse d'eau | Entier en virgule fixe (2^20 par cellule pleine). Chaque échange entre deux voisines est calculé des deux côtés par la même expression flottante de signe opposé, puis tronqué : les deux côtés ajoutent exactement des quantités opposées. **La masse totale est conservée exactement**, sans opération atomique |
| Sable | Pixels, blocs 2 × 2 de Margolus (chute, glissement à 45°), comme le premier prototype. Le sable est un obstacle (rebond) pour l'eau |
| Sable qui entre dans l'eau | Le grain échange sa place avec la cellule d'eau, qui remonte d'une case **avec tout son état** (type, masse, distributions). C'est l'échange décrit dans le besoin (issue #19) |
| Gouttes isolées | Une interface sans voisine fluide ne peut pas bouger en LBM (personne avec qui échanger de la masse). Elle tombe alors comme un pixel, par les mêmes blocs de Margolus |
| Parallélisme | Toutes les passes sont des « gather » (chaque cellule n'écrit que son propre état) ou des blocs disjoints : OpenMP ici, même structure possible sur GPU |
| Optimisations CPU | Lignes sans eau sautées, noyau sans branche et vectorisé (AVX2) pour le cœur de l'eau, distributions rangées par ligne, conversions limitées au voisinage des cellules qui changent |

État par cellule (alloué pour toute la grille) : 9 distributions × 2 tampons, densité, deux fractions de remplissage, masse, types et drapeaux : environ 93 octets, contre 1 octet pour le Margolus. Pour 1920 × 1080 : environ 190 Mo au lieu de 2 Mo.

## Fichiers

- `lbm.h` : cœur de simulation (C11, OpenMP).
- `tests.c` : récipient d'un pixel (critère du besoin, issue #19), rupture de barrage (masse exacte, absence de masse dans le gaz).
- `barrage.c` : rupture de barrage avec images.
- `comparaison/scenes.cpp` : écrit les trois scènes du banc croisé en fichiers bruts.
- `comparaison/banc_lbm.c` : mêmes indicateurs que `../claude/comparaison/croise.cpp`, pour le LBM.
- `comparaison/croise_long.cpp` : copie de `croise.cpp` avec un jalon à 60 000 pas, pour remesurer le C++ et le Margolus sur la même machine.
- `images/` : résultats.

## Reproduire

```sh
cd prototypes/claude-lbm
make && ./tests                          # doit finir par « tous les tests passent »
cd comparaison
git archive origin/prototype/cpp-sdl2 implementations/cpp-sdl2 | tar x --strip-components=1
g++ -O3 -march=native -std=c++17 -w -o scenes scenes.cpp cpp-sdl2/world.cpp cpp-sdl2/scene.cpp && ./scenes
g++ -O3 -march=native -std=c++17 -w -o croise_long croise_long.cpp cpp-sdl2/world.cpp cpp-sdl2/scene.cpp && ./croise_long
for s in cpp-demo claude-active pluie-20pc; do OMP_NUM_THREADS=4 ./banc_lbm $s.raw 5e-5 0.6 300 3000 20000 60000; done
```

## Résultats

Machine : conteneur cloud, Intel Xeon 2,10 GHz, 4 cœurs, gcc 13 `-O3 -march=native`, 30/11/2026. Les trois moteurs ont été mesurés sur cette même machine. C++ et Margolus sur 1 fil (ils ne sont pas parallélisés dans ce banc) ; LBM sur 4 fils, et sur 1 fil jusqu'à 3 000 pas. Gravité LBM g = 5·10⁻⁵ (unités du réseau). Un pas LBM = un pas de sable.

Indicateurs (ceux de la comparaison précédente) : temps moyen par pas cumulé jusqu'au jalon ; **h** = hauteur moyenne des pixels d'eau au-dessus du fond (plus bas = eau plus reposée) ; **rug** = écart moyen entre les surfaces d'eau de deux colonnes voisines (0 = plane). Pour le LBM, un pixel est « eau » s'il est fluide ou si son interface est remplie au moins à moitié.

| Scène | Pas | C++ ms/pas | Margolus ms/pas (1 fil) | LBM ms/pas (4 fils) | C++ h / rug | Margolus h / rug | LBM h / rug |
|---|---:|---:|---:|---:|---:|---:|---:|
| cpp-demo | 300 | 0,119 | 0,561 | 1,18 | 311,5 / 0,14 | 311,5 / 0,19 | 311,6 / 0,16 |
| cpp-demo | 60 000 | 0,013 | 0,582 | 0,75 | 311,4 / 0,00 | 311,4 / 0,45 | 311,4 / 0,02 |
| claude-active | 300 | 8,52 | 0,937 | 9,92 | 633,3 / 2,54 | 645,8 / 5,33 | 728,4 / 1,86 |
| claude-active | 3 000 | 2,65 | 0,604 | 6,98 | 631,1 / 0,63 | 617,7 / 0,95 | 618,6 / 1,87 |
| claude-active | 20 000 | 1,59 | 0,602 | 4,55 | 617,8 / 0,46 | 607,4 / 0,67 | 578,5 / 2,49 |
| claude-active | 60 000 | 1,17 | 0,593 | 3,42 | 603,3 / 0,40 | 587,0 / 0,60 | **573,8 / 0,19** |
| pluie-20pc | 300 | 9,97 | 3,02 | 13,6 | 297,3 / 17,61 | 297,7 / 10,18 | 303,6 / 27,67 |
| pluie-20pc | 3 000 | 1,93 | 1,05 | 8,04 | 157,3 / 0,03 | 157,2 / 0,36 | 162,7 / 15,92 |
| pluie-20pc | 60 000 | 0,109 | 0,581 | 3,38 | 157,2 / 0,00 | 157,2 / 0,23 | 158,6 / 0,03 |

LBM sur 1 fil, cumulé à 3 000 pas : cpp-demo 2,25 ms, claude-active 26,7 ms, pluie 28,5 ms (3 à 4 fois le temps sur 4 fils).

Conservation : sur toutes les scènes et tous les jalons, **masse d'eau identique à l'unité près** (somme entière), aucune masse dans le gaz, nombre de pixels de sable identique. Le **nombre de pixels d'eau visibles**, lui, varie : −0,03 % à +0,03 % sur cpp-demo, −1,4 % sur claude-active, −0,9 % sur la pluie à 60 000 pas (voir « Conflits avec le besoin »).

Tests : récipient d'un pixel **passe** (le grain atteint le fond, la surface monte d'un pixel, 8 pixels d'eau avant et après, masse identique). Rupture de barrage : masse exacte, l'eau s'étale, déferle et se met à niveau (`images/barrage_5000_10000_20000.png`).

### Images

- `images/active_60000_cpp_margolus_lbm.png` : scène active après 60 000 pas, de gauche à droite C++, Margolus, LBM. Les deux premiers gardent un dôme d'eau au-dessus du plateau ; le LBM a une surface plane qui recouvre le bassin de gauche et le plateau.
- `images/pluie_60000_cpp_margolus_lbm.png` : bas de la scène pluie, mêmes moteurs.
- `images/active_g2e-4_20000.png` : scène active avec une gravité 4 fois plus forte.

## Ce que le LBM apporte

- **La mise à niveau à grande échelle est résolue.** Sur la scène active, le dôme disparaît : rugosité 0,19 contre 0,40 et 0,60, et l'eau est plus basse (h 573,8 contre 603,3 et 587,0) parce qu'elle a quitté le plateau pour remplir le bassin. La pression transporte le volume sur toute la nappe, ce que des échanges de pixels voisins ne font pas.
- **Dynamique visible de l'eau** : vagues, déferlement, ballottement dans un bassin, écoulement qui se déverse d'un plateau. Aucun des deux moteurs existants ne le montre.
- **Eau au repos immobile** : sur cpp-demo la surface reste plane (rugosité 0,02), sans le frémissement du Margolus (0,45).
- **Masse exacte et déterministe** : l'arrondi symétrique des échanges garde la somme entière exacte, même en parallèle.

## Conflits avec le besoin, notés honnêtement

1. **L'eau n'est plus exactement au pixel.** Une couche d'interface d'une cellule porte des fractions d'eau. L'invariant exact est la masse entière, pas le nombre de pixels d'eau affichés, qui varie de l'ordre de 1 % (seuil d'affichage à demi-remplissage, cellules d'interface piégées sous la surface qui apparaissent comme de petites bulles sur l'image). Le critère du récipient d'un pixel passe, mais « chaque pixel d'eau se déplace individuellement » n'est vrai que pour les gouttes isolées.
2. **L'eau est faiblement compressible.** La pression vient de la densité : l'eau profonde est plus dense de 3·g·profondeur et occupe moins de cases. Avec g = 5·10⁻⁵ et 300 pixels de profondeur, jusqu'à 4,5 % au fond ; avec g = 2·10⁻⁴, la scène active perd 7,3 % de pixels visibles à 20 000 pas (masse pourtant identique). Il faut donc une gravité faible.
3. **L'eau est lente en unités de pas.** Stabilité oblige, la vitesse de l'eau est limitée (garde-fou à 0,3 case par pas, la vitesse du son du réseau est 0,58) et la gravité est faible : de l'eau en chute libre met des milliers de pas à atteindre 0,1 case par pas, alors que le sable tombe d'une case par pas. Les gouttes isolées tombent à la vitesse du sable (règle de pixels), les masses d'eau beaucoup moins vite : incohérence visible.
4. **Coût.** Sur CPU, le LBM coûte 1,3 à 6 fois le Margolus sur 1 fil quand on lui donne 4 fils. En scène calme il reste 0,75 ms (cpp-demo) à 3 ms par pas (grande nappe), contre 0,013 à 0,11 ms pour le C++ qui saute l'eau au repos : le LBM recalcule toute l'eau à chaque pas, même immobile. Mémoire : environ 95 fois plus que le Margolus.
5. **Garde-fous non physiques.** Plafond de vitesse, règle de pixels pour les gouttes isolées, film d'eau qui reste collé le long des murs (traits verticaux sur les images), cellules d'interface piégées. Chacun est une règle ajoutée pour que la méthode tienne à l'échelle d'un pixel.
6. **Pas de couplage dynamique sable-eau.** Le courant n'entraîne pas le sable et le sable qui tombe ne pousse pas l'eau (il échange seulement sa place). À ajouter si la démo doit montrer de l'érosion.
7. **État local.** Le besoin veut un état local par pixel qui suit la matière. Ici l'état de la cellule d'eau suit bien la matière quand le sable la déplace, mais pas quand l'eau s'écoule : en LBM, c'est la masse qui circule entre cellules fixes, pas des pixels. Une température de l'eau devrait être transportée comme un champ (advection), pas portée par un pixel.

## GPU (non mesuré)

Le programme n'a pas été porté sur GPU. La structure s'y prête (passes « gather » et blocs disjoints, comme les codes LBM GPU tels que FluidX3D). Estimation à vérifier : environ 130 octets lus et écrits par cellule d'eau et par pas, soit 15 à 60 Mo par pas selon la scène ; sur un GPU de la série RTX 40, quelques dizaines de µs pour la propagation-collision, plus les passes de conversion, donc de l'ordre de 0,05 à 0,3 ms par pas, à comparer aux 0,0066 ms du Margolus mesurés sur le PC de Rodrigue. Le LBM resterait 10 à 50 fois plus cher par pas, mais tiendrait largement dans une image à 60 Hz pour quelques pas par image.

## Suite possible

- Mesurer un portage GPU (Direct3D 11 comme `../claude/windows/`) avant toute conclusion sur le coût.
- Si l'on garde le LBM : sommeil des zones d'eau au repos (comme le C++), gravité plus forte compensée par une correction de compressibilité, entraînement du sable par le courant.
- Comparer avec l'option testée en parallèle, [../claude-pression/](../claude-pression/README.md) (Margolus + passe de vases communicants) : elle met aussi les nappes à niveau, en 200 à 2 200 pas, pour 7 à 20 % de plus que le Margolus seul une fois la scène posée, et garde l'eau exactement au pixel ; en revanche elle n'a pas de vitesse d'écoulement ni de vagues. Le LBM est le choix si la démo doit montrer une eau qui se comporte comme un fluide (vagues, inertie, déferlement), au prix d'un coût bien plus élevé et d'une eau qui n'est plus strictement au pixel.
