# Application de test unique et mise à jour automatique

Conception, pas encore d’implémentation : ce document doit être relu avant de lancer quoi que ce soit. Les points marqués **À décider** attendent le choix de Rodrigue ; la recommandation est indiquée à chaque fois.

## Décisions prises

Décisions de Rodrigue du 30/11/2026 :

- **Tout va sur la branche `conception`** pour l’instant, puisqu’on est encore en recherche. Pas de branche d’intégration.
- **Chaque push sur `conception` construit une nouvelle version** de l’application.
- **L’application affiche sa version et le hash de son commit, l’historique des commits, et un lien vers une note de mise à jour.** Cette note explique, pour chaque commit, en langage simple, ce qui a changé et à quoi s’attendre. Voir [Version, historique et notes de mise à jour](#version-historique-et-notes-de-mise-à-jour).
- **La note de chaque commit s’écrit dans le message de commit**, sous le titre, avec les rubriques « Ce qui change » et « À quoi s’attendre ».
- **Un push qui ne modifie que des documents publie quand même une version.**
- **Le lanceur permet de choisir n’importe quelle version publiée**, pour comparer deux versions entre elles. Voir [Choisir et comparer des versions](#choisir-et-comparer-des-versions).

## Besoin

Tester facilement toutes les implémentations du simulateur. Aujourd’hui, chaque moteur produit son propre exécutable Windows, son archive Linux et son APK, répartis sur deux branches et dans les dossiers `dist/` ou `bin/`. On veut à la place :

- un seul binaire par plateforme (Windows, Android, plus tard Linux et le web) qui contient toutes les implémentations ;
- une mise à jour simple : l’application voit qu’une nouvelle version existe et se remplace elle-même ;
- une liste de moteurs variable : on doit pouvoir ajouter ou retirer un moteur (par exemple « C++ pixels » ou LBM) sans toucher au reste.

## Inventaire au 30/11/2026

| Moteur | Où | Langage | Coquille actuelle | Plateformes livrées |
|---|---|---|---|---|
| C++ pixels (« Sable et eau ») | `prototype/vases-et-margolus` : `implementations/cpp-sdl2` | C++17 | SDL2 + `demo/app.hpp` | Windows, Linux, Android |
| C++ Margolus + état local + tuiles | idem : `implementations/margolus-etat` | C++17 | SDL2 + `demo/app.hpp` | Windows, Linux, Android |
| C++ vases communicants | idem : `implementations/vases-communicants` | C++17 | SDL2 + `demo/app.hpp` | Windows, Linux, Android |
| Claude Margolus | `conception` : `prototypes/claude` | C | Win32 + Direct3D 11 (calcul GPU), page WebGPU | Windows, web |
| Claude Margolus + pression | `conception` : `prototypes/claude-pression` | C | banc en ligne de commande | Android seulement (via claude-android) |
| Claude LBM | `conception` : `prototypes/claude-lbm` | C | banc en ligne de commande | Android seulement (via claude-android) |

Deux regroupements existent déjà sur Android : l’APK « Trois simulations » (les trois moteurs C++, Gradle + NDK + SDL2) et l’APK `claude-android` (les trois moteurs Claude, Java + JNI, construit sans NDK). Les deux ont déjà un sélecteur de moteur et une interface commune de fait (`demo/app.hpp` côté C++, `jni/moteurs.h` côté Claude). La conception part de ces deux acquis.

Le dépôt est public et n’a encore ni release GitHub ni intégration continue.

## Architecture

### Options

**A. Une application, tous les moteurs liés dedans, sélecteur de moteur.** Chaque plateforme a un seul binaire. Les moteurs sont compilés dans l’application et inscrits dans un registre. La mise à jour remplace le binaire entier.

- Pour : un seul fichier à installer et à mettre à jour ; mêmes scènes, même interface et mêmes mesures pour tous les moteurs, donc des comparaisons justes ; c’est ce que font déjà les deux APK regroupés. Le binaire reste petit (quelques Mo).
- Contre : changer un moteur oblige à reconstruire et republier toute l’application, ce que l’intégration continue fait sans effort.

**B. Un lanceur et des modules de moteur téléchargés à part** (DLL sous Windows, `.so` sous Android). Le lanceur met à jour chaque moteur séparément.

- Pour : mises à jour plus fines.
- Contre : il faut une interface binaire stable entre lanceur et modules, une gestion de versions croisées, et charger du code natif téléchargé est fragile sur Android (restrictions d’exécution depuis Android 10, règles du Play Store).

**C. Un lanceur qui télécharge et lance les binaires existants.** Il garde les exécutables et APK actuels.

- Pour : presque rien à changer dans les moteurs.
- Contre : on garde N binaires ; sur Android chaque APK demande sa propre installation et sa propre confirmation, ce qui ne règle pas le problème.

**À décider. Recommandation : A.** Le gain de B ne compense pas sa complexité pour une application de test ; C ne répond pas au besoin.

### Vue d’ensemble (option A)

```mermaid
flowchart LR
  subgraph App["Application Sandboxer (un binaire par plateforme)"]
    UI["Coquille commune<br/>fenêtre, pinceau, scènes,<br/>lecture/pause, mesures"]
    REG["Registre des moteurs"]
    MAJ["Module de mise à jour"]
    UI --> REG
    REG --> M1["C++ pixels"]
    REG --> M2["C++ Margolus état"]
    REG --> M3["C++ vases"]
    REG --> M4["Claude Margolus"]
    REG --> M5["Claude pression"]
    REG --> M6["Claude LBM"]
  end
  CI["GitHub Actions<br/>construit Windows, Android, Linux"] --> REL["GitHub Releases<br/>sinikebe/sandboxer"]
  MAJ -- "vérifie, télécharge" --> REL
```

## Interface commune des moteurs

Une interface en C, pour que les moteurs C (Claude) et C++ s’y branchent sans adaptation lourde. Elle généralise `jni/moteurs.h` et ce que `demo/app.hpp` attend d’un monde.

```c
/* sandboxer_moteur.h (esquisse) */
typedef struct SbxMoteur {
    const char *id;          /* "claude-margolus", "cpp-vases"... stable, sert aux réglages et aux rapports */
    const char *nom;         /* affiché dans le sélecteur */
    const char *version;     /* commit source du moteur */
    unsigned capacites;      /* SBX_ETAT_LOCAL, SBX_GPU, SBX_EMPREINTE... */
    const char *const *scenes;   /* scènes propres au moteur, en plus des scènes communes */

    void *(*creer)(int largeur, int hauteur, const SbxScene *scene);
    void  (*detruire)(void *monde);
    void  (*avancer)(void *monde, int pas);
    void  (*peindre)(void *monde, int x, int y, int rayon, int materiau);
    void  (*couleurs)(void *monde, uint32_t *rgba);          /* rendu CPU vers un tampon */
    /* facultatifs (NULL si absent) */
    int   (*inspecter)(void *monde, int x, int y, SbxPixel *info); /* matériau, température, humidité */
    uint32_t (*empreinte)(void *monde);                      /* somme de contrôle pour comparer au PC */
    void  (*statistique)(void *monde, char *texte, int taille);
    void  (*option)(void *monde, const char *nom, int valeur);    /* mode du moteur, ex. vases on/off */
} SbxMoteur;
```

Points à noter :

- Le monde passe par un pointeur opaque. Les moteurs Claude, écrits avec un état global, recevront un petit adaptateur ; un seul monde actif à la fois suffit au départ.
- Les matériaux du pinceau sont communs (air, eau, sable, roche). Un moteur qui ne gère pas un matériau l’ignore (LBM : sable seulement).
- **Scènes communes** : une scène est décrite par une image de matériaux (air, eau, sable, roche) que chaque moteur charge. Les scènes « besoin », « nuage actif » et « barrage » deviennent ainsi identiques pour tous, ce qui rend les comparaisons directes. Les scènes propres à un moteur restent possibles.
- **Registre** : chaque dossier de moteur exporte un seul symbole `SbxMoteur`. La liste des moteurs compilés tient dans un fichier (`moteurs.cmake`). Retirer LBM ou C++ pixels revient à retirer une ligne ; leur code peut rester dans le dépôt sans être livré. Un moteur peut aussi être marqué « expérimental » dans le sélecteur.

### Moteurs GPU

Claude Margolus calcule sur le GPU sous Windows (Direct3D 11) et dans le navigateur (WebGPU). Une interface de rendu par tampon CPU ne couvre pas ce cas.

- **Option 1 : moteurs CPU d’abord.** La version 1 intègre la version CPU de Claude Margolus (`c/sim.h`, déjà utilisée sur Android). Le chemin GPU vient ensuite, comme capacité `SBX_GPU` : la coquille fournit au moteur le périphérique Direct3D 11 de son rendu (SDL2 le donne avec `SDL_RenderGetD3D11Device`) et le moteur dessine directement dans la texture affichée.
- **Option 2 : GPU dès la version 1.** Plus fidèle aux mesures Windows déjà faites, mais retarde la première livraison.

**À décider. Recommandation : option 1**, avec le chemin GPU comme deuxième étape.

## Coquille commune

**Options :** une coquille SDL2 unique pour toutes les plateformes, ou garder des coquilles natives (Win32/Direct3D, Java/Android).

**Recommandation : SDL2**, en partant de `implementations/demo/app.hpp`. Elle tourne déjà sous Windows, Linux et Android, avec contrôles tactiles, pinceau, lecture/pause, pas à pas, vitesse, zoom et inspection d’un pixel. Les coquilles Win32 et Java de Claude disparaissent ; leurs fonctions utiles (bouton « Mesurer », empreinte, compteur de ms par pas) passent dans la coquille commune.

Fonctions utiles pour les tests, à ajouter :

- afficher en permanence le moteur, la version de l’application et le temps de calcul par pas ;
- un mode « Mesurer » qui lance chaque moteur sur les scènes communes et produit un petit rapport texte à copier (appareil, moteur, scène, ms par pas, empreinte), pour renvoyer les chiffres sans recopier à la main ;
- plus tard, si utile : deux moteurs côte à côte sur la même scène.

## Construction et canal de mise à jour

### Regrouper le code

Les moteurs vivent sur deux branches (`conception` pour `prototypes/`, `prototype/vases-et-margolus` pour `implementations/`). L’application les compile ensemble, donc ils doivent être dans un même arbre.

**Décidé : tout va sur `conception`.** Le dossier `implementations/` de `prototype/vases-et-margolus` est fusionné dans `conception`, à côté de `prototypes/`. L’application et son workflow vivent aussi sur `conception`. On pourra séparer plus tard, quand la recherche sera terminée.

### Construction : un seul CMake

Un `CMakeLists.txt` racine pour l’application, déjà le format utilisé par le NDK Android :

- Windows : clang llvm-mingw en compilation croisée depuis Linux (comme aujourd’hui) ou MSVC sur un exécuteur Windows ; exécutable statique unique.
- Android : Gradle + NDK + SDL2, d’après le projet `implementations/android`. L’intégration continue a accès au NDK, ce qui lève la limite du conteneur cloud qui a obligé `claude-android` à se construire sans NDK ni OpenMP.
- Linux : binaire ou AppImage.

### Intégration continue et releases

Un workflow GitHub Actions construit les trois plateformes, lance les tests de chaque moteur et publie une release GitHub sur `sinikebe/sandboxer`. Le dépôt étant public, l’application télécharge sans jeton (limite de 60 requêtes par heure et par adresse IP pour l’API, largement suffisante).

Chaque release contient :

| Fichier | Contenu |
|---|---|
| `sandboxer-windows-x86_64.exe` | application Windows |
| `sandboxer-android.apk` | application Android (ARM64 et x86-64) |
| `sandboxer-linux-x86_64.AppImage` | application Linux (si retenue) |
| `manifeste.json` | numéro de build, commit, liste des moteurs et leurs commits, SHA-256 de chaque fichier |
| `historique.json` | commits de `conception` avec leur note en langage simple (voir plus bas) |

**Décidé : chaque push sur `conception` publie une version.** Le workflow se déclenche sur tout push vers `conception`, construit, teste et publie une release étiquetée `build-<numéro>`. Un seul canal : la dernière release est toujours la version proposée.

- Plusieurs personnes et agents poussent sur `conception`. Le workflow utilise un groupe de concurrence : si deux pushs arrivent coup sur coup, seule la construction du plus récent va au bout, et ses notes couvrent tous les commits depuis la release précédente.
- **Décidé :** un push qui ne touche que des documents produit quand même une version, avec les mêmes moteurs. Son historique et sa note le disent.
- Si la construction ou les tests échouent, aucune release n’est publiée et l’application continue de proposer la précédente.

Une fois les releases en place, les binaires n’ont plus besoin d’être commités dans `dist/` et `bin/` ; ces dossiers pourront être retirés.

### Versions

- Numéro de build entier et croissant : le numéro d’exécution du workflow. Il sert à comparer les versions et devient le `versionCode` Android, qui doit de toute façon être un entier croissant.
- Nom affiché : `0.<build> (<commit court>)`, par exemple `0.42 (1d35558)`.
- Chaque moteur affiche le commit de son dossier source, pour savoir quelle version d’un moteur a produit une mesure.

### Version, historique et notes de mise à jour

L’application affiche, dans un écran « À propos / Mises à jour » toujours accessible :

1. **Sa version et le hash de son commit**, par exemple `0.42 (1d35558)`. Le hash est un lien vers le commit sur GitHub. Ces deux informations sont aussi visibles en permanence dans un coin de l’écran, pour qu’une capture ou une mesure dise toujours de quelle version elle vient.
2. **L’historique des commits** : la liste des commits de `conception` jusqu’à la version installée, du plus récent au plus ancien. Chaque ligne donne le numéro de build qui l’a publié, le hash court, la date, l’auteur, le titre, et la note en langage simple dépliable.
3. **Le lien vers la note de mise à jour** de la version : la page de la release GitHub, qui reprend les notes de tous les commits qu’elle contient.

Quand une nouvelle version existe, le bandeau de mise à jour montre **ce qui changera** : les notes des commits entre la version installée et la nouvelle, avant que Rodrigue ne clique sur « Mettre à jour ».

**Contenu d’une note.** Pour chaque commit, deux rubriques courtes, écrites pour un testeur et non pour un développeur :

- **Ce qui change** : ce qui est différent pour la personne qui teste (nouveau moteur, comportement de l’eau, nouvelle scène, correction).
- **À quoi s’attendre** : ce qu’il faut regarder ou essayer, et les limites connues (par exemple « l’eau se met à niveau en quelques secondes dans la scène barrage ; le sable peut encore flotter au bord droit »).

Exemple :

> **Build 43 · a1b2c3d · Margolus + pression**
> Ce qui change : l’eau ne reste plus en escalier dans le creux, elle se met à niveau.
> À quoi s’attendre : dans la scène « besoin », la surface devient plate en 2 à 3 secondes. Environ 15 % plus lent que Margolus seul.

**Où écrire la note — décidé : dans le message de commit**, sous le titre, avec deux rubriques repérables :

```
Prototype Claude : Margolus + passe de pression

Ce qui change : l’eau ne reste plus en escalier dans le creux, elle se met à niveau.
À quoi s’attendre : dans la scène « besoin », la surface devient plate en 2 à 3 s.
Environ 15 % plus lent que Margolus seul.
```

La note voyage avec le commit, ne crée pas de conflit entre contributeurs, et chaque auteur, humain ou agent, l’écrit au moment où il sait ce qu’il a changé. Un fichier `conception/notes-de-version.md` a été écarté, car il provoquerait des conflits quand plusieurs personnes poussent en même temps.

**Règle à ajouter à `AGENTS.md`** une fois ce document validé (pas encore ajoutée) :

> Chaque commit sur `conception` porte une note de mise à jour dans son message, sous le titre et une ligne vide. Elle comprend deux rubriques en langage simple, écrites pour la personne qui teste l’application : « Ce qui change : » (ce qui est différent à l’écran ou dans le comportement) et « À quoi s’attendre : » (ce qu’il faut regarder ou essayer, et les limites connues). Pour un commit sans effet sur l’application, par exemple un document, écrire « Ce qui change : rien dans l’application » et résumer le document en une phrase.

Si un commit n’a pas de note, l’historique affiche son titre et la mention « pas de note ». Le workflow peut avertir sans bloquer.

**Comment l’application obtient l’historique.** Le workflow le calcule avec `git log` au moment de la construction et l’écrit dans `historique.json` (hash, date, auteur, titre, note, numéro de build qui l’a publié). Ce fichier est intégré au binaire, ce qui permet d’afficher l’historique hors ligne, et publié dans la release pour que l’application installée puisse lire les notes d’une version plus récente avant de la télécharger. La page de la release reprend les mêmes notes en Markdown. L’historique affiché peut se limiter aux 200 derniers commits.

## Choisir et comparer des versions

Besoin exprimé par Rodrigue le 30/11/2026 : depuis le lanceur, choisir une version publiée, pas seulement la dernière, pour comparer deux versions.

### Ce que voit l’utilisateur

L’écran « Versions » liste toutes les releases publiées, de la plus récente à la plus ancienne. Chaque ligne donne le numéro de build, le hash court, la date, les notes des commits qu’elle contient, et un état : installée, à télécharger, en cours d’utilisation. Trois actions :

- **Lancer** une version installée.
- **Télécharger** une version absente (vérifiée contre le SHA-256 de son manifeste).
- **Comparer** : choisir deux versions et les lancer côte à côte, sur la même scène, avec la même graine et les mêmes options, pour voir la différence à l’œil et comparer les temps par pas.

La liste vient de l’API GitHub (`/repos/sinikebe/sandboxer/releases`, page par page). Hors ligne, seules les versions déjà installées apparaissent. Comme la release « dernière » est toujours celle proposée par la mise à jour automatique, choisir une ancienne version ne change pas le canal : c’est un choix ponctuel.

Toutes les releases restent publiées sur GitHub, ce qui rend chaque build retrouvable. Côté appareil, le lanceur garde les versions téléchargées jusqu’à ce qu’on les supprime. **À décider :** suppression manuelle seulement (recommandé au départ) ou nettoyage automatique au-delà de N versions, sans jamais supprimer une version marquée « à garder ».

### Windows et Linux : un lanceur fixe et des versions côte à côte

Ce besoin change l’architecture de l’option A : un seul exécutable qui se remplace ne permet pas de garder plusieurs versions. On sépare donc deux fichiers :

```
Sandboxer\
  sandboxer.exe                  lanceur : liste, télécharge, lance ; change très rarement
  versions\
    build-42\sandboxer-app.exe   application complète (tous les moteurs) du build 42
    build-43\sandboxer-app.exe
    actuelle.txt                 numéro de la version lancée par défaut
```

- Le **lanceur** est petit et stable : interface de choix, téléchargement, vérification, lancement. Il ne contient aucun moteur.
- Chaque **version** est l’application complète d’un build, dans son propre dossier, jamais modifiée après téléchargement. Ses réglages et rapports vont dans son dossier, pour que deux versions ne se gênent pas.
- **Comparer** revient à lancer deux processus, un par version, dans deux fenêtres placées côte à côte. Le lanceur leur passe la même scène, la même graine et les mêmes options en ligne de commande (`--scene besoin --graine 1 --moteur claude-pression`). Chaque fenêtre affiche son numéro de build et son hash en titre.
- **Mise à jour** : télécharger la nouvelle version dans un nouveau dossier, puis réécrire `actuelle.txt`. Aucun fichier en cours d’utilisation n’est remplacé, donc une interruption laisse au pire l’ancienne version par défaut. La procédure par renommage décrite plus bas ne sert plus que pour le lanceur lui-même, mis à jour rarement.
- Le lanceur fait partie de chaque release (`sandboxer-lanceur-windows-x86_64.exe`) avec un numéro de version à part ; il ne propose de se mettre à jour que si ce numéro change.

Même organisation sous Linux, avec un lanceur et des binaires par version.

### Android : une seule installation par identifiant

Android n’installe qu’une version d’une application à la fois pour un identifiant donné, et refuse d’installer une version plus ancienne par-dessus une plus récente (le `versionCode` doit croître) sans désinstaller d’abord. Il n’y a donc pas de copie directe du modèle Windows. Options :

- **Option 1 : un emplacement principal et un emplacement de comparaison.** Chaque release publie deux APK identiques à l’identifiant près : `fr.sandboxer.application` (« Sandboxer ») et `fr.sandboxer.application.comparaison` (« Sandboxer – comparaison »). Les deux peuvent être installés en même temps, avec deux icônes. L’emplacement principal suit la dernière version ; l’emplacement de comparaison reçoit la version choisie dans l’écran « Versions ». Pour y mettre une version plus ancienne que celle qu’il contient, l’application demande d’abord sa désinstallation (un toucher), puis l’installation (un toucher). Les deux versions tournent l’une après l’autre ou en écran partagé Android, ce qui permet la comparaison à l’œil et des rapports de mesure séparés.
- **Option 2 : choisir la version de l’unique application.** Passer à une version plus récente est une mise à jour normale ; revenir en arrière demande de désinstaller puis de réinstaller. Simple, mais une seule version présente à la fois : on compare en lisant deux rapports successifs.
- **Option 3 : un lanceur Android et des versions chargées comme bibliothèques natives.** L’APK ne contient que le lanceur et la partie Java de SDL2 ; chaque version est un fichier `.so` (coquille et moteurs) téléchargé dans le dossier privé de l’application et chargé au lancement, une version par processus. C’est le seul moyen d’avoir de nombreuses versions sans réinstaller, mais la partie Java doit rester compatible avec toutes les versions, et ce mode de chargement est fragile hors de ce qu’Android prévoit (et interdit par le Play Store).

**À décider. Recommandation : option 1**, qui couvre la comparaison de deux versions sans complexité nouvelle ; l’option 3 seulement si l’on doit souvent comparer plus de deux versions sur téléphone. Les deux emplacements sont signés par la même clé.

### Comparer de façon juste

Pour que deux versions soient comparables, la scène, la graine, les options et le nombre de fils sont transmis à l’identique, et chaque rapport de mesure porte le numéro de build et le hash. Le rapport de comparaison met les deux colonnes côte à côte et signale si l’empreinte de la scène après N pas diffère, ce qui distingue un changement de comportement d’un simple changement de vitesse.

## Mise à jour automatique

Règle commune : au démarrage, l’application interroge en arrière-plan `https://api.github.com/repos/sinikebe/sandboxer/releases/latest` (ou le canal choisi). Si le numéro de build est plus grand, un bandeau propose « Version 0.43 disponible : mettre à jour ». Rien ne s’installe sans clic. Hors ligne, l’application démarre normalement. Le fichier téléchargé est vérifié contre le SHA-256 du manifeste avant toute installation.

**À décider :** vérifier automatiquement au démarrage (recommandé) ou seulement sur un bouton « Rechercher une mise à jour ».

### Windows

Si le lanceur fixe de la section [Choisir et comparer des versions](#choisir-et-comparer-des-versions) est retenu, la mise à jour de l’application consiste à télécharger une nouvelle version dans son dossier, et la procédure ci-dessous ne concerne plus que le lanceur. Sans lanceur, l’application se met à jour elle-même, sans programme séparé :

1. Télécharger l’exécutable avec WinHTTP (inclus dans Windows) dans `sandboxer.exe.new`, à côté de l’exécutable courant.
2. Vérifier le SHA-256 (API BCrypt de Windows).
3. Renommer l’exécutable en cours en `sandboxer.exe.old` : Windows autorise à renommer un exécutable en cours d’exécution, mais pas à l’écraser.
4. Renommer `sandboxer.exe.new` en `sandboxer.exe`, relancer avec `--apres-mise-a-jour`, puis quitter.
5. La nouvelle instance supprime `sandboxer.exe.old`. En cas d’échec au démarrage, l’ancienne version reste récupérable.

Contraintes :

- Le dossier de l’exécutable doit être inscriptible : pas `Program Files`, mais un dossier personnel (Bureau, `Documents`, `%LOCALAPPDATA%\Sandboxer`).
- Le premier téléchargement depuis le navigateur déclenche l’avertissement SmartScreen, car l’exécutable n’est pas signé. Les mises à jour suivantes, téléchargées par l’application elle-même, ne portent pas la marque « provenant d’Internet » et ne le déclenchent pas. Un antivirus peut toutefois se méfier d’un exécutable qui se remplace. Signer le code supprimerait ces avertissements mais coûte un certificat ; non nécessaire pour des tests personnels.

### Android

Android interdit à une application de se remplacer en silence hors Play Store. Le mieux possible :

1. Télécharger l’APK avec `HttpURLConnection` dans le cache de l’application et vérifier le SHA-256.
2. Le confier à l’installeur système (`PackageInstaller`, ou `ACTION_VIEW` via un `FileProvider`). Permission `REQUEST_INSTALL_PACKAGES` déclarée.
3. La première fois, Android demande d’autoriser « Installer des applis inconnues » pour Sandboxer. Ensuite, chaque mise à jour demande une confirmation d’un toucher.

Contraintes :

- **Clé de signature stable.** Android refuse une mise à jour signée par une autre clé. Toutes les versions doivent être signées par la même clé, donc l’intégration continue en a besoin. **À décider :** une clé de test publique commitée dans le dépôt (simple, déjà le cas pour `claude-android` ; n’importe qui peut alors produire un APK accepté comme mise à jour, mais il faudrait encore que Rodrigue l’installe) ou une clé privée stockée en secret GitHub (recommandé dès qu’on distribue à d’autres personnes).
- Nouvel identifiant d’application (par exemple `fr.sandboxer.application`) : elle s’installe à côté des APK actuels, qu’on désinstalle ensuite à la main.

### Linux et web

- Linux : même principe que Windows avec une AppImage ; le remplacement est plus simple, car on peut renommer le nouveau fichier par-dessus celui en cours d’exécution sans étape « .old ».
- Web : une page publiée sur GitHub Pages est à jour par nature. Elle demanderait de compiler les moteurs C++ en WebAssembly (Emscripten) ; Claude Margolus a déjà une version WebGPU et une référence WebAssembly. À garder pour plus tard.

**À décider :** plateformes de la version 1. **Recommandation : Windows et Android**, Linux ensuite (le coût est faible, la coquille SDL2 le gère déjà), web plus tard.

## Étapes proposées

1. Fusion de `implementations/` dans `conception`, interface `SbxMoteur`, adaptateurs des six moteurs, coquille SDL2 commune, scènes communes. Application Windows et Linux construite à la main.
2. Workflow GitHub Actions déclenché à chaque push sur `conception`, releases avec manifeste et historique ; convention des notes dans les messages de commit, ajoutée à `AGENTS.md`.
3. Écran « À propos / Mises à jour » : version, hash, historique, lien vers la note.
4. Lanceur Windows fixe : écran « Versions », versions côte à côte, mise à jour par nouveau dossier, comparaison de deux versions.
5. Application Android unique, signée par la clé retenue, avec mise à jour et choix de version (emplacement de comparaison selon l’option retenue).
6. Mode « Mesurer » et rapport à copier.
7. Chemin GPU de Claude Margolus (Direct3D 11), puis éventuellement Linux AppImage et web.

## Questions ouvertes

1. Architecture : A, une application avec tous les moteurs (recommandé), B ou C ?
2. Coquille : SDL2 commune (recommandé) ou coquilles natives par plateforme ?
3. Claude Margolus GPU dans la version 1, ou CPU d’abord (recommandé) ?
4. Plateformes de la version 1 : Windows et Android (recommandé), plus Linux, plus web ?
5. Moteurs livrés : les six au départ, en marquant C++ pixels et LBM comme expérimentaux, ou en retirer dès maintenant ? L’interface permet les deux.
6. Clé de signature Android : clé de test publique ou clé secrète en CI ?
7. Vérification des mises à jour : automatique au démarrage (recommandé) ou à la demande ?
8. Scènes : imposer des scènes communes à tous les moteurs (recommandé pour comparer), en gardant les scènes propres à chacun ?
9. Version Android : emplacement de comparaison (recommandé), une seule installation, ou versions chargées comme bibliothèques ?
10. Versions conservées sur l’appareil : suppression manuelle (recommandé) ou nettoyage automatique au-delà de N ?
