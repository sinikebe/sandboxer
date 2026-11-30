# Application de test unique et mise à jour automatique

Conception, pas encore d’implémentation : ce document doit être relu avant de lancer quoi que ce soit.

## Décisions prises

Décisions de Rodrigue du 30/11/2026 :

- **Tout va sur la branche `conception`** pour l’instant, puisqu’on est encore en recherche. Pas de branche d’intégration.
- **Chaque push sur `conception` construit une nouvelle version** de l’application.
- **L’application affiche sa version et le hash de son commit, l’historique des commits, et un lien vers une note de mise à jour.** Cette note explique, pour chaque commit, en langage simple, ce qui a changé et à quoi s’attendre. Voir [Version, historique et notes de mise à jour](#version-historique-et-notes-de-mise-à-jour).
- **La note de chaque commit s’écrit dans le message de commit**, sous le titre, avec les rubriques « Ce qui change » et « À quoi s’attendre ».
- **Un push qui ne modifie que des documents publie quand même une version.**
- **Un sélecteur de version sur toutes les plateformes** permet de passer à n’importe quelle version publiée. Pour retester une ancienne version, Rodrigue change simplement de version ; pas de lancement côte à côte ni d’application de comparaison. Voir [Choisir une version](#choisir-une-version).
- **Les mises à jour se cherchent à la demande**, avec un bouton « Rechercher une mise à jour », pas au démarrage.
- **Toutes les scènes sont des scènes communes** : aucune scène propre à un moteur.
- **Un réglage fixe le nombre d’anciennes versions gardées** sur l’appareil, pour ne pas les retélécharger. Au-delà, la version utilisée le moins récemment est supprimée, quel que soit son numéro.
- **La version 1 vise toutes les plateformes** : Windows, Android, Linux et web. Voir [Linux et web](#linux-et-web).
- **Les six moteurs sont livrés**, y compris C++ pixels et LBM.
- **Chaque branche publie ses versions, et le sélecteur montre les versions de toutes les branches.** Quand une branche est supprimée (par exemple `conception` après sa fusion dans `dev`), ses versions publiées et leur historique sont supprimés aussi. `main` et `dev` sont permanentes et gardent chacune leurs 10 dernières versions. Voir [Versions par branche](#versions-par-branche).
- **Modèle de branches** : `main` deviendra la branche par défaut ; `dev` contient le code juste avant `main` ; les branches de fonctionnalité contiennent les fonctionnalités en cours de développement. Les fusions vers `dev` se font sans squash. Voir [Modèle de branches](#modèle-de-branches).

Décisions issues de la relecture du 30/11/2026 ([remarques](application-de-test-remarques.md), à la révision `1e04f8f`), intégrées dans les sections concernées :

- **La version 1 part de l’option A** : une application par plateforme qui contient tous les moteurs, une coquille SDL2 commune, et les moteurs sur CPU (le chemin GPU de Claude Margolus vient après).
- **Publication fiable** : chaque push entre dans la file de compilation, chaque build qui passe les tests publie une release, le tag pointe vers le commit compilé, la release n’est visible qu’une fois complète, et le canal n’avance que par numéro de build croissant. Voir [Intégration continue et releases](#intégration-continue-et-releases).
- **La mise à jour Windows survit à une interruption** et garde la version précédente jusqu’à ce que la nouvelle ait confirmé son démarrage. Voir [Windows](#windows).
- **Android est signé par une clé privée** gardée dans les secrets de l’intégration continue, sauvegardée hors de GitHub. Voir [Android](#android).
- **La version d’un moteur est le commit exact compilé**, pas le dernier commit de son dossier. Voir [Versions](#versions).
- **Les scènes communes ont un contrat** (dimensions, matériaux, état initial) et l’application signale les incompatibilités. **Un banc de mesure minimal fait partie de la version 1.** Voir [Scènes communes](#scènes-communes) et [Banc de mesure](#banc-de-mesure).

## Besoin

Tester facilement toutes les implémentations du simulateur. Aujourd’hui, chaque moteur produit son propre exécutable Windows, son archive Linux et son APK, répartis sur deux branches et dans les dossiers `dist/` ou `bin/`. On veut à la place :

- un seul binaire par plateforme (Windows, Android, Linux et web) qui contient toutes les implémentations ;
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

**Décidé : A.** Le gain de B ne compense pas sa complexité pour une application de test ; C ne répond pas au besoin. Sous Windows et Linux, l’application de chaque build est lancée par un petit lanceur fixe qui permet de garder plusieurs versions (voir [Choisir une version](#choisir-une-version)) ; chaque version reste un seul binaire qui contient tous les moteurs.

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
  CI["GitHub Actions<br/>construit Windows, Android, Linux, web"] --> REL["GitHub Releases<br/>sinikebe/sandboxer"]
  MAJ -- "vérifie, télécharge" --> REL
```

## Interface commune des moteurs

Une interface en C, pour que les moteurs C (Claude) et C++ s’y branchent sans adaptation lourde. Elle généralise `jni/moteurs.h` et ce que `demo/app.hpp` attend d’un monde.

```c
/* sandboxer_moteur.h (esquisse) */
typedef struct SbxMoteur {
    const char *id;          /* "claude-margolus", "cpp-vases"... stable, sert aux réglages et aux rapports */
    const char *nom;         /* affiché dans le sélecteur */
    const char *version;     /* commit exact compilé, identique pour tous les moteurs d’un build */
    unsigned capacites;      /* SBX_ETAT_LOCAL, SBX_GPU, SBX_EMPREINTE... */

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
- **Scènes communes** : voir [Scènes communes](#scènes-communes) ci-dessous.
- **Registre** : chaque dossier de moteur exporte un seul symbole `SbxMoteur`. La liste des moteurs compilés tient dans un fichier (`moteurs.cmake`). **Décidé : les six moteurs sont livrés.** Retirer plus tard LBM ou C++ pixels reviendra à retirer une ligne ; leur code pourra rester dans le dépôt sans être livré.

### Scènes communes

Une scène commune est décrite par un **contrat de scène** que chaque moteur charge : dimensions, image des matériaux (air, eau, sable, roche), état initial de chaque matériau (température, humidité quand le moteur les gère), graine de l’aléa et options. Les scènes « besoin », « nuage actif », « barrage » et les scènes du banc deviennent ainsi identiques pour tous, ce qui rend les comparaisons directes. **Décidé : toutes les scènes sont communes.** Les scènes que certains prototypes définissent aujourd’hui pour eux seuls (par exemple « Scène » dans vases communicants et Margolus avec état) deviennent des scènes communes, disponibles pour tous les moteurs qui savent les charger.

Chaque moteur déclare ce qu’il sait charger. **Avant le lancement, l’application signale les incompatibilités** au lieu de laisser le moteur déformer la scène en silence. Exemple vérifié dans le code : le chargeur LBM actuel ne connaît que l’air, l’eau et le sable, et transforme la roche intérieure en air ([`lbm_charge`](../prototypes/claude-lbm/lbm.h#L95)). Un tube en U perdrait ses parois ; l’application doit l’annoncer (« LBM : la roche intérieure devient de l’air ») ou refuser la scène pour ce moteur.

### Moteurs GPU

Claude Margolus calcule sur le GPU sous Windows (Direct3D 11) et dans le navigateur (WebGPU). Une interface de rendu par tampon CPU ne couvre pas ce cas.

- **Option 1 : moteurs CPU d’abord.** La version 1 intègre la version CPU de Claude Margolus (`c/sim.h`, déjà utilisée sur Android). Le chemin GPU vient ensuite, comme capacité `SBX_GPU` : la coquille fournit au moteur le périphérique Direct3D 11 de son rendu (SDL2 le donne avec `SDL_RenderGetD3D11Device`) et le moteur dessine directement dans la texture affichée.
- **Option 2 : GPU dès la version 1.** Plus fidèle aux mesures Windows déjà faites, mais retarde la première livraison.

**Décidé : option 1** pour la version 1, avec le chemin GPU comme étape suivante.

## Coquille commune

**Décidé : une coquille SDL2 unique** pour toutes les plateformes, plutôt que des coquilles natives (Win32/Direct3D, Java/Android). Elle part de `implementations/demo/app.hpp`. Elle tourne déjà sous Windows, Linux et Android, avec contrôles tactiles, pinceau, lecture/pause, pas à pas, vitesse, zoom et inspection d’un pixel. Les coquilles Win32 et Java de Claude disparaissent ; leurs fonctions utiles (bouton « Mesurer », empreinte, compteur de ms par pas) passent dans la coquille commune.

Fonctions utiles pour les tests, à ajouter :

- afficher en permanence le moteur, la version de l’application et le temps de calcul par pas ;
- le banc de mesure décrit ci-dessous ;
- plus tard, si utile : deux moteurs côte à côte sur la même scène.

### Banc de mesure

**Décidé : un banc minimal dès la version 1.** Il lance chaque moteur sur deux scènes communes : la petite chute de sable et le nuage dense. Pour chaque moteur, le rapport texte à copier indique :

- la scène, ses dimensions, la graine, les options et le nombre de fils ;
- la version mesurée (numéro de build et commit exact) et l’appareil ;
- la **médiane et le 95e percentile du temps par pas**, mesurés hors rendu, sur le même appareil, avec un protocole d’échauffement et d’échantillonnage commun à tous les moteurs (par exemple 200 pas d’échauffement puis 1 000 pas mesurés) ;
- l’empreinte de la grille après N pas, quand le moteur la fournit.

Ces mesures servent aussi à **repérer une régression lors du passage à l’interface commune** : chaque moteur adapté doit retrouver, sur le même appareil, les temps et l’empreinte de son prototype d’origine. C’est pourquoi le banc vient dès la première étape et non à la fin.

## Construction et canal de mise à jour

### Regrouper le code

Les moteurs vivent sur deux branches (`conception` pour `prototypes/`, `prototype/vases-et-margolus` pour `implementations/`). L’application les compile ensemble, donc ils doivent être dans un même arbre.

**Décidé : tout va sur `conception`.** Le dossier `implementations/` de `prototype/vases-et-margolus` est fusionné dans `conception`, à côté de `prototypes/`. L’application et son workflow vivent aussi sur `conception`. On pourra séparer plus tard, quand la recherche sera terminée.

### Construction : un seul CMake

Un `CMakeLists.txt` racine pour l’application, déjà le format utilisé par le NDK Android :

- Windows : clang llvm-mingw en compilation croisée depuis Linux (comme aujourd’hui) ou MSVC sur un exécuteur Windows ; exécutable statique unique.
- Android : Gradle + NDK + SDL2, d’après le projet `implementations/android`. L’intégration continue a accès au NDK, ce qui lève la limite du conteneur cloud qui a obligé `claude-android` à se construire sans NDK ni OpenMP.
- Linux : AppImage pour l’application et pour le lanceur.
- Web : Emscripten et le portage SDL2 pour Emscripten, avec les mêmes sources que les autres plateformes.

### Intégration continue et releases

Un workflow GitHub Actions construit les trois plateformes, lance les tests de chaque moteur et publie une release GitHub sur `sinikebe/sandboxer`. Le dépôt étant public, l’application télécharge sans jeton (limite de 60 requêtes par heure et par adresse IP pour l’API, largement suffisante).

Chaque release contient :

| Fichier | Contenu |
|---|---|
| `sandboxer-windows-x86_64.exe` | application Windows |
| `sandboxer-android.apk` | application Android (ARM64 et x86-64) |
| `sandboxer-linux-x86_64.AppImage` | application Linux |
| `sandboxer-lanceur-windows-x86_64.exe`, `sandboxer-lanceur-linux-x86_64.AppImage` | lanceurs |
| `sandboxer-web.zip` | version web (HTML, JavaScript, WebAssembly) |
| `manifeste.json` | numéro de build, commit, liste des moteurs et leurs commits, SHA-256 de chaque fichier |
| `historique.json` | commits menant au commit compilé, avec leur note en langage simple (voir plus bas) |

**Décidé : chaque push publie une version**, sur `conception` aujourd’hui et sur toute branche en général (voir [Versions par branche](#versions-par-branche)). Le workflow se déclenche sur tout push, construit, teste et publie une release étiquetée `branche/<identifiant>/build-<numéro>`. Chaque branche est un canal : la dernière release d’une branche est la version proposée à qui utilise cette branche.

- **Décidé :** chaque push entre dans la file de compilation, y compris un push qui ne touche que des documents ; il produit alors une version avec les mêmes moteurs, et son historique et sa note le disent.
- **Chaque build qui passe les tests publie une release.** Si un build échoue, aucune release n’est publiée pour lui et la dernière release validée reste proposée. La release suivante reprend les notes de tous les commits depuis la dernière release publiée, y compris ceux du build en échec.
- **Le tag pointe vers le commit réellement compilé** (`github.sha` du workflow), jamais vers la tête de la branche au moment de la publication, qui peut avoir avancé entre-temps.
- **La release n’est visible qu’une fois complète** : le workflow la crée en brouillon, y dépose les binaires de toutes les plateformes prévues, le manifeste et l’historique, puis la publie. Une application ne voit donc jamais une release à moitié remplie.
- **Le canal d’une branche n’avance que par numéro de build croissant.** Si l’on relance un ancien workflow, la release déjà publiée pour ce numéro est conservée telle quelle et le numéro courant du canal ne recule pas.

**Point à vérifier : la file d’attente de GitHub Actions.** Un groupe de concurrence GitHub (`concurrency`) ne garde par défaut qu’une exécution en cours et **une seule en attente** : si un troisième push arrive pendant qu’une construction tourne, celle qui attendait est annulée. Sérialiser toute la construction avec un groupe de concurrence ne garantit donc pas une release par push. Proposition :

- les constructions tournent en parallèle, sans groupe de concurrence ; chaque build porte le numéro d’exécution du workflow (`run_number`), unique et croissant ;
- chaque build réussi publie sa propre release `branche/<identifiant>/build-<numéro>` ; si ce tag existe déjà (relance d’un ancien workflow, qui garde son `run_number`), il ne publie rien ;
- le **canal ne dépend pas du drapeau « latest » de GitHub**, qu’une publication tardive pourrait faire reculer : l’application et le lanceur prennent comme dernière version d’une branche sa release publiée qui porte le plus grand numéro de build.

Ainsi aucune publication n’a besoin d’attendre une autre, et le canal avance toujours dans le bon sens. À tester : deux pushs rapprochés dont un documentaire, un build en échec, la relance d’un build ancien (voir [Vérifications](#vérifications)).

Une fois les releases en place, les binaires n’ont plus besoin d’être commités dans `dist/` et `bin/` ; ces dossiers pourront être retirés.

### Versions par branche

**Décidé (30/11/2026) :** toutes les branches publient des versions, le sélecteur les montre toutes, une branche supprimée emporte ses versions, et `main` et `dev` gardent leurs 10 dernières versions.

#### Modèle de branches

Décidé par Rodrigue le 30/11/2026 :

| Branche | Rôle | Versions gardées |
|---|---|---|
| `main` | branche par défaut du dépôt (à venir) ; code publié | 10 dernières |
| `dev` | code juste avant `main`, où l’on fusionne les fonctionnalités terminées | 10 dernières |
| branches de fonctionnalité | fonctionnalités en cours de développement | toutes, jusqu’à la suppression de la branche |

- Une fonctionnalité terminée est fusionnée dans `dev` **sans squash**, pour que ses commits et leurs notes restent dans l’historique de `dev`, puis la branche est supprimée avec ses versions. `dev` passe ensuite dans `main`.
- `conception` est aujourd’hui la branche par défaut et contient tout le travail de recherche. Le passage au modèle se fera plus tard, dans cet ordre : créer `main` et `dev`, y placer les workflows, faire de `main` la branche par défaut sur GitHub, puis seulement fusionner et supprimer `conception`. Ce changement n’est pas fait pour l’instant.
- Le workflow de suppression de branche s’exécute depuis la branche par défaut : il devra donc être présent sur `main` avant la première suppression d’une branche de fonctionnalité.

**Branches concernées.** Le workflow se déclenche sur un push vers n’importe quelle branche. Cela inclut les branches de travail des agents (par exemple `claude/…`). Si elles deviennent trop nombreuses, une liste de motifs exclus dans le workflow suffira à les écarter, sans rien changer d’autre.

**Numéro de build.** On garde le numéro d’exécution du workflow (`run_number`), commun à toutes les branches. Il est unique, croît toujours, et suffit à ordonner les versions à l’intérieur d’une branche, même s’il saute des numéros (les builds des autres branches). Un compteur propre à chaque branche demanderait un état partagé entre exécutions parallèles, source de collisions ; il n’apporte rien au tri. Une version est identifiée par sa branche et son numéro : `dev · 57`.

**Nom de branche dans les tags et les chemins.** Les noms de branche peuvent contenir `/` (`prototype/vases-et-margolus`) ou des caractères accentués. On en dérive un **identifiant** : minuscules, accents retirés, tout caractère autre que `a-z`, `0-9`, `.` et `-` remplacé par `-` (`prototype/vases-et-margolus` → `prototype-vases-et-margolus`). Si deux branches donnaient le même identifiant, la plus récente reçoit en suffixe les 6 premiers caractères de l’empreinte de son nom. Le vrai nom de branche est écrit dans le manifeste et dans le titre de la release.

**Tag et release.**

| Élément | Forme | Exemple |
|---|---|---|
| Tag | `branche/<identifiant>/build-<numéro>` | `branche/dev/build-57` |
| Titre de la release | `<branche> · <numéro> (<commit court>)` | `dev · 57 (a1b2c3d)` |
| Manifeste | branche, identifiant, numéro, commit, moteurs, SHA-256 | |

Le préfixe `branche/<identifiant>/` permet de lister ou supprimer toutes les versions d’une branche d’un seul coup (API `git/matching-refs/tags/branche/dev/`). Les releases des branches autres que `main` sont marquées « pré-release » sur GitHub, ce qui ne change rien pour l’application mais rend la page des releases lisible.

**Suppression d’une branche.** Un workflow déclenché par l’événement `delete` (type branche) :

1. supprime toutes les releases et tous les tags `branche/<identifiant>/…` de la branche ;
2. reconstruit le site GitHub Pages sans ses versions web (voir plus bas).

Garde-fous :

- L’événement `delete` exécute le workflow tel qu’il existe sur la **branche par défaut** du dépôt. Aujourd’hui c’est `conception` ; ce sera `main` (voir le modèle de branches ci-dessus). GitHub interdit de supprimer la branche par défaut, ce qui est une raison de plus de changer de branche par défaut avant de supprimer `conception`.
- Un événement peut être manqué (workflow en panne, branche supprimée pendant une indisponibilité). Une **tâche quotidienne de rapprochement** supprime toute release dont la branche n’existe plus, et toute release de `main` ou `dev` au-delà de la limite.
- Les branches `main` et `dev` ne sont jamais concernées par ce nettoyage ; une règle de protection GitHub empêche aussi de les supprimer par erreur.

**Ce que devient l’historique d’une branche fusionnée.** Les releases de `conception` disparaissent, mais ses commits et leurs notes restent dans l’historique de `dev` si la fusion garde les commits (fusion classique ou rebase). Une fusion « squash » les réduirait à un seul commit. **Décidé : les fusions vers `dev` se font sans squash**, pour que l’historique affiché par les versions de `dev` contienne toutes les notes des branches fusionnées. On pourra l’imposer dans les réglages GitHub de `dev` (désactiver le squash pour les pull requests).

**Limite de `main` et `dev`.** Après chaque publication sur `main` ou `dev`, le workflow garde les **10 releases de plus grand numéro** de cette branche et supprime les autres (release, tag, version web). La limite est un paramètre du workflow, par branche. Les autres branches gardent toutes leurs versions tant qu’elles existent.

**Versions encore présentes sur un appareil.** Si une version gardée sur un appareil a été supprimée en ligne (branche supprimée ou limite atteinte), le sélecteur l’affiche avec la mention « supprimée en ligne » ; elle reste utilisable jusqu’à ce que le réglage « Anciennes versions à garder » la retire, mais ne peut plus être retéléchargée.

### Versions

- Numéro de build entier et croissant : le numéro d’exécution du workflow. Il sert à ordonner les versions. Sur Android, il n’est pas utilisé comme `versionCode` (voir [Android](#android-une-seule-application-qui-change-de-version)).
- Nom affiché : `<branche> · <build> (<commit court>)`, par exemple `dev · 42 (1d35558)`.
- **Un moteur est identifié par le commit exact compilé**, le même pour tous les moteurs d’un build, et non par le dernier commit de son seul dossier. Ce dernier peut rester identique alors qu’une dépendance partagée change le comportement : `margolus-etat` inclut `prototypes/claude/c/sim.h` (`world.cpp`, ligne 3 sur `prototype/vases-et-margolus`), tout comme [`claude-pression`](../prototypes/claude-pression/c/pression.h#L43). Un rapport de mesure cite donc le numéro de build et le commit compilé.

### Version, historique et notes de mise à jour

L’application affiche, dans un écran « À propos / Mises à jour » toujours accessible :

1. **Sa version et le hash de son commit**, par exemple `dev · 42 (1d35558)`. Le hash est un lien vers le commit sur GitHub. Ces deux informations sont aussi visibles en permanence dans un coin de l’écran, pour qu’une capture ou une mesure dise toujours de quelle version elle vient.
2. **L’historique des commits** : la liste des commits qui mènent au commit de la version installée (ceux de sa branche, y compris ceux des branches fusionnées), du plus récent au plus ancien. Chaque ligne donne le numéro du premier build publié qui l’inclut, le hash court, la date, l’auteur, le titre, et la note en langage simple dépliable.
3. **Le lien vers la note de mise à jour** de la version : la page de la release GitHub, qui reprend les notes de tous les commits qu’elle contient.

Quand « Rechercher une mise à jour » trouve une version plus récente, l’écran montre **ce qui changera** : les notes des commits entre le commit installé et celui de la version proposée, y compris ceux des builds qui ont échoué entre les deux, avant que Rodrigue ne clique sur « Mettre à jour ».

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

> Chaque commit porte une note de mise à jour dans son message, sous le titre et une ligne vide. Elle comprend deux rubriques en langage simple, écrites pour la personne qui teste l’application : « Ce qui change : » (ce qui est différent à l’écran ou dans le comportement) et « À quoi s’attendre : » (ce qu’il faut regarder ou essayer, et les limites connues). Pour un commit sans effet sur l’application, par exemple un document, écrire « Ce qui change : rien dans l’application » et résumer le document en une phrase.

Si un commit n’a pas de note, l’historique affiche son titre et la mention « pas de note ». Le workflow peut avertir sans bloquer.

**Comment l’application obtient l’historique.** Le workflow le calcule au moment de la construction : `git log` fournit les commits et leurs notes, et les tags `branche/<identifiant>/build-<numéro>` des releases effectivement publiées sur la même branche permettent d’associer chaque commit au premier build publié de cette branche qui l’inclut. Il l’écrit dans `historique.json` (hash, date, auteur, titre, note, premier build publié qui l’inclut). Ce fichier est intégré au binaire, ce qui permet d’afficher l’historique hors ligne, et publié dans la release pour que l’application installée puisse lire les notes d’une version plus récente avant de la télécharger. La page de la release reprend les mêmes notes en Markdown. L’historique affiché peut se limiter aux 200 derniers commits.

## Choisir une version

Besoin exprimé par Rodrigue le 30/11/2026 : choisir n’importe quelle version publiée, pas seulement la dernière. **Décidé :** un sélecteur de version sur toutes les plateformes. Pour retester une ancienne version, on passe à cette version, on teste, puis on revient à la dernière ; il n’y a pas de lancement côte à côte ni d’application de comparaison.

### Ce que voit l’utilisateur

L’écran « Versions » liste les releases publiées, **regroupées par branche** :

- `main` puis `dev` en tête, puis les autres branches par date de dernière version ;
- la branche de la version en cours est dépliée, les autres sont repliées et montrent seulement leur dernière version et leur nombre de versions ;
- dans chaque branche, les versions vont de la plus récente à la plus ancienne.

Chaque ligne donne le numéro de build, le hash court, la date, les notes des commits qu’elle contient, et un état : en cours d’utilisation, présente sur l’appareil, à télécharger. Une seule action : **utiliser cette version**. Si elle est absente, elle est téléchargée et vérifiée contre le SHA-256 de son manifeste, puis lancée (Windows, Linux) ou installée (Android).

La liste vient de l’API GitHub (`/repos/sinikebe/sandboxer/releases`, page par page) et n’est chargée qu’à l’ouverture de l’écran ou sur « Rechercher une mise à jour ». Hors ligne, seules les versions présentes sur l’appareil apparaissent. « Rechercher une mise à jour » propose la release de plus grand numéro **de la branche de la version utilisée** : qui teste `dev` reste sur `dev`. Changer de branche se fait en choisissant une version d’une autre branche dans le sélecteur.

Les releases restent publiées sur GitHub tant que leur branche existe, dans la limite de 10 pour `main` et `dev` (voir [Versions par branche](#versions-par-branche)).

### Anciennes versions gardées sur l’appareil

**Décidé :** un réglage « Anciennes versions à garder » (par exemple 5 par défaut) évite de retélécharger les versions qu’on vient d’utiliser.

- Chaque version présente enregistre sa **date de dernière utilisation**, mise à jour à chaque lancement (Windows, Linux) ou à chaque passage à cette version (Android). Le web n’est pas concerné : rien n’y est téléchargé à l’avance.
- Après chaque téléchargement ou changement de version, si le nombre d’anciennes versions dépasse le réglage, on supprime celle **utilisée le moins récemment**, quel que soit son numéro de build. Une version ancienne qu’on reteste souvent reste donc sur l’appareil.
- Ne comptent pas dans la limite et ne sont jamais supprimées : la version en cours d’utilisation et la version de repli tant que la nouvelle n’a pas confirmé son démarrage (voir [Windows](#windows)).
- Le réglage à 0 ne garde que la version en cours.

### Windows et Linux : un lanceur fixe et un dossier par version

Un seul exécutable qui se remplace ne permet pas de garder plusieurs versions. On sépare donc deux fichiers :

```
Sandboxer\
  sandboxer.exe                  lanceur : liste, télécharge, lance ; change très rarement
  versions\
    dev-42\sandboxer-app.exe     application complète (tous les moteurs) du build 42 de dev
    dev-57\sandboxer-app.exe
    conception-61\sandboxer-app.exe
    actuelle.txt                 version lancée par défaut (identifiant de branche et numéro)
```

- Le **lanceur** est petit et stable : écran « Versions », téléchargement, vérification, lancement. Il ne contient aucun moteur. L’application propose aussi « Changer de version », qui rouvre le lanceur.
- Chaque **version** est l’application complète d’un build, dans son propre dossier, jamais modifiée après téléchargement. Ses réglages et rapports vont dans son dossier, pour que deux versions ne se gênent pas. Le dossier contient aussi la date de dernière utilisation.
- **Changer de version** : réécrire `actuelle.txt` puis lancer la version choisie. Aucun fichier en cours d’utilisation n’est remplacé. Le détail, y compris la reprise après interruption, est dans [Windows](#windows).
- Le lanceur fait partie de chaque release (`sandboxer-lanceur-windows-x86_64.exe`) avec un numéro de version à part ; il ne se met à jour que si ce numéro change.

Même organisation sous Linux, avec un lanceur et des binaires par version.

### Android : une seule application qui change de version

Android n’installe qu’une version d’une application à la fois pour un identifiant donné. Le sélecteur fait donc remplacer l’application installée par la version choisie, plus ancienne ou plus récente.

Difficulté : Android refuse d’installer un APK dont le `versionCode` est **plus petit** que celui de la version installée, sauf à désinstaller d’abord, ce qui effacerait aussi les réglages et les APK gardés par l’application. Il accepte en revanche un `versionCode` **égal**. Proposition :

- **Tous les APK portent le même `versionCode`** (par exemple 1). Le numéro de build et le hash sont dans `versionName` et dans l’application. Passer à n’importe quelle version, plus ancienne ou plus récente, est alors une simple mise à jour pour Android : un toucher de confirmation, sans désinstallation, et les données de l’application sont conservées.
- Les APK des anciennes versions sont gardés dans le dossier privé de l’application, selon le réglage « Anciennes versions à garder ». Ce dossier survit aux changements de version puisque l’application n’est jamais désinstallée.
- Les réglages sont communs à toutes les versions sur Android : une version doit ignorer les réglages qu’elle ne connaît pas, et utiliser une valeur par défaut pour ceux qui manquent.
- **À vérifier sur un appareil** dès la première étape Android : installer un build plus ancien par-dessus un plus récent avec le même `versionCode`. Si un appareil le refuse, le repli est de désinstaller puis de réinstaller la version choisie, en gardant les APK dans le dossier Téléchargements pour qu’ils survivent à la désinstallation.

## Mise à jour automatique

**Décidé : la recherche se fait à la demande.** Aucune requête réseau au démarrage. Sur le bouton « Rechercher une mise à jour » (dans le lanceur, dans l’écran « Versions » et dans « À propos / Mises à jour »), le lanceur, ou l’application sur Android, lit la liste des releases (`https://api.github.com/repos/sinikebe/sandboxer/releases`) et retient, pour la branche de la version utilisée, la release publiée de plus grand numéro de build, sans se fier au drapeau « latest » de GitHub. Si ce numéro est plus grand que celui de la version utilisée, il propose « dev · 58 disponible : mettre à jour » avec les notes des commits concernés. Rien ne s’installe sans clic. Le fichier téléchargé est vérifié contre le SHA-256 du manifeste avant toute installation. Mettre à jour revient à choisir la dernière version dans le sélecteur.

### Windows

Avec le lanceur fixe, deux mises à jour différentes existent : celle de l’application (à chaque build) et celle du lanceur (rare).

**Mise à jour de l’application.** Aucun fichier en cours d’exécution n’est remplacé :

1. Télécharger l’application avec WinHTTP (inclus dans Windows) dans `versions/dev-58.part/`, vérifier le SHA-256 (API BCrypt de Windows), puis renommer le dossier en `versions/dev-58/`. Un dossier `.part` restant après une interruption est simplement supprimé au démarrage suivant.
2. Écrire le nouveau numéro dans `actuelle.txt.tmp`, puis remplacer `actuelle.txt` en une seule opération (`MoveFileEx` avec remplacement). Une interruption laisse soit l’ancien fichier, soit le nouveau, jamais un fichier vide.
3. La version précédente reste dans son dossier et reste la **version de repli**.
4. Au lancement d’une version qui n’a pas encore fait ses preuves, le lanceur attend que l’application écrive un fichier témoin `demarrage-ok` dans son dossier, une fois sa fenêtre ouverte et son premier pas de simulation effectué. Ce témoin, écrit par l’application elle-même, est plus fiable qu’un signal d’inactivité de la fenêtre (`WaitForInputIdle`), qui peut arriver avant que l’initialisation ait réussi.
5. Si le processus se termine en erreur ou si le témoin n’arrive pas dans le délai prévu (par exemple 30 secondes), le lanceur remet la version de repli dans `actuelle.txt` et l’annonce. La version de repli n’est jamais supprimée automatiquement tant que la nouvelle n’a pas écrit son témoin.

**Mise à jour du lanceur.** Le problème signalé en relecture : avec deux renommages successifs d’un exécutable en cours d’exécution, une interruption entre les deux fait disparaître `sandboxer.exe`, et aucun code de reprise ne peut alors s’exécuter puisque c’est ce fichier qu’on lance. On l’évite en ne remplaçant jamais le lanceur pendant qu’il tourne :

1. Le lanceur télécharge et vérifie le nouveau lanceur sous `sandboxer.exe.new`, puis démarre l’application et se termine (il ne reste pas ouvert pendant l’utilisation).
2. L’application, une fois son témoin écrit, voit `sandboxer.exe.new` et remplace `sandboxer.exe` en une seule opération (`MoveFileEx` avec remplacement, ou `ReplaceFile` en gardant une copie `sandboxer.exe.old`). Comme le lanceur ne tourne plus, Windows autorise ce remplacement direct, sans étape où le fichier manque.
3. Au démarrage suivant, le nouveau lanceur supprime `sandboxer.exe.old`. Si le remplacement a échoué, `sandboxer.exe` est toujours l’ancien lanceur, qui réessaiera.

Sans lanceur fixe (si l’on revenait à un exécutable unique), la procédure par renommage ne serait pas sûre pour les raisons ci-dessus et demanderait la même séparation.

Contraintes :

- Le dossier de l’exécutable doit être inscriptible : pas `Program Files`, mais un dossier personnel (Bureau, `Documents`, `%LOCALAPPDATA%\Sandboxer`).
- Le premier téléchargement du lanceur depuis le navigateur déclenche l’avertissement SmartScreen, car l’exécutable n’est pas signé. Les mises à jour suivantes, téléchargées par l’application elle-même, ne portent pas la marque « provenant d’Internet » et ne le déclenchent pas. Un antivirus peut toutefois se méfier d’un exécutable qui se remplace. Signer le code supprimerait ces avertissements mais coûte un certificat ; non nécessaire pour des tests personnels.

### Android

Android interdit à une application de se remplacer en silence hors Play Store. Le mieux possible :

1. Télécharger l’APK avec `HttpURLConnection` dans le dossier privé de l’application (où sont aussi gardées les anciennes versions) et vérifier le SHA-256.
2. Le confier à l’installeur système (`PackageInstaller`, ou `ACTION_VIEW` via un `FileProvider`). Permission `REQUEST_INSTALL_PACKAGES` déclarée.
3. La première fois, Android demande d’autoriser « Installer des applis inconnues » pour Sandboxer. Ensuite, chaque mise à jour ou changement de version demande une confirmation d’un toucher.

Contraintes :

- **Décidé : une clé privée, la même du premier APK de l’application unifiée à tous les suivants.** Android refuse une mise à jour signée par une autre clé, et changer de clé plus tard bloquerait la mise à jour des installations existantes. Une clé de test distribuée publiquement, comme celle de `claude-android`, permettrait à n’importe qui de signer des APK portant la même identité ; elle est écartée.
- La chaîne de publication accède à la clé par les **secrets de l’intégration continue** (fichier de clés encodé en base64 et mots de passe).
- **Sauvegarder la clé hors de GitHub** (gestionnaire de mots de passe ou support chiffré). Un secret GitHub ne peut pas être relu après enregistrement : sans copie, perdre l’accès au dépôt ou écraser le secret rendrait impossible toute mise à jour des installations existantes.
- Nouvel identifiant d’application (par exemple `fr.sandboxer.application`) : elle s’installe à côté des APK actuels, qu’on désinstalle ensuite à la main.

### Linux et web

**Décidé : la version 1 vise aussi Linux et le web.**

- **Linux** : même organisation que Windows (lanceur fixe et dossiers de versions, AppImage). Le remplacement du lanceur est plus simple, car on peut renommer un fichier par-dessus un exécutable en cours d’exécution en une seule opération.
- **Web** : l’application est compilée en WebAssembly avec Emscripten, depuis les mêmes sources et la même coquille SDL2 ; les six moteurs y sont, sur CPU comme ailleurs (la page WebGPU actuelle de Claude Margolus reste un prototype séparé). Elle est publiée sur GitHub Pages et n’a pas besoin de mécanisme de mise à jour : recharger la page donne la dernière version.
- **Sélecteur de version sur le web** : chaque build est publié dans son propre chemin, rangé par branche :

  | Adresse | Contenu |
  |---|---|
  | `/` | redirige vers la dernière version de `main` ; tant que `main` n’a pas de version, vers `dev`, sinon vers la branche par défaut |
  | `/<identifiant>/` | redirige vers la dernière version de cette branche, par exemple `/dev/` |
  | `/<identifiant>/<numéro>/` | une version précise, par exemple `/dev/57/` |
  | `/versions.json` | liste des branches et de leurs versions, avec titres et notes |

  L’écran « Versions » du web lit `versions.json` (ce qui évite la limite de requêtes de l’API GitHub) et change simplement d’adresse. Une adresse de branche (`/dev/`) donne un lien stable vers « le dernier dev ».
- **Reconstruction du site** : une page GitHub Pages est remplacée en entier à chaque déploiement. Après chaque publication, suppression de branche ou application de la limite, le workflow reconstruit tout le site à partir des `sandboxer-web.zip` des releases existantes, puis le déploie. Comme chaque déploiement part de l’état complet des releases, il suffit que le dernier aboutisse : ici, un groupe de concurrence qui annule un déploiement en attente au profit du suivant est le bon comportement. Une version supprimée disparaît donc du site au déploiement suivant.
- **Taille** : le site est limité à 1 Go. Avec quelques Mo par version web, la limite laisse plusieurs centaines de versions ; si l’on s’en approche, les plus anciennes versions des branches autres que `main` et `dev` perdent d’abord leur copie web (elles restent dans leur release).
- **Fils de calcul sur le web** : les fils WebAssembly exigent `SharedArrayBuffer`, donc une page isolée (en-têtes COOP et COEP), que GitHub Pages ne permet pas de configurer. Deux possibilités : un petit service worker qui ajoute ces en-têtes (solution courante, à vérifier sur les navigateurs visés), ou des moteurs sur un seul fil dans la version web. Le rapport du banc indique le nombre de fils réellement utilisé, ce qui évite de comparer des mesures web et natives sans le savoir.

## Vérifications

Scénarios à tester avant de considérer chaque partie comme terminée :

- **Publication** : deux pushs rapprochés, dont un qui ne touche que des documents ; trois pushs pendant une construction ; un build en échec suivi d’un build réussi (ses notes doivent inclure les commits du build en échec) ; la relance d’un ancien workflow (la release existante et le canal ne bougent pas).
- **Mise à jour Windows** : parcours complet ; interruption pendant le téléchargement ; interruption pendant le changement d’`actuelle.txt` ; nouvelle version qui plante au démarrage (retour à la version de repli) ; mise à jour du lanceur.
- **Android** : installer deux releases successives sur le même appareil et vérifier que la seconde se met en place sans désinstallation ; puis revenir à la plus ancienne (même `versionCode`) et vérifier qu’elle s’installe sans désinstallation et que les APK gardés sont toujours là.
- **Versions gardées** : avec le réglage à 2, utiliser successivement quatre versions puis relancer la plus ancienne ; vérifier que la version supprimée est bien la moins récemment utilisée, et que la version en cours et la version de repli ne sont jamais supprimées.
- **Moteurs** : sur le même appareil, chaque moteur adapté à l’interface commune retrouve les temps du banc et l’empreinte de son prototype d’origine.
- **Branches** : un push sur une nouvelle branche crée son groupe dans le sélecteur et son chemin web ; la suppression de la branche retire ses releases, ses tags et ses chemins web ; une onzième version sur `dev` supprime la plus ancienne de `dev` ; une version supprimée en ligne mais présente sur un appareil reste utilisable avec la mention « supprimée en ligne » ; la tâche quotidienne nettoie une branche supprimée sans événement.
- **Web** : la racine du site ouvre la dernière version de `main` (ou de la branche qui la remplace) ; une ancienne version s’ouvre depuis le sélecteur ; le nombre de fils affiché par le banc correspond à ce que le navigateur permet.
- **Scènes** : une scène incompatible avec un moteur (tube en U avec LBM) est signalée avant le lancement.

## Étapes proposées

1. Fusion de `implementations/` dans `conception`, interface `SbxMoteur`, contrat de scène et scènes communes, adaptateurs des six moteurs, coquille SDL2 commune, **banc de mesure minimal** pour vérifier qu’aucun moteur ne régresse pendant le passage à l’interface. Application Windows, Linux et web construite à la main.
2. Workflow GitHub Actions déclenché à chaque push sur toute branche (tags `branche/<identifiant>/build-<numéro>`), workflow de suppression de branche, limite de 10 sur `main` et `dev`, tâche quotidienne de rapprochement ; constructions en parallèle, releases complètes en brouillon puis publiées, tag sur le commit compilé, manifeste et historique ; convention des notes dans les messages de commit, ajoutée à `AGENTS.md`.
3. Écran « À propos / Mises à jour » : version, hash, historique, lien vers la note.
4. Lanceur Windows fixe : écran « Versions », un dossier par version, recherche de mise à jour à la demande, témoin de démarrage et repli, anciennes versions gardées selon le réglage, mise à jour du lanceur par l’application.
5. Application Android unique, signée par la clé privée, avec sélecteur de version (même `versionCode` pour tous les APK, à vérifier sur appareil), recherche à la demande et anciennes versions gardées.
6. Lanceur Linux (AppImage) et site web avec un chemin par build et le sélecteur de version.
7. Chemin GPU de Claude Margolus (Direct3D 11), après la version 1.

## Questions réglées

1. Architecture : **A**, une application avec tous les moteurs.
2. Coquille : **SDL2 commune**.
3. Claude Margolus : **CPU d’abord**, GPU ensuite.
4. Clé de signature Android : **clé privée dans les secrets de l’intégration continue**, sauvegardée hors de GitHub.
5. Vérification des mises à jour : **à la demande**.
6. Scènes : **toutes communes**, aucune scène propre à un moteur.
7. Choix de version : **un sélecteur sur toutes les plateformes**, sans lancement côte à côte ni application de comparaison Android.
8. Anciennes versions : **un réglage du nombre gardé**, en supprimant la moins récemment utilisée.
9. Plateformes de la version 1 : **toutes**, Windows, Android, Linux et web.
10. Moteurs livrés : **les six**.
11. Versions par branche : **toutes les branches publient**, une branche supprimée emporte ses versions, **10 versions gardées sur `main` et `dev`**.
12. Modèle de branches : **`main` par défaut, `dev` juste avant `main`, branches de fonctionnalité**, fusions vers `dev` **sans squash**.

## Questions ouvertes

Aucune question de conception ne reste ouverte. Restent des points à vérifier pendant la réalisation : l’installation d’un APK plus ancien avec le même `versionCode`, la file d’attente de GitHub Actions, et les fils de calcul sur le web.
