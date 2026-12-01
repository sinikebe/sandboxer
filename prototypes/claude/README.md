# Prototype de Claude : sable et eau par blocs de Margolus

Prototype **non définitif**. Il sert à répondre à des questions ouvertes du [besoin](https://github.com/sinikebe/sandboxer/issues/19) et à tester des options des [choix techniques](https://github.com/sinikebe/sandboxer/issues/20), pas à figer une architecture. Les documents de conception communs n'ont pas été modifiés.

## Options retenues pour ce prototype

| Brique | Option testée | Pourquoi |
|---|---|---|
| Représentation du monde | Grille dense, un octet par cellule, bord d'une cellule de roche autour du monde | 2 Mo pour 1920 × 1080, accès aux voisins direct, aucun test de bord dans la boucle |
| Modèle des matériaux | Densité relative (air 0, eau 1, sable 2, roche immobile) | Une seule règle donne la chute, l'enfoncement du sable dans l'eau et la remontée de l'eau |
| Bords et air | Bords solides ; air traité comme le matériau le moins dense | L'air ne coûte rien de plus : les blocs sont tous traités de la même façon |
| Mise à jour | Blocs 2 × 2 décalés d'une cellule en diagonale à chaque pas (Margolus) | Aucun conflit d'écriture, conservation par construction, parallèle sans coordination |
| Aléa | Hachage (graine, pas, position du bloc), 4 bits par bloc | Même résultat sur 1 fil, plusieurs fils et GPU : comparaison pixel à pixel possible |
| Exécution | CPU sur un fil (référence), CPU sur plusieurs fils, GPU WebGPU | Comparer les trois sur la même règle |
| Règle compilée | Table de transition de 4 096 octets générée depuis la règle C | La règle n'est écrite qu'une fois ; le GPU reçoit la même table |
| Validation | Récipient d'un pixel, conservation, égalité pixel à pixel des variantes | Critère du besoin (issue #19) et garde-fou des optimisations |

La règle d'un bloc (fichier `c/sim.h`, fonction `regle_bloc`) :
1. **chute** : dans chaque colonne du bloc, le plus dense passe dessous ;
2. **glissement** : un pixel bloqué glisse en diagonale vers le bas si la case d'arrivée et sa voisine du haut sont moins denses (talus à 45°) ;
3. **écoulement** : dans chaque ligne du bloc, l'eau échange sa place avec l'air voisin avec une probabilité de 3/4.

Il n'y a que des échanges : le nombre de pixels de chaque matériau ne change jamais.

## Fichiers

- `c/sim.h` : cœur de simulation, sans dépendance, compilé en natif et en WebAssembly.
- `c/tests.c` : test du récipient d'un pixel, conservation, égalité des variantes avec la référence.
- `c/banc.c` : banc de mesure sans rendu (temps par pas).
- `c/image.c` : écrit l'état après N pas en image PPM.
- `c/wasm.c` : exportations WebAssembly pour la page web.
- `web/index.html` + `web/sim.wasm` : simulation WebGPU en direct, banc de mesure GPU et CPU, validation contre la référence.
- `windows/sandboxer_claude.c` : même chose en programme Windows natif (Direct3D 11).

## Reproduire

```sh
cd prototypes/claude/c
make            # tests, banc, banc_fils, image (gcc, -O3 -march=native)
./tests         # doit finir par « tous les tests passent »
./banc 300 5    # 300 pas par mesure, 5 mesures, scène du besoin et scène active
./banc_fils 300 5
make wasm       # régénère ../web/sim.wasm (clang avec la cible wasm32)
```

Page web : servir `web/` en HTTP (par exemple `python3 -m http.server` dans `web/`) et l'ouvrir dans un navigateur avec WebGPU (Chrome ou Edge récents). Le bouton « Lancer la mesure » donne les temps GPU et CPU (Wasm) et vérifie l'égalité pixel à pixel. L'ancre `#mesure` lance la mesure au chargement.

## Version Windows

`windows/sandboxer_claude.c` : programme natif Windows (Direct3D 11). Au lancement, il mesure le temps par pas sur GPU (requêtes d'horodatage) et sur CPU (1 fil et un fil par cœur logique), vérifie que le GPU donne la même empreinte que la référence C, écrit tout dans la console et dans `resultats-sandboxer.txt` à côté de l'exe, puis affiche la simulation en direct.

Touches : Espace pause, R réinitialiser, 1 scène du besoin, 2 scène active, Haut/Bas pas par image, M matériau du pinceau, B relancer la mesure, Échap quitter. Clic gauche : pinceau.

Exécutable prêt à lancer : `windows/bin/sandboxer-claude.exe` (Windows 10 ou 11, 64 bits, aucune installation). Pour le reconstruire :

```sh
cd prototypes/claude/windows
make            # x86_64-w64-mingw32-gcc, produit sandboxer-claude.exe
```

Les shaders HLSL sont compilés au lancement par `d3dcompiler_47.dll`, présent sur Windows 10 et 11. L'exe n'a pas pu être exécuté dans le conteneur de développement (pas de Windows ni de GPU) : la première exécution réelle se fera sur la machine de test.

## Scènes

- **Scène du besoin** : sol de sable à 55 % de la hauteur, creux parabolique d'eau dans le coin gauche (rayon 480, profondeur 270).
- **Scène active** : la même, plus un nuage mêlé de sable (40 %), d'eau (30 %) et d'air sur les trois quarts de la largeur et 40 % de la hauteur. Presque tous les pixels bougent pendant des centaines de pas.

## Résultats mesurés

### Validation

- Récipient d'un pixel (colonne paire et impaire, référence et deux variantes optimisées) : le grain atteint le fond, la surface monte d'un pixel, 7 pixels d'eau avant et après. **Passe.**
- Conservation de l'eau et du sable sur 300 pas en 1920 × 1080 et 600 pas en 320 × 180 : **passe**.
- Égalité pixel à pixel avec la référence : table, table + saut, plusieurs fils, Wasm et GPU (WebGPU sur SwiftShader) donnent la même empreinte `7be7c4a1` après 300 pas de la scène active. Le hachage rend donc la comparaison pixel à pixel possible entre CPU et GPU.

### Temps par pas, 1920 × 1080, sans rendu

Machine de mesure : conteneur cloud, Intel Xeon 2,30 GHz, 4 cœurs, gcc 13 `-O3 -march=native`. Médiane de 5 mesures de 300 pas.

| Variante | Scène du besoin | Scène active |
|---|---:|---:|
| CPU 1 fil, référence (règle appelée par bloc) | 4,56 ms (219 pas/s) | 5,08 ms (197 pas/s) |
| CPU 1 fil, table de transition | 1,23 ms (812 pas/s) | 1,29 ms (778 pas/s) |
| CPU 1 fil, table + saut des blocs inertes | 0,45 ms (2 245 pas/s) | 0,81 ms (1 232 pas/s) |
| CPU 4 fils, table + saut | 0,11 ms (9 177 pas/s) | 0,30 ms (3 338 pas/s) |
| WebAssembly 1 fil (Node 22), table + saut | 0,59 ms | 0,93 ms |

### Temps par pas sur le PC de Rodrigue (page web, 29/11/2026)

Matériel : GPU NVIDIA d'architecture Lovelace (série RTX 40), 16 cœurs logiques, Windows, navigateur Chromium 156 intégré à l'application Claude. Médiane de 3 mesures ; GPU : 3 × 2 000 pas après 300 pas de chauffe, chronomètre CPU de la soumission jusqu'à la fin du travail GPU (soumissions comprises).

| Variante | Scène du besoin | Scène active |
|---|---:|---:|
| GPU WebGPU, table | 0,0066 ms (≈ 153 000 pas/s) | 0,0062 ms (≈ 163 000 pas/s) |
| CPU Wasm 1 fil, référence | 3,66 ms (273 pas/s) | 3,66 ms (273 pas/s) |
| CPU Wasm 1 fil, table | 1,16 ms (860 pas/s) | 1,09 ms (915 pas/s) |
| CPU Wasm 1 fil, table + saut | 0,43 ms (2 347 pas/s) | 0,72 ms (1 393 pas/s) |

Validation sur ce matériel : empreinte GPU `7be7c4a1`, identique au Wasm et au C natif ; eau (263 798) et sable (1 095 422) conservés.

Lecture : 6,5 µs pour 2 millions de cellules correspond à environ 600 Go/s lus et écrits (2 Mo lus, 2 Mo écrits par pas). C'est plausible parce que les deux grilles (4 Mo) tiennent dans le cache L2 des GPU Lovelace. Le GPU est environ **110 fois plus rapide** que le meilleur CPU sur un fil sur la scène active. Le temps GPU ne dépend pas de l'activité de la scène : chaque pas traite tous les blocs.

Dans le conteneur cloud, le GPU n'a été exercé que sur SwiftShader (GPU logiciel, environ 11 ms par pas), pour vérifier l'égalité au pixel près et pas pour mesurer.

La version Windows native (`windows/`) mesure aussi le GPU avec des requêtes d'horodatage et le CPU sur tous les cœurs ; ses résultats sont encore à relever.

## Ce que ces résultats apportent aux questions ouvertes

**Combien de mises à jour par seconde viser et sur quel matériel ?** Sur le PC de Rodrigue (RTX 40), le GPU fait environ 150 000 pas par seconde sur la scène entière, soit environ 2 500 pas par image à 60 images/s. Même un seul cœur CPU en Wasm dépasse 1 300 pas par seconde quand presque tout bouge. Le calcul n'est donc pas ce qui limitera la démo. La cadence à fixer dépend de la vitesse visible souhaitée : avec Margolus, un pixel tombe d'une case par pas, donc 60 pas/s font traverser l'écran en 18 s et 1 080 pas/s en une seconde. Proposition : un pas fixe de simulation, avec plusieurs pas par image (par exemple 8 à 32), ce qui laisse une marge de plus de 50 fois sur ce GPU pour des règles plus coûteuses (état local, écoulement de l'eau à plus longue portée, plus de matériaux).

**Matériel visé** : l'écart GPU/CPU (environ 110 fois) justifie de garder le GPU comme cible principale et le CPU sur un fil comme référence de validation. Un CPU multi-fils reste une solution de repli crédible (4 fils : 0,11 à 0,30 ms par pas dans le cloud).

**Grille dense d'un octet par cellule** : suffisante et rapide. La table de transition rend la règle 3,7 fois plus rapide que la version écrite par branches, et le saut des blocs inertes double encore le gain sur une scène calme.

**Margolus + hachage** : tient ses promesses pour la conservation, le déterminisme et le parallélisme. Le passage à 4 fils accélère de 4,1 fois la scène calme et de 2,7 fois la scène active, sans aucune synchronisation, et le GPU donne le même résultat au pixel près.

**Points faibles observés** (voir `images/`) :
- **L'eau ne se met pas à niveau.** Dans la scène active, après 30 000 pas (plus de 8 minutes à 60 pas/s), l'eau forme encore un dôme au-dessus du plateau de sable au lieu d'une surface plane (`images/active_30000.png`). L'écoulement limité à un bloc 2 × 2, au hasard, se comporte comme une diffusion lente. Il faudra un mécanisme d'écoulement plus long (par exemple une passe horizontale où l'eau peut parcourir plusieurs cases par pas, toujours par échanges) ou une notion de pression. C'est la principale question soulevée par ce prototype.
- Un talus de sable vertical sous l'eau s'effondre lentement : seule la colonne de bord transporte du sable vers le bas (`images/active_5000_zoom.png`, motif en dents de scie). Le talus finit à 45°.
- La scène du besoin telle que décrite est **immobile** : le creux est stable dès le départ et rien ne bouge (`images/besoin_0.png`). Pour que la démo montre des comportements, il faut une situation de départ qui en provoque, par exemple du sable qui tombe dans l'eau ou un pinceau pour en verser. La page web ajoute ce pinceau.

## Non couvert

- L'état local par pixel (température, humidité…) n'est pas implémenté. Avec une table de transition, l'état local ne peut pas entrer dans l'indice de la table : il faudrait un tableau séparé et une règle calculée.
- La table indexée sur 2 bits par matériau limite ce prototype à 4 matériaux. Avec plus de matériaux, la table grandit (8 bits par cellule donneraient 2^32 états) et il faudra revenir à une règle calculée ou à une table par paire de matériaux.
- Pas de grille par blocs avec mise en sommeil : le saut des blocs inertes en donne une partie du gain, sans suivi supplémentaire.
- Pas de variante GPU à 4 octets par cellule pour comparer la bande passante.
