# Application de test Sandboxer

Une seule application par plateforme qui contient tous les moteurs du simulateur, avec les mêmes scènes, le même pinceau et le même banc de mesure. Suivi : issue [#7](https://github.com/sinikebe/sandboxer/issues/7). Conception : issues [#26](https://github.com/sinikebe/sandboxer/issues/26), [#27](https://github.com/sinikebe/sandboxer/issues/27) et [#28](https://github.com/sinikebe/sandboxer/issues/28).

## Moteurs

Un moteur par modèle physique ; ses variantes sont des réglages (issue [#33](https://github.com/sinikebe/sandboxer/issues/33)).

| Moteur | Modèle | Réglages | Source |
|---|---|---|---|
| `margolus` | blocs de Margolus 2 × 2, table de transitions | `etat` non / oui · `tuiles` non / oui · `surface` non / oui · `niveau` aucun / union / flux | [`../engines/margolus/margolus.cpp`](../engines/margolus/margolus.cpp), règle dans `prototypes/claude/c/sim.h` |
| `pixels` | solveur par pixels avec état local | `niveau` aucun / nappes / vases | [`../engines/pixels/pixels.cpp`](../engines/pixels/pixels.cpp), `../engines/pixels/` |
| `lbm` | Lattice Boltzmann à surface libre, sable en pixels | `cadence` x1 / x2 / x4 · `viscosite` faible / moyenne / forte | [`../engines/lbm/lbm.c`](../engines/lbm/lbm.c), `../engines/lbm/lbm.h` |
| `mpm-biphasique` | eau et sable sur points matériels, contraintes élastoplastiques et traînée | grille physique de 72 × 42 mailles au maximum | [moteur MPM](../engines/mpm/mpm.cpp) |
| `liquidfun` | prototype optionnel, eau en particules LiquidFun et grains de sable rigides à frottement dans Box2D | grille physique de 72 × 42 mailles au maximum | [moteur LiquidFun](../engines/liquidfun/liquidfun.cpp) |
| `tuyaux` | eau peu profonde par tuyaux virtuels, **vue de dessus** : chaque pixel est une colonne (hauteur de sable, profondeur d’eau), le sable s’éboule au-delà de son talus ; conçu pour le GPU (issue [#62](https://github.com/sinikebe/sandboxer/issues/62)) | `gpu` non / oui · `frottement` faible / moyen / fort | [`../engines/pipes/pipes.cpp`](../engines/pipes/pipes.cpp), passes dans [`../engines/pipes/tuyaux.inc`](../engines/pipes/tuyaux.inc) |
| `grille` | eau incompressible sur une grille (vitesses aux faces, transport semi-lagrangien, pression par relaxation rouge-noir corrigée sur quatre grilles plus grossières (multigrille), deux cycles par pas), sable en blocs de Margolus dont les grains posés chassent l’eau ; conçu pour le GPU (issue [#63](https://github.com/sinikebe/sandboxer/issues/63)) | `gpu` non / oui | [`../engines/grid/grid.cpp`](../engines/grid/grid.cpp), passes dans [`../engines/grid/grille.inc`](../engines/grid/grille.inc) |
| `pbf` | eau en particules (Position Based Fluids, calcul entier, pression gardée d’un pas au suivant), sable en blocs de Margolus ; conçu pour le GPU (issue [#64](https://github.com/sinikebe/sandboxer/issues/64)) | `gpu` non / oui · `particule` grosse / fine | [`../engines/pbf/pbf.cpp`](../engines/pbf/pbf.cpp), passes dans [`../engines/pbf/pbf.inc`](../engines/pbf/pbf.inc) et [`../engines/pbf/pbf_grille.inc`](../engines/pbf/pbf_grille.inc) |

Le moteur `principal` (issue #69) est le moteur par défaut : c’est lui que l’application ouvre, et il vient en premier dans le sélecteur et dans les rapports. Il n’a pas de réglage. Il reprend la règle de `margolus` avec l’état local, les tuiles actives, la passe de surface et la mise à niveau par flux, et il donne la même grille que le préréglage `cpp-flux-tuile` tant qu’aucun corps ne bouge dans l’eau (vérifié par `essais/principal.cpp`). Ce qui le distingue aujourd’hui est son coût :

- un corps qui bouge dans l’eau ne consulte que les 2 048 pixels d’eau les plus proches de lui, au lieu de toute la nappe, quand il y trouve de quoi équilibrer son déplacement : une surface libre (l’eau qu’il déplace monte d’abord près de lui, puis la règle et la mise à niveau l’étalent), ou autant de cases quittées que de cases prises (corps qui se déplace sous l’eau sans changer de volume immergé : l’eau passe de l’avant à l’arrière). Exception : un corps profond dont le volume immergé change, ou un corps dans une poche fermée, fait continuer le parcours dans la nappe jusqu’à une surface libre, pour que le niveau reste juste ; de même tant qu’une case quittée resterait une bulle enfermée, sous l’eau ou sous un plafond, parce qu’aucune surface plus haute qu’elle n’a encore été trouvée (une cavité d’air plus basse, à côté, ne peut pas la remplir) ;
- la mise à niveau et la passe de surface relèvent leurs points de départ sur tous les fils, et la grille reste la même quel que soit le nombre de fils.

Les prochains changements du moteur (matériaux décrits par leurs propriétés, chaleur, réactions) se font dans `../engines/principal/principal.cpp` ; `margolus` reste le point de comparaison.

Réglages du moteur `margolus` :

| Réglage | Valeurs | Changement | Effet |
|---|---|---|---|
| `etat` (état local) | `non`, `oui` | à la création du monde | avec : température et humidité suivent chaque pixel ; ne change pas la grille de matériaux |
| `tuiles` (tuiles actives de 32 × 32) | `non`, `oui` | à la création du monde | ne change pas la grille, seulement le coût |
| `surface` (passe de surface, issue #14) | `non`, `oui` | à chaud | l’eau qu’un jet de sable soulève va à la surface du bassin |
| `niveau` (mise à niveau de l’eau, issue #24) | `aucun`, `union` (nappes par union-find, période 4, débit 1/8), `flux` (flux par segments avec inertie, période 8 ou 32 au repos, débit 1/8) | à chaud | l’eau d’une même nappe se met à niveau ; la passe est suspendue quand elle n’a rien déplacé et qu’aucun pixel n’a changé de ligne depuis (une passe de sûreté tous les 64 pas) |

Réglage du moteur `pixels` (issue #44) :

| Réglage | Valeurs | Changement | Effet |
|---|---|---|---|
| `niveau` (mise à niveau de l’eau) | `aucun`, `nappes` (le pixel d’eau de la surface haute saute à la place libre la plus basse de sa nappe, avec sa température et son humidité), `vases` (vases communicants : chaque particule d’un chemin connexe dans l’eau avance d’une case et garde son état) | à chaud | l’eau d’une même nappe se met à niveau, au même débit que `union` de Margolus (période 4, débit 1/8) ; la passe est suspendue tant que rien ne bouge. Avec `aucun`, l’eau ne s’aplanit que par sa surface, très lentement |

Réglages du moteur `lbm` (issue #48) :

| Réglage | Valeurs | Changement | Effet |
|---|---|---|---|
| `cadence` (cadence de l’eau) | `x1`, `x2`, `x4` | à chaud | nombre de pas d’eau calculés par pas de simulation. Le sable tombe d’un pixel par pas, l’eau LBM ne dépasse pas 0,3 pixel par pas d’eau : à `x4` l’eau tombe et s’étale à une vitesse proche de celle du sable, pour un coût multiplié par quatre |
| `viscosite` (viscosité de l’eau) | `faible` (tau 0,6), `moyenne` (1,0), `forte` (2,0) | à chaud | une eau plus visqueuse fait moins de vagues, n’éclabousse pas le plafond et se met à niveau plus vite (barrage 320 × 180 à plat en 3 000 pas avec `moyenne`) ; `faible` donne les vagues les plus vives |

La gravité de l’eau LBM dépend de la hauteur du monde (0,054 / hauteur), pour que la compression au fond d’une colonne haute comme le monde reste à 16 %. L’eau immobile n’est plus calculée : elle s’endort après 256 pas d’eau sans mouvement et se réveille quand du sable ou une goutte bouge près d’elle.

Un réglage « à la création » recharge la scène quand on le change ; un réglage « à chaud » se change pendant la simulation. Les réglages qui touchent la boucle interne (état, tuiles) sont des paramètres de modèle C++ fixés à la création du monde : ils ne coûtent aucun test par bloc.

Les identifiants des sept anciens moteurs sont des préréglages : ils restent valables partout (ligne de commande, rapports). Les préréglages Margolus ont changé (issue #40) : la règle du bloc étale plus vite le sable et l’eau, et tous mettent l’eau à niveau (`claude-margolus` et `cpp-margolus-etat`, qui n’avaient pas de mise à niveau, utilisent `union`). Les préréglages Pixels ont changé aussi (issue #44) : un bloc d’eau ou de sable tombe d’une pièce, sans bandes d’air, et les deux mettent l’eau à niveau (`cpp-pixels`, qui n’avait pas de mise à niveau, utilise `nappes` ; `cpp-vases` garde `vases`, avec une passe beaucoup moins coûteuse). Le préréglage LBM a changé (issue #48) : même grille quel que soit le nombre de fils, sable de Margolus (vol du sable), eau quatre fois plus rapide, plus de film d’eau aux murs ni de points d’air pris sous l’eau.

| Préréglage | Configuration |
|---|---|
| `cpp-pixels` | `pixels` niveau=nappes |
| `cpp-vases` | `pixels` niveau=vases |
| `claude-margolus` | `margolus` etat=non tuiles=non surface=oui niveau=union |
| `cpp-margolus-etat` | `margolus` etat=oui tuiles=oui surface=oui niveau=union |
| `cpp-flux-tuile` | `margolus` etat=oui tuiles=oui surface=oui niveau=flux |
| `claude-pression` | `margolus` etat=non tuiles=non surface=non niveau=union |
| `claude-lbm` | `lbm` cadence=x4 viscosite=forte |

Une configuration s’écrit comme un préréglage (`claude-pression`), un moteur seul (`margolus`, son préréglage par défaut) ou `moteur:reglage=valeur+reglage=valeur` (`margolus:etat=oui+niveau=union`, les réglages absents gardent la valeur du préréglage par défaut).

Le moteur `margolus` utilise la graine de la scène ; les anciens moteurs C++ l’ignoraient (graine 1, celle du banc et des scènes de la coquille).

Chaque moteur est une bibliothèque à part, dans [`engines/`](../engines/README.md) (issue [#72](https://github.com/sinikebe/sandboxer/issues/72)), utilisable dans un jeu sans l’application. Tous exposent le même contrat C, en anglais, [`sandboxer.h`](../engines/include/sandboxer/sandboxer.h) : une liste de réglages, une liste de préréglages, et la création d’un monde à partir d’une valeur par réglage. L’application ne les utilise que par ce contrat ([`moteurs/adaptateur.hpp`](moteurs/adaptateur.hpp)). La liste des moteurs livrés est dans [`moteurs.cmake`](moteurs.cmake) : retirer un moteur revient à retirer sa ligne.

## Calcul sur GPU

Le réglage `gpu` d’un moteur (suivi : issue [#59](https://github.com/sinikebe/sandboxer/issues/59)) fait calculer la simulation par la carte graphique. Il vaut `non` dans tous les préréglages et se change pendant la simulation ; `non` garde le calcul sur le CPU, tel qu’avant.

- Technique : des passes de « fragment shader » qui lisent une texture et écrivent dans une autre, dans un contexte OpenGL hors écran propre aux moteurs ([`../engines/gpu/gpu.cpp`](../engines/gpu/gpu.cpp)). OpenGL ES 3.0 sur Android et Linux (EGL), OpenGL 3.3 sur Windows, WebGL 2 sur le web. Les bibliothèques sont chargées au lancement du premier monde GPU : l’application démarre aussi sur une machine sans OpenGL.
- Si la carte ou le pilote ne convient pas, le bouton revient à `NON`, la ligne d’état en donne la raison et le moteur continue sur le CPU. Dans le rapport du banc, les lignes `gpu=oui` portent alors cette raison à la place des temps et ne comptent pas comme des échecs ; l’en-tête du rapport nomme la carte utilisée.
- Le temps d’un pas mesuré par le banc comprend le calcul de la carte (attente de la fin du rendu), pas seulement l’envoi des commandes.
- `SBX_GPU=non` dans l’environnement force l’indisponibilité.

| Moteur | Sur la carte | Sur le CPU | Résultat |
|---|---|---|---|
| `tuyaux` | tout le pas (débits des tuyaux, hauteurs d’eau et de sable), le pinceau et l’image | rien pendant le calcul | identique au CPU, à l’unité près (calcul entier ; `sandboxer-empreintes --verifier … --gpu`) |
| `grille` | tout le pas (vitesses, pression, transport de l’eau, sable), le pinceau et l’image | rien pendant le calcul ; le déplacement d’un personnage (la grille est relue puis renvoyée) | identique au CPU, à l’unité près (calcul entier ; `sandboxer-empreintes --verifier … --gpu`) |
| `pbf` | tout le pas (particules, grille de recherche dessinée par points, sable) et l’image | l’ajout d’eau au pinceau et le déplacement d’un personnage (les particules sont relues puis renvoyées) | identique au CPU, à l’unité près (calcul entier ; `sandboxer-empreintes --verifier … --gpu`) |


Les trois moteurs `tuyaux`, `grille` et `pbf` ont été écrits pour cette technique : chaque passe calcule une maille à partir de ses voisines, et le texte des passes (fichiers `.inc`, GLSL restreint) est le même pour la carte et pour le CPU, où il est compilé en C++ ([`../engines/gpu/noyau.hpp`](../engines/gpu/noyau.hpp)). Sur CPU ils sont lents, surtout `grille` et `pbf` : c’est le repli, pas l’usage visé.

Les autres moteurs n’ont pas ce réglage : leur portage n’est pas faisable en l’état (parcours dont le résultat dépend de l’ordre, passes globales, calculs en double précision, corps rigides Box2D). Les raisons, moteur par moteur, et ce qu’il faudrait pour y arriver sont dans l’issue [#59](https://github.com/sinikebe/sandboxer/issues/59). Margolus a eu ce réglage le temps d’un essai : son pas de blocs se calcule bien sur la carte, mais ses passes de surface et de mise à niveau suivent des nappes entières et obligent à relire la grille, ce qui le rendait plus lent que le CPU sur téléphone dans tous les cas, et sur PC dès qu’une passe tournait. Il a été retiré (mesures dans #59 et #42, essai d’une mise à niveau locale dans #65).

Pour limiter le coût de ces allers-retours, la relecture ne transporte que les matériaux quand il n’y a pas d’état local (un octet par pixel au lieu de quatre), et seules les lignes que le CPU a modifiées repartent vers la carte.

Avec `surface=non` et `niveau=aucun`, Margolus ne fait aucun aller-retour pendant le calcul : c’est la configuration qui montre le débit de la carte. Avec les passes, chaque relecture attend la carte ; le gain dépend alors de l’appareil et se mesure avec le banc. L’affichage relit la grille une fois par image. Le réglage `tuiles` n’a pas d’effet sur la carte.

## Scènes communes

L’application s’ouvre sur **Confluence**. Le catalogue propose aussi Besoin, Chute de sable, Nuage dense, Barrage, U ouvert, U fermé et Personnages. Chaque moteur reçoit les mêmes matériaux, états initiaux, dimensions, graine et parcours. L’application signale les capacités manquantes. [Catalogue des scènes](moteurs/scenes.cpp)

Dans **Confluence**, un nuage de sable et d’eau tombe sur la rive gauche, un jet de sable tombe dans le gué et un réservoir se déverse depuis la droite. L’humain traverse le gué depuis la gauche et la grenouille fait des allers-retours entre le gué et la rive droite. La libellule décolle à droite du jet et décrit une boucle qui descend jusqu’à la surface du gué. Sous la dalle de roche, deux tubes en U démarrent aux mêmes niveaux. Le passage entre les bras est ouvert à gauche et bouché à droite. On peut ainsi suivre le nivellement et l’étanchéité pendant que la surface évolue. La scène utilise la taille et la graine sélectionnées.

Dans **Personnages**, un humain traverse le gué à pied et revient, une grenouille le franchit par bonds et une libellule suit quatre points dont un à la surface. Le sable porte et bloque les acteurs. L’eau ralentit les déplacements terrestres. La partie immergée de chaque silhouette déplace l’eau et continue d’occuper sa place à l’arrêt. À sa sortie, l’eau reprend la place libérée. Les personnages peuvent se croiser. Une zone qu’ils occupent ensemble déplace l’eau une seule fois. Leurs silhouettes, leur état et leur déplacement suivent la pause, le pas unique, la vitesse et le zoom.

## Sable humide et empreintes

Dans Confluence, observer le bord du gué ou déposer de l’eau sur la rive. Le sable s’assombrit selon la part de ses pores remplie et l’inspecteur donne la saturation en pourcentage. Le moteur débite le stock d’eau libre et transporte l’eau retenue avec le sable. La vitesse d’absorption et l’aspect du front dépendent du modèle et de sa résolution.

Pour voir les empreintes, suivre les pieds de l’humain sur la berge et la réception de la grenouille après un bond. La charge déplace ou tasse le sable sous leurs appuis. Mettre la simulation en pause et avancer d’un pas permet de comparer le relief avant et après le contact. La libellule survole le terrain. Dans Tuyaux, la trace apparaît dans la hauteur des colonnes vues de dessus. Sur les moteurs à maillage grossier, un léger tassement peut rester inférieur à un pixel affiché.

## Utilisation

- Boutons du haut : pause, un pas, vitesse, matériau du pinceau, taille de la grille, mesure.
- Deuxième rangée : moteur. Ensuite, les préréglages du moteur (les anciens moteurs), puis un bouton par réglage : un clic passe à la valeur suivante. Changer « état local » ou « tuiles actives » recharge la scène ; « passe de surface » et « mise à niveau » changent pendant la simulation. Le bouton « Réglages » replie ou déplie ces rangées ; elles sont repliées d’office dans une petite fenêtre (moins de 900 × 560), pour laisser la place à la scène, et le bouton rappelle alors le préréglage en cours. Dernière rangée : scène.
- Clic ou glisser dans la vue : déposer le matériau dans l’air. Molette : zoom. Touches : espace, N, R, M (mise à niveau suivante), G (GPU oui / non), 0, 1, 2.
- Le bas de la fenêtre montre le pixel survolé (matériau, température, humidité) et la version : branche, numéro de build, commit.
- « À propos » affiche la version et le commit (lien vers GitHub), un lien vers la note de mise à jour de la release, et l’historique des commits avec la note de chacun (clic pour la déplier). L’historique est intégré au binaire et se lit hors ligne.
- « Mesurer » compare toutes les combinaisons de réglages de tous les moteurs sur Confluence, quelle que soit la scène affichée. Sur le même décor, avec les mêmes commandes, il mesure le témoin, l’absorption seule, les empreintes seules et les deux interactions ensemble. Il mesure les lignes `gpu=oui` si une carte est disponible et copie le rapport dans le presse-papiers. Pour reproduire la mesure en ligne de commande, utiliser `--matrice --echauffement 100 --mesures 300` avec la taille, la graine et le nombre de fils du rapport. Le bouton affiche « Mesure incomplète » si une ligne manque ou si une mesure échoue. Le rapport reste disponible dans ce cas.

Ligne de commande : `sandboxer [--moteur configuration] [--scene id] [--taille 960X540] [--fils N] [--a-propos] [--version] [--smoke-test]`. Le lanceur ajoute `--donnees`, `--temoin` et `--lanceur`.

## Lanceur (Windows et Linux)

Le lanceur `sandboxer-lanceur` (fichier `sandboxer-lanceur-windows-x86_64.exe` ou `sandboxer-lanceur-linux-x86_64` dans chaque release) se place seul dans un dossier vide. Au premier lancement, il ouvre le sélecteur de version ; ensuite il lance directement la dernière version confirmée, sans accès réseau.

- Le sélecteur (bouton « Versions » dans l’application, ou `sandboxer-lanceur --choisir`) lit la liste des releases à son ouverture, groupée par branche : main, dev, puis les autres. « Rechercher une mise à jour » relit la liste.
- Chaque version est téléchargée dans `versions/<branche>-<build>/` et vérifiée par son SHA-256 (fichier `manifeste.json` de la release). Ses rapports de mesure vont dans `donnees/<branche>-<build>/rapports/`, qui reste quand la version est retirée.
- Une version choisie est « à l’essai » jusqu’à ce qu’elle affiche sa première image ; si elle ne démarre pas en 30 secondes, le lanceur revient à la précédente.
- Les boutons − et + règlent le nombre d’anciennes versions gardées (5 par défaut) ; la moins récemment utilisée est retirée en premier.
- Quand une release annonce un lanceur plus récent (champ `lanceur` du manifeste), le nouveau lanceur est téléchargé à côté de l’ancien et mis en place par l’application, une fois l’ancien fermé.

Sous Linux, l’application et le lanceur utilisent la SDL2 du système (paquet `libsdl2-2.0-0`) et `curl` pour les téléchargements.

## Version web

Chaque release est aussi publiée sur le site GitHub Pages du dépôt, à l’adresse `/<branche>/<build>/` ; `/<branche>/` ouvre la dernière version de la branche, et la racine ouvre `main`, sinon `dev`, sinon la branche par défaut. Le bouton « Versions » de l’application web ouvre `/versions/`, la liste de toutes les versions publiées par branche, avec un lien vers la note de mise à jour de chacune. Le site est reconstruit à chaque release par `outils/site.py`.

## Android

Le fichier `sandboxer-android.apk` de chaque release est l’application de test pour Android 7.0 ou plus récent (ARM 64 bits ou x86-64), identifiant `fr.sandboxer.application`. Elle s’installe à côté des anciens APK de prototypes. Le bouton « Versions » ouvre la liste des releases par branche : choisir une version la télécharge, vérifie son SHA-256 et la confie à l’installeur d’Android, qui demande une confirmation. Tous les APK portent le même `versionCode`, pour que revenir à une version plus ancienne reste une simple mise à jour, sans désinstaller. Les APK déjà utilisés sont gardés dans l’application selon le même réglage que le lanceur.

Les APK sont signés par une clé privée gardée dans les secrets de l’intégration continue (`ANDROID_KEYSTORE_B64`, `ANDROID_KEYSTORE_PASSWORD`, `ANDROID_KEY_ALIAS`). Sans ces secrets, l’APK est construit pour vérification mais n’est pas publié. Construire en local : `application/android/prepare-sdl.sh`, puis `./gradlew :app:assembleRelease` dans `application/android` (signé alors avec la clé de débogage locale, qui ne peut pas mettre à jour un APK publié).

## Banc de mesure

`sandboxer-banc` mesure par défaut chaque préréglage sur Confluence en 960 × 540, avec la graine 1, 200 pas d’échauffement et 1 000 pas mesurés hors rendu. Il donne la médiane, le 95e percentile et la moyenne du temps par pas ainsi que l’empreinte finale de la grille.

```sh
sandboxer-banc [--largeur 960] [--hauteur 540] [--echauffement 200] [--mesures 1000] \
               [--scenes confluence] [--matrice | --moteurs claude-margolus,margolus:etat=oui+niveau=union] \
               [--interactions temoin,absorption,empreintes,absorption+empreintes] [--fils N] [--graine 1] [--liste]
```

`--matrice` mesure toutes les combinaisons de réglages de tous les moteurs. Le nombre de lignes dépend des moteurs et des réglages proposés dans le build. Les moteurs à maillage grossier indiquent leur résolution physique. Chaque ligne du rapport donne la configuration, ses réglages en clair, les temps et l’empreinte ; l’en-tête donne les paramètres numériques des passes. Le rapport se termine par un contrôle de couverture : le banc compare les lignes produites aux lignes attendues (configuration × scène × interactions) et échoue s’il en manque une. Une combinaison impossible à une taille donnée garde sa ligne, avec sa raison. `--liste` donne les préréglages, les moteurs, leurs réglages et toutes les combinaisons.

L’option `--scenes` remplace la sélection par défaut. Utiliser `--scenes chute,nuage` pour comparer un ancien relevé, `--scenes confluence-temoin,confluence` pour mesurer le coût des trois personnages dans le même décor, ou `--scenes personnages-temoin,personnages` pour le mesurer sur la berge. Pour comparer les anciens relevés, sélectionner aussi `--interactions temoin`. Sur Tuyaux, les personnages suivent un parcours en vue de dessus. Leurs appuis portent sur les colonnes de sable traversées.

Les colonnes d’eau libre et d’eau retenue sont relevées avant et après la période chronométrée. Leur somme doit rester constante. Les quantités utilisent les unités natives de chaque moteur. La colonne « segments d’appui » compte les contacts acceptés sur le sable pendant les pas mesurés. Un sol déjà tassé peut soutenir un pied sans se déformer davantage. Le travail reçu par le terrain et les quatre variations d’énergie du mouillage sont relevés hors chronométrage.

## Empreintes des préréglages

`sandboxer-empreintes --verifier essais/empreintes-reference.tsv` rejoue les 1 305 simulations du fichier de référence (dont `tuyaux`, `grille-fluide` et `pbf-particules`). Il signale chaque cas manquant ou dupliqué et chaque différence d’empreinte. Les références proviennent des préréglages déterministes et de quatre configurations avec un mode coupé. Elles couvrent huit scènes (les deux scènes avec personnages demandent un moteur qui sait faire de la place aux corps), trois tailles (201 × 113, 320 × 180 et 960 × 540), 1, 2 et 4 fils et 400 pas. Les scénarios comprennent la simulation libre, des dépôts au pinceau et la remise en marche de la mise à niveau de l’eau. Chaque ligne porte l’empreinte des matériaux et celle de l’état (température et humidité de chaque pixel). `--ecrire` produit ces lignes pour les configurations données.

## Vérification de régression

`sandboxer-regression` rejoue sans fenêtre le défaut de l’issue [#14](https://github.com/sinikebe/sandboxer/issues/14) : scène `chute`, un dépôt de sable par pas au-dessus du bassin pendant 750 pas, puis 500 pas de repos. Il échoue si de l’eau monte dans le tiers supérieur du monde le long du jet, si la surface du bassin n’est plus plane (relief de plus d’un douzième de la hauteur), ou si la quantité d’eau change : le nombre de cellules d’eau, ou, pour un moteur qui en donne une (LBM ou LiquidFun), la masse exacte en unités entières, comparée au début, à la fin du versement et à la fin du repos. La variable d’environnement `SBX_LBM_FUITE=n` retire `n` unités de masse par pas au moteur LBM pour vérifier que ce contrôle échoue bien ; l’intégration continue le fait. Il donne aussi le temps moyen d’un pas pendant le versement. `--vitesse` reproduit la vitesse de lecture de la coquille (un dépôt par image, `0.5` : deux dépôts par pas, `4` : un dépôt tous les 4 pas) et `--x` déplace le jet. L’intégration continue le lance à 960 × 540, à 320 × 180 et à 1920 × 1080, où le pinceau plus large verse un jet épais.

Les essais *Tour* et *Barrage* se déroulent en 480 × 270. La plus grande marche du tas doit descendre à deux mailles en 1 000 pas, et le niveau du barrage à deux mailles sur toute sa largeur en 1 500 pas. Pour les moteurs à grille grossière, un matériau occupe une maille dès qu’il couvre la moitié de sa surface. Pour les moteurs cellulaires, une maille correspond à un pixel. Le rapport donne aussi la marche ou l’écart brut en pixels et, pour le barrage, le nombre de colonnes visibles en eau. Le contrôle de matière porte sur la quantité exacte lorsqu’elle est fournie par le moteur. Le délai du barrage reste indicatif pour LBM.

```sh
sandboxer-regression [--largeur 960] [--hauteur 540] [--pas 750] [--repos 500] [--vitesse 1] [--x 736]
                     [--moteurs configuration,configuration] [--fils N] [--images prefixe]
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
