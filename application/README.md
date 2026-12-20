# Application de test Sandboxer

L’application de test utilise le moteur `principal` sur Windows, Linux, Android et le Web. Elle permet d’observer une interaction, puis de mesurer son coût dans la même scène. [Suivi de l’application](https://github.com/sinikebe/sandboxer/issues/7)

## Moteur principal

Le moteur simule les matériaux par blocs de 2 × 2 pixels. Il suit l’état de chaque cellule, les tuiles actives, la surface de l’eau et sa mise à niveau par flux. Les tests de non-régression couvrent notamment ces deux optimisations historiques.

- un corps qui bouge dans l’eau ne consulte que les 2 048 pixels d’eau les plus proches de lui, au lieu de toute la nappe, quand il y trouve de quoi équilibrer son déplacement : une surface libre (l’eau qu’il déplace monte d’abord près de lui, puis la règle et la mise à niveau l’étalent), ou autant de cases quittées que de cases prises (corps qui se déplace sous l’eau sans changer de volume immergé : l’eau passe de l’avant à l’arrière). Exception : un corps profond dont le volume immergé change, ou un corps dans une poche fermée, fait continuer le parcours dans la nappe jusqu’à une surface libre, pour que le niveau reste juste ; de même tant qu’une case quittée resterait une bulle enfermée, sous l’eau ou sous un plafond, parce qu’aucune surface plus haute qu’elle n’a encore été trouvée (une cavité d’air plus basse, à côté, ne peut pas la remplir) ;
- la mise à niveau et la passe de surface relèvent leurs points de départ sur tous les fils, et la grille reste la même quel que soit le nombre de fils.

Le catalogue complet des douze moteurs, leurs réglages et le banc qui les compare sont conservés dans la branche `archive`. Les bibliothèques du SDK restent utilisables séparément. [Application archivée](https://github.com/sinikebe/sandboxer/tree/archive/application) · [SDK](../engines/README.md) · [Choix du moteur](https://github.com/sinikebe/sandboxer/issues/68)

## Scènes communes

L’application s’ouvre sur **Confluence**. Le catalogue propose aussi Besoin, Chute de sable, Nuage dense, Barrage, U ouvert, U fermé et Personnages. Les fonctionnalités partagent les mêmes matériaux, états initiaux, dimensions, graine et parcours. [Catalogue des scènes](moteurs/scenes.cpp)

Dans **Confluence**, un nuage de sable et d’eau tombe sur la rive gauche, un jet de sable tombe dans le gué et un réservoir se déverse depuis la droite. L’humain traverse le gué depuis la gauche et la grenouille fait des allers-retours entre le gué et la rive droite. La libellule décolle à droite du jet et décrit une boucle qui descend jusqu’à la surface du gué. Sous la dalle de roche, deux tubes en U démarrent aux mêmes niveaux. Le passage entre les bras est ouvert à gauche et bouché à droite. On peut ainsi suivre le nivellement et l’étanchéité pendant que la surface évolue. La scène utilise la taille et la graine sélectionnées.

Dans **Personnages**, un humain traverse le gué à pied et revient, une grenouille le franchit par bonds et une libellule suit quatre points dont un à la surface. Le sable porte et bloque les acteurs. L’eau ralentit les déplacements terrestres. La partie immergée de chaque silhouette déplace l’eau et continue d’occuper sa place à l’arrêt. À sa sortie, l’eau reprend la place libérée. Les personnages peuvent se croiser. Une zone qu’ils occupent ensemble déplace l’eau une seule fois. Leurs silhouettes, leur état et leur déplacement suivent la pause, le pas unique, la vitesse et le zoom.

## Sable humide et empreintes

Activer **Absorption** dans Confluence, observer le bord du gué ou déposer de l’eau sur la rive. Le sable s’assombrit selon la part de ses pores remplie et l’inspecteur donne la saturation en pourcentage. Le moteur débite le stock d’eau libre et transporte l’eau retenue avec le sable.

Activer **Empreintes** et suivre les pieds de l’humain sur la berge et la réception de la grenouille après un bond. La charge déplace ou tasse le sable sous leurs appuis. Mettre la simulation en pause et avancer d’un pas permet de comparer le relief avant et après le contact. La libellule survole le terrain.

Activer **Cycle eau (C)** sur Confluence. Zoomer sur la rive gauche pour suivre le séchage du sable préhumide, puis au-dessus du gué à droite pour voir la vapeur du front humide se condenser. La brume en suspension apparaît en gris clair et les gouttes en chute en bleu. Le liseré turquoise signale un film liquide déposé. Survoler un pixel affiche sa température en °C, son humidité relative (HR) et son condensat en fractions de pixel d’eau, ou la saturation de ses pores pour le sable. La pause et le pas unique permettent de suivre une goutte. La pluie utilise les réserves de la scène. Les bords de Confluence sont fermés.

Ouvrir **Réglages** et cliquer sur **Climat** pour passer de **Pixel** à **Zone 8 × 8** puis **Zone 16 × 16**. Le changement recharge la scène. Les zones mélangent l’air qui communique par les côtés tous les 16 pas. Une paroi coupe le mélange. Lorsqu’un corps pousse de l’air, la surpression se répartit dans les espaces voisins accessibles. Un piston étanche continue de comprimer l’air devant lui. L’humidité excédentaire forme d’abord de la brume. Quand la brume persiste et devient assez dense, des gouttes commencent à tomber. La rosée, l’évaporation et le contact avec le sol restent locaux. Les stocks de chaque pixel restent disponibles dans l’inspecteur.

Trois scènes activent le cycle à leur ouverture. Dans **Survol sec**, suivre la libellule dans un air stable. Dans **Paroi froide**, regarder où la rosée se dépose sur le panneau. Dans **Averse**, l’air chargé en vapeur surplombe un sol sec. Comparer le délai entre la formation de la brume et l’arrivée de la pluie au sol.

## Utilisation

- Boutons du haut : pause, un pas, vitesse, matériau du pinceau, taille de la grille, mesure.
- Les trois boutons **Absorption (A)**, **Empreintes (E)** et **Cycle eau (C)** sont indépendants. L’application démarre en mode témoin, avec les trois réglages coupés. Chaque bascule relance la scène avec la même graine, ce qui permet de rejouer le témoin. Le choix reste actif quand on change de scène.
- Cliquer ou glisser dans la vue dépose le matériau choisi. La molette règle le zoom. Espace met en pause et N avance d’un pas.
- Le bas de la fenêtre montre le pixel survolé (matériau, température, humidité) et la version : branche, numéro de build, commit.
- « À propos » affiche la version et le commit (lien vers GitHub), un lien vers la note de mise à jour de la release, et l’historique des commits avec la note de chacun (clic pour la déplier). L’historique est intégré au binaire et se lit hors ligne.
- Dans **Réglages**, le bouton **Poses** permet de choisir **Référence** ou **Locales**. Si un corps enferme entièrement une poche de gaz, le calcul local peut refuser la pose plus tôt. Les deux modes doivent accepter les mêmes mouvements et produire la même simulation pour un climat donné. L’application démarre avec le climat au pixel et les poses de référence.
- **Mesurer** rejoue Confluence avec les huit combinaisons d’interactions pour chacun des trois climats et des deux modes de pose, soit **48 mesures**, quelle que soit la scène ou la sélection affichée. Les deux poses d’un même climat se suivent. Le banc fait varier l’ordre des essais pour limiter l’effet de la chauffe. Le rapport est copié dans le presse-papiers. Pour reproduire la mesure en ligne de commande, utiliser `--echauffement 100 --mesures 300` avec la taille, la graine et le nombre de fils du rapport. En cas d’échec, le rapport indique les lignes concernées.

Le bouton **Banc climat** mesure le cycle de l’eau seul en air sec, dans un petit bassin qui s’évapore et sous une pluie généralisée. Il compare les trois climats et les deux modes de pose sur neuf cas, soit **54 mesures**. Il conserve la largeur de 192 pixels et porte la hauteur de 192 à 768 puis 3 072 pixels. Le bassin garde ainsi les mêmes voisins et les mêmes tirages. Le rapport donne le p95, la moyenne des tuiles dont le moteur vérifie l’équilibre ou calcule les échanges à chaque pas et la mémoire résidente de tout le processus sur Android, Linux et Windows. Une empreinte du climat dans la fenêtre de 128 × 128 pixels autour du bassin et les bilans vérifient que le bassin évolue de la même façon. La commande `sandboxer-banc --echelle-cycle --fils 1 --echauffement 100 --mesures 300` reproduit le protocole sur un fil.

Ligne de commande : `sandboxer [--moteur principal] [--scene id] [--taille 960X540] [--fils N] [--a-propos] [--version] [--smoke-test]`. Le lanceur ajoute `--donnees`, `--temoin` et `--lanceur`.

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

`sandboxer-banc` mesure par défaut les 48 combinaisons du moteur principal sur Confluence en 960 × 540, avec la graine 1, 200 pas d’échauffement et 1 000 pas mesurés hors rendu. Il donne la médiane, le 95e percentile et la moyenne du temps par pas ainsi que l’empreinte finale de la grille.

```sh
sandboxer-banc [--largeur 960] [--hauteur 540] [--echauffement 200] [--mesures 1000] \
               [--scenes confluence] [--matrice | --moteurs principal] \
               [--interactions temoin,cycle-eau,absorption+empreintes+cycle-eau] [--fils N] [--graine 1] [--liste]
```

`--liste` affiche le moteur, ses réglages disponibles, les scènes et les noms acceptés par `--interactions`. Sans filtre, la CLI et le bouton produisent les mêmes 48 lignes à protocole identique. `--matrice` reste disponible pour les scripts. Le rapport donne l’empreinte, les temps par pas et le nombre de lignes attendues ou manquantes. La CLI renvoie un code d’échec pour une mesure manquante ou en erreur.

Pour ne mesurer qu’un réglage, utiliser par exemple `--moteurs principal:climat=zone8+poses=locales`. Un réglage omis reprend sa valeur par défaut (`climat=pixel` ou `poses=reference`). Le préréglage `--moteurs principal` sélectionne cette seule référence.

L’option `--scenes` remplace la sélection par défaut. Utiliser `--scenes chute,nuage` pour comparer un ancien relevé, `--scenes confluence-temoin,confluence` pour mesurer le coût des trois personnages dans le même décor, ou `--scenes personnages-temoin,personnages` pour le mesurer sur la berge. Pour comparer les anciens relevés, sélectionner aussi `--interactions temoin`.

Pour comparer le coût du cycle sur appareil, activer C et observer Confluence, puis utiliser **Mesurer**. Apparier chaque ligne à celle qui a les mêmes réglages de climat, de pose, d’absorption et d’empreintes. Les colonnes d’évaporation depuis l’eau libre, les pores et les gouttes, de condensation, de rosée et de pluie déposée mesurent les transferts bruts pendant la fenêtre chronométrée. La rosée fait partie de la condensation. Les colonnes de vapeur, de condensat et d’air sec donnent les stocks au début et à la fin de cette fenêtre. Le bilan du cycle suit la chaleur des matériaux, le changement de phase, le mouillage des pores et l’énergie mécanique de l’eau. Le travail total du pied sur le terrain se lit dans « travail des appuis ». Lorsqu’un pied soulève du sable sec, la pesanteur du grain relève des appuis et la chaleur transmise figure aussi dans le bilan du cycle. Additionner les deux bilans compterait cette chaleur deux fois. [Mesures sur appareil](https://github.com/sinikebe/sandboxer/issues/42)

Les colonnes d’eau libre et d’eau retenue sont relevées avant et après la période chronométrée. Avec le cycle actif, la somme inclut la vapeur et le condensat en suspension. Une enceinte fermée conserve exactement cette quantité et sa masse d’air sec. Une cellule pleine contient 64 unités d’eau. La colonne « segments d’appui » compte les contacts acceptés sur le sable pendant les pas mesurés. Un sol déjà tassé peut soutenir un pied sans se déformer davantage. Le travail reçu par le terrain et les quatre variations d’énergie du mouillage sont relevés hors chronométrage.

## Outils de non-régression du SDK

Ces outils conservent les références du catalogue historique et vérifient la compatibilité des bibliothèques.

### Empreintes des préréglages

`sandboxer-empreintes --verifier essais/empreintes-reference.tsv` rejoue les simulations du fichier de référence (dont `tuyaux`, `grille-fluide` et `pbf-particules`). Il signale chaque cas manquant ou dupliqué et chaque différence d’empreinte. Les références proviennent des préréglages déterministes et de quatre configurations avec un mode coupé. Elles couvrent huit scènes (les deux scènes avec personnages demandent un moteur qui sait faire de la place aux corps), trois tailles (201 × 113, 320 × 180 et 960 × 540), 1, 2 et 4 fils et 400 pas. Les scénarios comprennent la simulation libre, des dépôts au pinceau et la remise en marche de la mise à niveau de l’eau. Chaque ligne porte l’empreinte des matériaux et celle de l’état (température et humidité de chaque pixel). `--ecrire` produit ces lignes pour les configurations données.

### Vérification de régression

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
