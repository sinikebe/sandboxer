# Sandboxer sur Android

L’application **Trois simulations** regroupe Sable et eau, Vases communicants et Margolus dans un seul APK. Elle fonctionne hors ligne et peut être installée seule ou à côté des trois applications individuelles. Les quatre APK ciblent les téléphones et tablettes Android 64 bits à partir d’Android 6 (API 23) et incluent les bibliothèques pour ARM64 et x86-64.

| Application | APK à installer |
|---|---|
| **Trois simulations** | [sandboxer-collection-android.apk](dist/sandboxer-collection-android.apk) |
| Sable et eau | [sandboxer-android.apk](../cpp-sdl2/dist/sandboxer-android.apk) |
| Vases communicants | [vases-communicants-android.apk](../vases-communicants/dist/vases-communicants-android.apk) |
| Margolus avec état local | [margolus-etat-android.apk](../margolus-etat/dist/margolus-etat-android.apk) |

## Jouer sur écran tactile

Ouvrir l’APK téléchargé sur le téléphone et autoriser son installation si Android le demande. L’application s’ouvre en paysage. Toucher ou faire glisser le doigt dans l’air pour déposer le matériau choisi.

Dans **Trois simulations**, l’application démarre avec Sable et eau. Appuyer sur **Simulation** dans la barre du bas pour choisir un autre moteur. Changer de simulation ouvre sa scène de départ. Choisir à nouveau la simulation en cours conserve la scène affichée.

La barre du bas donne accès à **Lecture / pause**, **Un pas** et **Matière**. Dans **Réglages**, on peut changer la vitesse, zoomer autour du dernier point touché ou réinitialiser la scène. Dans Vases communicants et Margolus, **Scène** permet aussi de changer d'expérience et de mode de simulation. **Réglages → Inspecter un pixel** affiche le matériau, la température et l’humidité du point touché.

## Compiler

Le projet utilise le wrapper Gradle 8.9, JDK 17, le SDK Android 35, le NDK r28c, CMake 3.22.1 et SDL 2.32.10. Depuis ce dossier sous Linux ou macOS, avec les outils en ligne de commande du SDK dans le PATH et `ANDROID_HOME` pointant vers le SDK, lancer les commandes suivantes.

```sh
sdkmanager "platforms;android-35" "build-tools;35.0.0" "ndk;28.2.13676358" "cmake;3.22.1" "platform-tools"
./prepare-sdl.sh
./gradlew :app:assembleDemo
```

Le script récupère l’archive source officielle de SDL2 dans `vendor/` et vérifie sa somme SHA-256. Android Studio peut ouvrir ce dossier après cette étape. Gradle construit un APK optimisé par variante et le signe avec la clé de développement Android locale. Les binaires produits se trouvent dans `app/build/outputs/apk/{collection,pixels,vases,margolus}/demo/`.

Pour construire uniquement l’application **Trois simulations**, utiliser `./gradlew :app:assembleCollectionDemo`. Pour l’installer sur un appareil connecté, utiliser `./gradlew :app:installCollectionDemo`.

Pour compiler ou installer seulement les vases communicants sur un appareil connecté avec le débogage USB activé, utiliser `./gradlew :app:assembleVasesDemo` ou `./gradlew :app:installVasesDemo`. Les noms des deux autres variantes sont `Pixels` et `Margolus`. Android exige la même clé de signature pour mettre à jour une installation existante.

## Intégration

L’activité Android et le pont SDL se trouvent dans `app/src/main/`. CMake sélectionne les fichiers C++ du prototype correspondant. Le noyau de simulation, les scènes et leurs dimensions sont ceux de la version PC. La barre tactile envoie les commandes déjà reconnues par la simulation. Les builds Windows et Linux utilisent leurs propres Makefiles.
