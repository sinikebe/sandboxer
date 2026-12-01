# Prototype C++ Flux Tuile

Ce moteur expérimental est disponible dans l'application de test.
Dans l'application de test, choisir **C++ FLUX TUILE**. La touche **M** permet
de désactiver ou de réactiver la passe de pression pendant la simulation.

## Fonctionnement

- Chaque cellule porte son matériau, sa température et son humidité dans un mot
  de 32 bits. Les échanges de blocs Margolus 2 × 2 déplacent les trois valeurs
  ensemble. Les tuiles de 32 × 32 au repos ne sont pas parcourues ; les tuiles
  actives peuvent être traitées en parallèle.
- Quand un grain soulève de l'eau au bord d'un bassin, la passe de surface du
  moteur Margolus déplace cette eau vers la surface et fait descendre le jet de
  sable. Elle évite que l'eau remonte le long du jet.
- La pression agit à l'échelle d'une nappe d'eau. Une longue rangée d'eau
  déclenche une recherche de sa composante connexe, y compris à travers les
  passages étroits. La passe échange un pixel d'eau d'une surface haute avec
  un pixel d'air au-dessus d'une surface plus basse de la même nappe. L'eau et
  les états locaux sont conservés exactement. La passe a lieu tous les huit
  pas tant qu'elle trouve des transferts, puis tous les 32 pas au repos.
- Après un transfert, une impulsion latérale de trois pas peut déplacer l'eau
  de proche en proche sur une surface soutenue. Elle conserve elle aussi les
  pixels et leur état.

Les petites gouttes isolées restent confiées aux échanges locaux. Ce modèle
n'est pas un solveur hydrodynamique complet : la passe de pression effectue
des transferts non locaux, et une nappe étroite sans rangée d'au moins 16
pixels d'eau ne bénéficie pas de cette passe. Les pics de temps liés à la
recherche des nappes doivent encore être comparés sur les machines de test.

## Vérifier

Depuis ce dossier, `make test` compare le noyau compact au Margolus de
référence et vérifie la conservation des matériaux, le transport de l'état,
le sable immergé, la mise à niveau d'un tube en U et un jet continu de sable.

Depuis la racine du dépôt, après avoir construit l'application :

```sh
./build/sandboxer --moteur cpp-flux-tuile --scene chute --taille 960X540
./build/sandboxer-banc --largeur 1920 --hauteur 1080 --echauffement 100 \
  --mesures 300 --scenes chute,nuage \
  --moteurs cpp-flux-tuile,cpp-margolus-etat,claude-pression --fils 16
```

Pour reproduire l'interaction sable/eau de l'issue #14, maintenir le pinceau
de sable près du haut du bassin dans la scène **Chute de sable**.
