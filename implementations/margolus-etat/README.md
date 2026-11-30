# Margolus avec état local et tuiles actives

Deux parcours CPU monothread exécutent la même règle de Margolus sur une grille de 1920 × 1080 pixels. Le premier visite toute la grille. Le second met en veille des tuiles de 32 × 32 cellules. Les deux doivent aboutir au même matériau, à la même température et à la même humidité à chaque position.

## Essayer la démo

Extraire l’archive x86-64 depuis `dist/`. Sous Windows 10/11, ouvrir `sandboxer.exe`. Sous Linux, lancer `./sandboxer` avec glibc 2.34 ou ultérieure, libstdc++ et la bibliothèque SDL2 installées.

- **F1** charge la petite chute de sable au bord du bassin, **F2** le nuage dense du prototype de Claude. Les matériaux portent un gradient de température initial. L’humidité initiale de l’air varie avec la hauteur.
- **M** bascule entre « Tuiles actives » et « Grille entière » pendant la simulation. **R** recommence la scène avec le mode choisi. Les boutons de la fenêtre donnent accès aux mêmes commandes.
- L’indicateur affiche la part de tuiles visitées au dernier pas. Survoler un pixel affiche son matériau, ses coordonnées et ses valeurs brutes de température et d’humidité dans le titre.
- **Espace** suspend ou reprend, **N** avance d’un pas, **− / +** changent la vitesse entre ×0,5 et ×8. La molette zoome et **0** rétablit la vue entière. **1 / 2** choisissent sable ou eau, le clic gauche dépose de la matière dans l’air.

## Règle et mise en veille

La grille utilise les blocs de 2 × 2 alternés, le hachage par position et pas, ainsi que la graine 1 de la référence C. Pour chaque configuration et chaque tirage, une table de 4 096 entrées indique les quatre positions sources. Le moteur applique cette permutation au matériau et à ses deux champs d’état, y compris quand des particules du même matériau ont des températures différentes.

Chaque phase conserve son propre masque de tuiles actives. Un bloc susceptible de bouger avec un autre tirage garde sa tuile active. Un échange réveille les tuiles de l’autre phase qui recouvrent le bloc affecté. Le retour depuis le parcours complet réveille les deux phases pour reprendre depuis l’état courant.

La température et l’humidité sont transportées par les échanges. Leur diffusion et l’évaporation constituent d’autres expériences. Le banc mesure cette version CPU avec état local.

## Vérifier et mesurer

Depuis ce dossier dans le dépôt complet, lancer `make test`. Les tests comparent les matériaux au moteur C et les deux parcours entre eux, cellule par cellule, état local compris. Ils couvrent également le sable sous l’eau, les dimensions impaires, les bords, la roche, une édition au bord d’une tuile endormie et une bascule de mode en cours de partie.

`make bench` compare six charges en 1920 × 1080 sur la même grille initiale par mode. Chaque série comporte 20 pas de chauffe et 60 pas chronométrés. L’ordre des modes alterne sur trois répétitions. Le banc affiche la médiane et le 95e percentile du temps par pas hors rendu, la fraction de tuiles visitées et vérifie l’empreinte finale des matériaux et des états.

Mesures sur Linux x86-64, AMD EPYC 9V45, GCC 14.2 `-O3`, en millisecondes par pas (médianes).

| Scène | Tuiles visitées | Grille entière | Tuiles actives |
|---|---:|---:|---:|
| Petite chute | 0,95 % | 1,587 ms | 0,019 ms |
| Nuage dense | 35,63 % | 2,573 ms | 1,492 ms |
| Bande sur la moitié de la grille | 50,44 % | 3,251 ms | 2,309 ms |
| Bande sur les trois quarts | 74,58 % | 4,148 ms | 3,461 ms |
| Bande sur les sept huitièmes | 87,05 % | 4,444 ms | 3,992 ms |
| Mélange sur toute la grille | 98,47 % | 4,792 ms | 4,535 ms |

Le parcours par tuiles est plus rapide sur ces six charges. Son gain passe d’un facteur d’environ 84 sur la petite chute à 5 % du temps par pas sur le mélange. Le seuil où le parcours complet prendrait l’avantage reste à établir sur d’autres charges ou machines.

## Construire

Sous Linux, installer GNU Make, un compilateur C++17, pkg-config et les en-têtes SDL2, puis lancer `make`. L’application est dans `build/linux/sandboxer`. Les tests et le banc utilisent seulement le compilateur et GNU Make.

Pour compiler Windows depuis Linux, utiliser `make windows LLVM_MINGW=/chemin/llvm-mingw SDL2_MINGW=/chemin/SDL2-2.32.10` avec LLVM-MinGW UCRT et le SDK SDL2 MinGW. La cible `make dist` avec les mêmes variables prépare les deux archives. L’argument `--smoke-test` ouvre une fenêtre et affiche quatre pas de simulation.
