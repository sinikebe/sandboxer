# Choix techniques

Les choix portent sur la première démo et sur les briques que de futurs jeux pourront réutiliser. [Définition du besoin](besoin.md)

Plusieurs variantes d’une même brique peuvent être testées en parallèle. Consigne les essais, les résultats et les compromis dans « Options et justification ». Compare les variantes sur des scénarios communs quand c’est pertinent.

Sous « Choix technique retenu », inscris uniquement l’intitulé de la variante retenue, ou une liste d’intitulés si plusieurs variantes sont maintenues. Explique dans « Options et justification » les forces, les limites et les cas d’usage de chacune.

## Plateforme d’exécution

Définit où la démo se lance et quels environnements serviront à l’évaluer.

### Choix technique retenu

À définir

### Options et justification

- Une application native donne accès aux API et aux outils de profilage du système cible. Il faut préparer une distribution adaptée aux systèmes pris en charge.
- Une démo web se lance depuis un navigateur. Les capacités graphiques et les performances doivent être vérifiées sur les navigateurs et le matériel visés.

## Langage et chaîne d’outils

Détermine comment développer, compiler et profiler le simulateur.

### Choix technique retenu

À définir

### Options et justification

- Un langage compilé vers du code natif ou WebAssembly permet de travailler directement sur la disposition des cellules en mémoire. Comparer la sûreté mémoire, les outils de profilage et la facilité d’intégration.
- Un langage pris en charge par un moteur de jeu peut réduire le travail d’intégration et de rendu. Mesurer le coût des boucles sur la grille dans cet environnement.

## Représentation du monde

Définit comment stocker et consulter l’état de chaque pixel de la simulation.

### Choix technique retenu

À définir

### Options et justification

L’identifiant de matériau renvoie à une définition commune qui peut contenir des propriétés telles que la densité relative. Chaque pixel peut aussi porter un état local propre à son matériau. Par exemple, une future règle d’évaporation pourrait lire la température d’un pixel d’eau et l’humidité des pixels d’air voisins.

- Une grille dense en mémoire contiguë simplifie l’accès aux voisins et favorise les parcours séquentiels.
- Une grille découpée en blocs permet d’écarter du calcul les zones stables si leur réactivation est fiable. Elle ajoute du suivi et des échanges aux frontières des blocs.
- Une structure par pixel regroupe l’identifiant et les valeurs locales au même endroit. Des tableaux séparés permettent aux règles qui utilisent seulement les identifiants de parcourir moins de données.
- Un identifiant de matériau codé sur un octet par cellule réduit la grille de la démo à environ 2 Mo et limite la bande passante mémoire. L’état local est alors rangé dans des tableaux séparés et le nombre de matériaux est limité à 256.

## Modèle de simulation des matériaux

Définit la chute du sable, l’écoulement de l’eau et leur interaction avec l’air et les bords de la scène.

### Choix technique retenu

À définir

### Options et justification

- Une densité relative par matériau permet de départager deux pixels superposés. Le sable étant plus dense que l’eau, un grain peut échanger sa place avec le pixel d’eau juste en dessous. Le pixel d’eau remonte dans la case libérée et le nombre de pixels d’eau reste constant.
- Une table de règles par paire de matériaux permet de définir le même échange et de traiter des cas particuliers si la démo en demande. Comparer cette option à un ordre de densité simple lorsque les autres interactions seront définies.

## Bords de la scène et air

Définit ce qui se passe à la limite de la grille et comment l’air se comporte.

### Choix technique retenu

À définir

### Options et justification

- Des bords solides traitent les cellules hors de la grille comme un matériau immobile. Le sable et l’eau s’accumulent contre les bords et le nombre de pixels de chaque matériau reste constant.
- Des bords ouverts laissent sortir un pixel qui franchit la limite de la grille. Il faut alors compter les pixels perdus dans les tests de conservation.
- Un air considéré comme du vide n’a pas de règle propre. Il occupe les cases libérées et ne coûte aucun calcul.
- Un air traité comme le matériau le moins dense participe aux mêmes échanges que le sable et l’eau. Il peut porter un état local, comme l’humidité évoquée dans « Représentation du monde ». Mesurer le coût de ces cellules, qui occupent la plus grande partie de la scène.

## Mise à jour de la grille

Définit quelles cellules sont lues et écrites pendant un pas, et comment départager deux déplacements qui visent la même cellule.

### Choix technique retenu

À définir

### Options et justification

- Une mise à jour sur place limite le stockage supplémentaire. L’ordre du parcours peut créer un biais ou déplacer un même pixel plusieurs fois pendant un pas.
- Deux tampons permettent de lire un état commun à tout le pas. Il faut résoudre les conflits d’écriture et mesurer le coût du tampon supplémentaire.
- Une mise à jour par voisinages de 2 × 2 cellules, décalés d’une cellule en diagonale d’un pas à l’autre (partitionnement de Margolus), n’échange des pixels qu’à l’intérieur d’un même voisinage. Les voisinages ne se chevauchent pas, ce qui supprime les conflits d’écriture et permet de les traiter en parallèle. Chaque pixel ne fait que changer de place, ce qui conserve par construction le nombre de pixels d’eau. Vérifier que l’alternance ne laisse pas de motifs visibles et que la vitesse de chute reste satisfaisante.

## Aléa et déterminisme

Définit comment départager des déplacements équivalents, par exemple un grain qui peut glisser à gauche ou à droite, et comment rejouer une simulation à l’identique.

### Choix technique retenu

À définir

### Options et justification

- Une alternance fixe, par exemple selon la parité du pas ou de la colonne, ne demande aucun générateur et reste reproductible. Vérifier qu’elle ne crée ni motif visible ni dérive vers un côté.
- Un générateur pseudo-aléatoire à graine fixe rend les tirages reproductibles d’une exécution à l’autre. En calcul parallèle, la suite des tirages ne doit pas dépendre de l’ordre d’exécution.
- Un hachage de la position, du numéro de pas et d’une graine donne un tirage propre à chaque cellule sans état partagé. Il convient au calcul parallèle et permet de comparer pixel à pixel une variante optimisée à la référence. Mesurer son coût par cellule.

## Exécution du calcul

Définit comment répartir le travail de simulation sur le matériel disponible.

### Choix technique retenu

À définir

### Options et justification

- Un calcul sur CPU, sur un seul fil d’exécution, fournit une base de comparaison. Le parallélisme CPU peut répartir les cellules par blocs si les écritures aux frontières sont coordonnées.
- Un calcul sur GPU peut traiter un grand nombre de cellules en parallèle. Comparer le coût des passes de calcul, de la synchronisation et des transferts nécessaires au rendu ou à la lecture de l’état. La démo compte environ 2 millions de cellules (1920 × 1080), un volume adapté à ce parallélisme.

## Cadence de simulation

Définit quand faire avancer le monde par rapport à l’affichage.

### Choix technique retenu

À définir

### Options et justification

- Un pas fixe indépendant du rendu facilite la comparaison des résultats pour un même nombre de pas. Il faut définir comment rattraper un retard quand une image prend plus de temps.
- Une mise à jour par image simplifie la boucle de la démo. La vitesse de la simulation varie alors avec la cadence d’affichage si chaque mise à jour représente le même temps simulé.

## Initialisation de la scène

Construit la couche de sable et le creux rempli d’eau dans un état de départ reproductible.

### Choix technique retenu

À définir

### Options et justification

- Une génération à partir de paramètres permet d’ajuster la forme du creux et la quantité d’eau avec peu de données.
- Une carte de matériaux, par exemple une image indexée, permet de dessiner et de relire précisément une scène. Elle demande une convention pour associer ses valeurs aux matériaux.

## Rendu 2D

Affiche les matériaux de la grille en gardant leurs déplacements lisibles à l’échelle du pixel.

### Choix technique retenu

À définir

### Options et justification

- Convertir la grille en texture à chaque image facilite la lecture des couleurs de matériaux. Mesurer le coût de la conversion et de l’envoi de la texture.
- Exploiter une grille de matériaux déjà sur le GPU peut éviter une copie vers le CPU lorsque la simulation s’y exécute. Évaluer les API disponibles sur la plateforme cible.

## Intégration dans des jeux

Définit comment la démo et de futurs jeux lancent la simulation, la font avancer et accèdent à l’état du monde.

### Choix technique retenu

À définir

### Options et justification

- Un module interne isolé dans le même projet permet de vérifier les points d’intégration avec la démo tout en laissant l’interface évoluer.
- Une bibliothèque intégrable dès le départ rend cette interface utilisable par un autre projet. Elle demande de choisir plus tôt le format de distribution et les modalités d’accès à la grille, dont le coût d’éventuelles copies.

## Validation des règles

Vérifie que les optimisations préservent les comportements définis à l’échelle du pixel.

### Choix technique retenu

À définir

### Options et justification

- Utiliser de petites scènes aux états attendus pour isoler une chute, un écoulement ou un conflit de déplacement. Ajouter les invariants pertinents une fois les règles définies.
- Comparer les variantes optimisées à une implémentation de référence simple, exécutée sur CPU sur un seul fil d’exécution, sur les mêmes scènes. Définir quand une comparaison pixel à pixel est pertinente selon les règles d’ordre de mise à jour et d’aléa retenues.

## Mesure des performances

Permet de comparer les options sur des scénarios et du matériel identiques.

### Choix technique retenu

À définir

### Options et justification

- Un banc de mesure sans rendu isole le temps par pas de simulation et le coût mémoire. Selon le mode de calcul, choisir des mesures CPU ou GPU adaptées.
- Une mesure dans la démo rend compte aussi du rendu, des transferts et de la cadence affichée. Comparer une scène peu active et une scène où une grande partie des pixels évoluent.
