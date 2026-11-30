# Prototypes Claude, version Android

Une seule appli Android (`bin/sandboxer-claude.apk`) qui embarque les trois moteurs des prototypes Claude, au choix depuis l'écran :

| Bouton « moteur » | Cœur C repris tel quel | Prototype PC |
|---|---|---|
| Margolus | `../claude/c/sim.h` | [../claude](../claude/README.md) |
| Pression | `../claude-pression/c/pression.h` (une passe tous les 4 pas) | [../claude-pression](../claude-pression/README.md) |
| LBM | `../claude-lbm/lbm.h` (g = 10⁻⁴, τ = 0,6) | [../claude-lbm](../claude-lbm/README.md) |

Les versions PC ne sont pas touchées : ce dossier ne fait que **lire** leurs en-têtes. Leurs Makefile, l'exe Windows et leurs résultats restent tels quels.

## Installer

1. Copier `bin/sandboxer-claude.apk` sur le téléphone (câble, Drive, mail…).
2. L'ouvrir et autoriser l'installation d'applis de cette source quand Android le demande.

Android 7.0 (API 24) ou plus récent, processeur ARM 64 bits (`arm64-v8a`) ou émulateur `x86_64`. L'appli s'affiche en paysage.

L'APK est signé avec une **clé de test publique** (`cle-debug.keystore`, mot de passe `android`). Elle ne protège rien ; elle sert seulement à ce qu'une nouvelle version s'installe par-dessus l'ancienne.

## Utiliser

Barre du haut, chaque bouton fait défiler ses valeurs :

- **Moteur** : Margolus, Pression, LBM. La simulation repart de la scène choisie.
- **Scène** : besoin (sol de sable et creux d'eau), active (nuage de sable et d'eau qui tombe), barrage (colonne d'eau qui s'effondre).
- **Pinceau** : air, eau, sable, roche, en touchant l'écran (plusieurs doigts possibles). Avec le LBM, seul le sable se peint, et seulement dans l'air : ajouter de l'eau demanderait de créer des distributions et une interface dans le LBM.
- **Pas par image** : 1 à 64.
- **Fils** : nombre de fils de calcul (1, 2, 4… jusqu'au nombre de cœurs).
- **Pause**, **Réinit.**
- **Mesurer** : mêmes conditions que la version Windows (1920 × 1080, scène active, 300 pas, graine 1) pour le Margolus sur 1 fil et sur plusieurs fils, avec **validation de l'empreinte** contre la référence C du PC (`7be7c4a1`). Puis la pression en 1920 × 1080 et le LBM en 480 × 270. Le résultat reste affiché en bas à gauche.

En bas à gauche : moteur, taille de la grille, fils, temps moyen par pas et images par seconde.

Taille de la grille : un pixel de simulation pour 2 × 2 pixels d'écran (Margolus, Pression), 4 × 4 pour le LBM (environ 93 octets par cellule au lieu de 1). La passe de pression code x et y sur 11 bits : la grille est limitée à 2047 de côté.

## Fichiers

- `jni/moteurs.h` : interface commune aux trois moteurs.
- `jni/scenes.h` : scènes, pinceau, couleurs, pas de Margolus réparti sur les fils (mêmes lignes de blocs que la version Windows, même résultat quel que soit le nombre de fils).
- `jni/margolus.c`, `jni/pression.c`, `jni/lbm.c` : un fichier par moteur, chacun inclut le cœur PC correspondant.
- `jni/pool.c` : fils de calcul (pthreads, deux barrières par pas, les fils dorment entre deux images).
- `jni/mesure.c` : le bouton « Mesurer ».
- `jni/jni_sandboxer.c` : passerelle JNI vers `fr.sandboxer.claude.Natif`.
- `jni/essai_pc.c` : essai des moteurs Android sur un PC Linux, sans Android.
- `java/fr/sandboxer/claude/` : l'activité (interface, fil de rendu, `SurfaceView`) et les déclarations natives.
- `sans-ndk/` : en-têtes minimaux et bibliothèques factices pour compiler sans le NDK (voir plus bas).
- `construire.sh` : construit l'APK.

## Construire

Depuis Linux (Ubuntu 24.04) :

```sh
sudo apt-get install clang lld openjdk-21-jdk-headless android-sdk-platform-23 aapt dalvik-exchange zipalign apksigner
cd prototypes/claude-android
./construire.sh                                   # écrit bin/sandboxer-claude.apk
ANDROID_NDK_HOME=/chemin/vers/ndk ./construire.sh # avec le NDK : OpenMP actif
```

Essai des moteurs sur PC, sans Android :

```sh
cd jni
gcc -O2 -std=c11 -fopenmp -o essai_pc essai_pc.c margolus.c pression.c lbm.c pool.c mesure.c -lm -lpthread && ./essai_pc
```

### Avec ou sans NDK

Le NDK d'Android (compilateur, libc bionic, OpenMP) se télécharge seulement depuis `dl.google.com`, que l'environnement cloud où l'APK a été construit ne peut pas joindre. L'APK livré est donc construit **sans NDK** :

- clang du système, cible `aarch64-linux-android24` et `x86_64-linux-android24` ;
- `sans-ndk/include/` déclare les quelques fonctions de la libc utilisées (malloc, memcpy, pthread, clock_gettime, snprintf…) ;
- `sans-ndk/libc.c` et `libm.c` produisent des bibliothèques factices qui portent le nom de la libc et de la libm d'Android, seulement pour l'édition de liens. Elles ne sont pas dans l'APK : sur le téléphone, ce sont les vraies fonctions de bionic qui sont appelées.

Conséquence : sans OpenMP, la **passe de pression et le LBM tournent sur un seul fil**. Le Margolus, lui, est réparti sur plusieurs fils par `pool.c` dans les deux cas. Avec le NDK (`ANDROID_NDK_HOME`), `construire.sh` compile les mêmes sources avec `-fopenmp -static-openmp` et le bouton « Fils » règle aussi OpenMP. Ce chemin n'a pas pu être essayé faute de NDK.

## Ce qui a été vérifié, et ce qui ne l'a pas été

Vérifié dans le conteneur cloud (Intel Xeon, 4 cœurs, 30/11/2026) :

- `essai_pc` : empreinte du Margolus **identique à la référence PC** (`7be7c4a1`) sur 1 et 4 fils ; les trois moteurs démarrent sur les trois scènes, le pinceau et le rendu marchent ; masse d'eau du LBM exacte.
- Mesures de `essai_pc` sur ce Xeon, pour comparer plus tard au téléphone (ms par pas) : Margolus 1920 × 1080 0,98 (1 fil) et 0,33 (4 fils) ; pression 1920 × 1080 1,79 ; LBM 480 × 270 2,34 sur 1 fil, 0,82 avec OpenMP sur 4 fils.
- L'APK se construit, `apksigner verify` passe (signatures v2 et v3), `aapt dump badging` lit le manifeste. Les bibliothèques natives ne dépendent que de `libc.so` et `libm.so` et n'appellent que des fonctions présentes dans bionic depuis l'API 24. Segments alignés sur 16 Ko (téléphones à pages de 16 Ko).
- Les versions PC compilent toujours et leurs tests passent : `claude/c`, `claude-pression/c`, `claude-lbm`, et l'exe Windows (`claude/windows`, mingw-w64), sans rien modifier dans leurs dossiers.

**Pas vérifié** : l'appli n'a tourné ni sur un téléphone ni dans un émulateur (aucune image système Android n'est téléchargeable ici). Les temps sur téléphone restent à mesurer avec le bouton « Mesurer ».
