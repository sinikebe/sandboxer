# Définition du besoin

## Objectif

Sandboxer doit fournir une simulation au pixel près que des jeux pourront réutiliser plus tard. La première étape est de montrer cette simulation dans une scène de démonstration simple.

## Scène de démonstration

La scène représente un monde 2D vu de côté. Une couche de sable forme le sol. Dans un coin, un creux dans le sable contient de l’eau. L’air occupe le reste de la scène, avec un comportement simple.

Pour cette première démo, on part sur une scène de 1920 × 1080 pixels.

La démonstration doit permettre d’observer comment la répartition du sable et de l’eau évolue pixel par pixel dans ce monde.

## Critère de validation proposé

Au démarrage, on distingue la couche de sable, l’air au-dessus et l’eau dans le creux. Lorsque la simulation évolue, les changements de position du sable ou de l’eau sont visibles individuellement à l’échelle du pixel.

## Performance

La performance est l’exigence la plus importante de Sandboxer. La simulation doit s’appuyer sur les techniques les plus efficaces disponibles afin de simuler précisément les interactions entre le sable, l’eau et l’air, pixel par pixel.

La précision ne doit pas être sacrifiée pour gagner en vitesse. Chaque choix de conception sera d’abord évalué selon son effet sur la performance.

## Questions ouvertes

- Quels comportements du sable et de l’eau veut-on montrer dans cette scène ?
- Quelle situation de départ rendra ces comportements visibles ?
- Combien de mises à jour par seconde faut-il viser et sur quel matériel ?
