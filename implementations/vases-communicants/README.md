# Vases communicants

Ce prototype C++17 ajoute une règle de transfert par pression au moteur de sable et d’eau. Dans la scène d’ouverture, un tube en U de 320 × 180 cellules contient deux colonnes d’eau de hauteurs différentes. On peut observer le liquide s’équilibrer et comparer la même scène avec le passage bouché ou avec la gravité seule.

## Essayer la démo

Extraire l’archive x86-64 depuis `dist/`. Sous Windows 10/11, ouvrir `sandboxer.exe`. Sous Linux, lancer `./sandboxer` avec glibc 2.34 ou ultérieure, libstdc++ et la bibliothèque SDL2 installées.

- **F1** charge le tube ouvert, **F2** le tube fermé et **F3** la chute de sable dans le creux.
- **M** active ou désactive la pression pendant la simulation. **R** remet la scène à son état initial en conservant le mode choisi. Les commandes de scène et de mode sont aussi cliquables.
- **Espace** suspend ou reprend, **N** avance d’un pas, **− / +** changent la vitesse entre ×0,5 et ×8. La molette zoome autour du pointeur et **0** rétablit la vue entière.
- **1 / 2** choisissent sable ou eau. Le clic gauche dépose la matière dans l’air. Le compteur indique le nombre de transferts de pression depuis le dernier chargement de la scène. Survoler un pixel affiche son matériau, ses coordonnées, sa température et son humidité brutes dans le titre.

## Règle simulée

Après la gravité, un parcours en largeur cherche un chemin continu de pixels d’eau entre une surface haute et une case d’air plus basse pouvant recevoir de l’eau. Seuls les quatre voisins directs permettent de traverser la poche. Les parois de roche sont fixes.

Sur le chemin choisi, chaque particule d’eau avance d’une cellule avec son état et l’état de l’air déplacé revient à la case libérée. Un transfert déplace ainsi un pixel de volume d’un bras à l’autre. Les cellules en mouvement sont réservées jusqu’au pas suivant. La phase de pression effectue jusqu’à huit transferts par pas et peut ignorer une grille dont les matériaux sont déjà reconnus au repos.

Le budget de transferts détermine le débit visible. Le solveur modélise une tendance à l’équilibre hydrostatique. Les écoulements rapides avec inertie demanderaient un autre modèle.

## Vérifier et mesurer

Depuis ce dossier dans le dépôt complet, `make test` vérifie le fond du tube, les deux hauteurs, les états individuels le long du passage, le bouchon, sa réouverture et la colonne sable/eau d’un pixel. Le test conserve aussi l’identité des cellules d’air. `make bench` mesure le tube de la démo jusqu’à 40 pas consécutifs avec un écart maximal d’un pixel. Les contrôles tube fermé et gravité seule tournent pendant 1 000 pas.

Sur Linux x86-64, AMD EPYC 9V45, GCC 14.2 `-O3`, hors rendu, le tube ouvert passe de 63 à 1 pixel d’écart. Le critère de stabilité est confirmé au pas 338 avec 2 006 transferts, en environ 135 ms de calcul cumulées. Dans les deux contrôles, l’écart reste de 63 pixels et le compteur reste à zéro.

Pour mesurer le compromis sur la dune à sa résolution d’origine, exécuter `./build/bench --full-hd` après `make bench`. Sur les mêmes 600 pas en 1920 × 1080, l’écart de surface dans la partie droite du bassin (70 à 97 % de la largeur) est de 21 pixels avec gravité seule et de 1 pixel avec pression. Sur cette exécution, les temps moyens par pas sont respectivement de 0,06 et 4,46 ms. La recherche de chemins dans une grande poche active explique le surcoût.

## Construire

Sous Linux, installer GNU Make, un compilateur C++17, pkg-config et les en-têtes SDL2, puis exécuter `make`. L’application se trouve dans `build/linux/sandboxer`. Les tests et le banc utilisent seulement le compilateur et GNU Make.

Pour compiler Windows depuis Linux, utiliser `make windows LLVM_MINGW=/chemin/llvm-mingw SDL2_MINGW=/chemin/SDL2-2.32.10` avec LLVM-MinGW UCRT et le SDK SDL2 MinGW. La cible `make dist` avec les mêmes variables prépare les deux archives. Le paramètre `--smoke-test` ouvre l’application, simule et affiche quatre pas, puis la ferme.
