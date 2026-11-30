# Remarques sur la conception de l’application de test

Remarques validées le 30 novembre 2026 à partir du [document de conception](application-de-test.md) à la révision `1e04f8f`. La V1 part de l’option A, avec une application unique par plateforme, une interface SDL2 commune et les moteurs sur CPU.

## Publication des versions

Chaque push sur `conception` entre dans la file de compilation, y compris lorsqu’il touche uniquement à la documentation. Chaque build qui passe les tests publie une release. Si un build échoue, la dernière release validée reste disponible. La prochaine publication reprend les notes de tous les commits depuis cette release.

Le tag de chaque release pointe vers le commit réellement compilé. Le workflow rend la release visible une fois les binaires des plateformes prévues, le manifeste et l’historique en place. La publication est sérialisée et le canal de mise à jour avance par numéro de build. Lorsqu’un ancien workflow est relancé, la release déjà publiée et le numéro courant du canal sont conservés. [Concurrence dans GitHub Actions](https://docs.github.com/en/actions/how-tos/write-workflows/choose-when-workflows-run/control-workflow-concurrency)

Vérifier deux pushs rapprochés, dont un documentaire, ainsi que le cas d’un build en échec et la relance d’un build ancien.

## Reprise de la mise à jour Windows

Une interruption entre les deux renommages prévus peut faire disparaître `sandboxer.exe` du chemin de lancement. Le mécanisme de démarrage doit pouvoir reprendre le remplacement ou restaurer la dernière version utilisable après une interruption.

La sauvegarde est conservée jusqu’à ce que la nouvelle instance ait terminé son initialisation et confirmé qu’elle fonctionne. Vérifier le parcours de mise à jour complet, une interruption entre les renommages et un échec au démarrage de la nouvelle version. [Initialisation d’un processus sous Windows](https://learn.microsoft.com/fr-fr/windows/win32/api/winuser/nf-winuser-waitforinputidle)

## Signature Android

Signer le premier APK de l’application unifiée et les suivants avec la même clé privée. La chaîne de publication accède à cette clé via les secrets de l’intégration continue. Une clé de test distribuée publiquement permettrait à d’autres personnes de signer des APK portant la même identité, et changer de clé par la suite pourrait bloquer la mise à jour des installations existantes. [Signature des applications Android](https://developer.android.com/studio/publish/app-signing)

Installer deux releases successives sur le même appareil et vérifier que la seconde se met en place sans désinstallation.

## Historique et version des moteurs

`git log` fournit les commits et leurs notes. Le workflow utilise aussi les releases effectivement publiées et leurs tags pour associer chaque commit au premier build qui l’inclut. Le bandeau de mise à jour présente les notes entre le commit installé et celui de la version proposée, y compris les commits des builds qui ont échoué avant cette publication.

Pour identifier un moteur dans un rapport, partir du commit exact compilé et tenir compte de ses dépendances partagées. Le dernier commit de son seul dossier peut rester identique alors qu’une dépendance comme `sim.h` change son comportement. [Margolus Codex](https://github.com/sinikebe/sandboxer/blob/a2b31db749c281e7d9146a1ac8585ccfbf4f9b82/implementations/margolus-etat/world.cpp#L3) · [Pression Claude](../prototypes/claude-pression/c/pression.h#L43)

## Scènes communes et banc de mesure

Définir les dimensions, les matériaux et leur état initial dans le contrat de scène. L’application signale les incompatibilités avant le lancement. Le chargeur LBM actuel convertit par exemple la roche intérieure en air, ce qui change la géométrie d’un tube en U. [Chargeur LBM](../prototypes/claude-lbm/lbm.h#L95)

Inclure dès la V1 un banc minimal avec la petite chute de sable et le nuage dense. Pour chaque moteur, le rapport indique la scène, ses dimensions, la graine, les options, le nombre de fils et la version mesurée. Il donne la médiane et le 95e percentile du temps par pas, mesurés hors rendu sur le même appareil avec un protocole d’échauffement et d’échantillonnage commun. Ces mesures servent aussi à repérer une régression lors du passage à l’interface commune.
