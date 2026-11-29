# Comparaison avec le prototype C++/SDL2

Comparaison du prototype de Claude (Margolus, ce dossier) et du prototype C++17/SDL2 de la branche `prototype/cpp-sdl2` (`implementations/cpp-sdl2`, commit 7407fcd), faite le 29/11/2026.

## Protocole

`croise.cpp` lance les deux moteurs sur la même grille de départ, sur un fil, dans le même processus. Machine : conteneur cloud, Intel Xeon 2,30 GHz, g++ 13 `-O3 -march=native`. Trois scènes en 1920 × 1080 :

- **cpp-demo** : la scène de démonstration du prototype C++ (dune, bassin à droite, petite chute de sable) ;
- **claude-active** : la scène active de ce prototype (grand nuage de sable et d'eau qui tombe) ;
- **pluie-20pc** : la scène « pluie » du banc C++ (20 % des cellules, moitié sable, moitié eau, réparties partout).

Indicateurs : temps moyen par pas cumulé jusqu'au jalon ; hauteur moyenne des pixels d'eau au-dessus du fond (plus bas = eau plus reposée) ; rugosité = écart moyen, en pixels, entre les surfaces d'eau de deux colonnes voisines (0 = surface plane).

```sh
# depuis ce dossier, avec le prototype C++ extrait dans ./cpp-sdl2
git archive origin/prototype/cpp-sdl2 implementations/cpp-sdl2 | tar x --strip-components=1
g++ -O3 -march=native -std=c++17 -w -o croise croise.cpp cpp-sdl2/world.cpp cpp-sdl2/scene.cpp && ./croise
```

## Résultats

| Scène | Pas | C++ ms/pas | Margolus ms/pas | C++ eau h / rugosité | Margolus eau h / rugosité |
|---|---:|---:|---:|---:|---:|
| cpp-demo | 300 | 0,103 | 0,501 | 311,5 / 0,14 | 311,5 / 0,19 |
| cpp-demo | 20 000 | 0,018 | 0,488 | 311,4 / 0,02 | 311,4 / 0,33 |
| claude-active | 300 | 7,170 | 0,893 | 633,3 / 2,54 | 645,8 / 5,33 |
| claude-active | 3 000 | 2,185 | 0,595 | 631,1 / 0,63 | 617,7 / 0,95 |
| claude-active | 20 000 | 1,339 | 0,468 | 617,8 / 0,46 | 607,4 / 0,67 |
| pluie-20pc | 300 | 8,019 | 2,548 | 297,3 / 17,61 | 297,7 / 10,18 |
| pluie-20pc | 20 000 | 0,257 | 0,538 | 157,2 / 0,01 | 157,2 / 0,27 |

Les deux moteurs conservent l'eau et le sable, et passent chacun leur test de colonne d'un pixel.

`active_et_demo_20000.png` : en haut la scène active après 20 000 pas (à gauche C++, à droite Margolus), en bas la scène C++ après 20 000 pas.

## Constats

- **Temps par pas.** Le C++ ne calcule que les lignes actives : 5 à 25 fois plus rapide quand la scène est calme. Le Margolus traite toute la grille à coût presque constant : 3 à 9 fois plus rapide quand beaucoup de pixels bougent (pire cas 2,5 ms contre 8 ms). C'est le pire cas qui fixe le budget d'une image.
- **Parallélisme.** Le parcours du C++ est séquentiel et sur place : le résultat dépend de l'ordre, il ne se répartit ni sur plusieurs fils ni sur GPU sans changer les règles. Le Margolus donne le même résultat sur 1 fil, n fils et GPU (6,5 µs par pas mesurés sur le PC de Rodrigue).
- **Eau au repos.** Dans un bassin calme, la règle « avancer vers la chute la plus proche » du C++ donne une surface plane et immobile (rugosité 0,02). L'écoulement au hasard du Margolus laisse un frémissement d'environ 0,3 pixel.
- **Mise à niveau à grande échelle.** Aucun des deux ne règle le problème : sur la scène active, les deux gardent un dôme d'eau après 20 000 pas. Seuls les pixels de surface se déplacent, d'une case par pas, ce qui ne suffit pas à déplacer de gros volumes. Il faut un mécanisme d'écoulement de masse (pression, ou passes à longue portée), qui reste à concevoir pour les deux.
- **Sable sous l'eau.** Margolus forme des talus nets à 45°. Le C++ laisse des pointes de sable irrégulières sous l'eau.
- **État local.** Le C++ porte déjà une température et une humidité qui suivent la matière, avec des tests. Ce prototype n'en a pas.
- **Démo.** Le C++ est plus abouti pour observer : zoom jusqu'au pixel, pas à pas, vitesses, builds Windows et Linux. Ce prototype offre le rendu GPU, un pinceau et la mesure intégrée.
