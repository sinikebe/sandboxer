# Sandboxer · Prototype C++17 et SDL2

Une scène de 1920 × 1080 cellules montre des grains de sable tomber dans une poche d’eau à droite du terrain. On peut ajouter de la matière, arrêter le temps et suivre les échanges de pixels à la loupe.

## Lancer la démo

Les deux archives x86-64 sont dans `dist/` sur la branche `prototype/cpp-sdl2`.

- **Windows 10/11** — Décompresser `sandboxer-windows-x86_64.zip` et ouvrir `sandboxer.exe`. SDL2 est liée statiquement.
- **Linux** — Extraire `sandboxer-linux-x86_64.tar.gz`, puis lancer `./sandboxer` dans une session graphique. Le binaire utilise glibc 2.34 ou ultérieure, libstdc++ et le runtime SDL2 (`libsdl2-2.0-0` ou son équivalent selon la distribution).

| Action | Commande |
| --- | --- |
| Choisir le sable ou l’eau | Boutons de la fenêtre ou touches 1 et 2 |
| Déposer la matière dans l’air | Clic gauche ou maintien du bouton |
| Ralentir ou accélérer | Boutons − et + de « Vitesse » ou touches − et + du clavier |
| Suspendre ou reprendre | Espace |
| Avancer d’un pas et suspendre | N |
| Zoomer sur un pixel | Molette sur la scène |
| Revenir à la vue entière | 0 |
| Rétablir la scène initiale | R |
| Quitter | Échap |

Pour observer un échange, zoomez sur la surface de l’eau au niveau de la chute de sable, mettez en pause, puis avancez avec N. Pour comparer deux essais, R rétablit le même état initial.

La vitesse démarre à ×1. Les cinq réglages sont ×0,5, ×1, ×2, ×4 et ×8. On peut changer de vitesse en pause, et R conserve la vitesse sélectionnée.

## Variante mise à l’essai

Le moteur réutilisable (`world.hpp`, `world.cpp`) fonctionne indépendamment de SDL2. `World` accepte les dimensions du monde, permet de poser ou lire un matériau et son état avec `set`, `at` et `state`, puis de faire avancer la grille avec `step`. `populateDemo` crée le terrain et le creux à partir de paramètres déterministes.

- **Représentation.** Chaque cellule utilise un octet pour le matériau. Deux tableaux portent une température sur 16 bits et une humidité sur 8 bits. Ces valeurs accompagnent la matière lors des échanges. Elles permettent déjà de tester la conservation de l’état individuel. L’évaporation reste une piste pour de futures règles.
- **Mise à jour.** Le CPU parcourt la grille de bas en haut sur un seul fil, avec un ordre latéral alterné. Le grain descend ou glisse en diagonale vers un matériau moins dense. L’échange fait remonter le pixel déplacé et conserve les deux matériaux. Un marqueur empêche le double déplacement pendant un pas. Les bords sont fermés.
- **Eau.** L’eau descend ou s’écoule en diagonale. Pour niveler un monticule, une cellule de surface cherche la chute la plus proche accessible par un passage horizontal libre. Elle avance d’une case vers cette chute. Une surface plane peut ainsi rester au repos. Dans le grand bassin, la bosse créée par l’arrivée du sable peut prendre plusieurs milliers de pas à s’aplanir.
- **Coût du calcul.** Chaque déplacement réactive un intervalle autour des cellules touchées sur les lignes voisines. Les lignes stables peuvent être ignorées. Une activité éloignée sur une même ligne peut élargir l’intervalle à parcourir.
- **Affichage.** À ×1, la boucle vise 60 pas de simulation par seconde. Les multiplicateurs changent le nombre de pas exécutés entre deux images. La boucle limite le rattrapage en cas de retard pour garder les commandes réactives. La cadence effective dépend de la charge. Le rendu convertit la grille en texture SDL2 et le zoom utilise les cellules réelles.

## Compiler et vérifier

Depuis ce dossier, avec GNU Make et un compilateur C++17, `make test` vérifie la colonne d’eau d’un pixel, le nivellement d’un bassin de 65 pixels de large, la conservation des matériaux et de leur état local, la reprise d’activité et la reproductibilité de la scène. `make bench` mesure le moteur sans affichage. Ces deux commandes fonctionnent indépendamment de SDL2.

Pour l’application Linux, installer aussi `pkg-config` et les fichiers de développement SDL2 (par exemple `libsdl2-dev`), puis lancer `make` et `./build/linux/sandboxer`. Pour vérifier l’ouverture de la fenêtre, de la texture et le rendu de quatre pas, passer `--smoke-test` à l’exécutable.

La compilation croisée Windows utilisée ici repose sur LLVM-MinGW UCRT x86-64 et le SDK MinGW de SDL2 2.32.10. Depuis Linux, exécuter la commande suivante avec les répertoires extraits. La cible `dist` reconstruit les deux archives et embarque les notices dans le paquet Windows.

```sh
make windows LLVM_MINGW=/chemin/llvm-mingw SDL2_MINGW=/chemin/SDL2-2.32.10
make dist LLVM_MINGW=/chemin/llvm-mingw SDL2_MINGW=/chemin/SDL2-2.32.10
```

## Premiers résultats

Trois exécutions de `make bench` sur Linux x86-64, AMD EPYC 9V45, GCC 14.2, optimisation `-O3`. Chaque série commence par 20 pas de chauffe, puis mesure 120 pas en 1920 × 1080. Les intervalles ci-dessous couvrent les trois exécutions.

| Scène | Médiane du temps par pas | 95e percentile |
| --- | ---: | ---: |
| Démo, chute de sable localisée | 0,104 à 0,107 ms | 0,128 à 0,154 ms |
| Pluie de sable et d’eau, environ 20 % des cellules initialement occupées dans tout le monde | 6,66 à 7,11 ms | 7,14 à 7,77 ms |

Les mesures couvrent la simulation seule. La conversion en texture, le transfert et la présentation à l’écran ont leur propre coût.
