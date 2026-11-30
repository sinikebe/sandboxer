# Prototype Claude : Margolus + passe de pression (non définitif)

Ce prototype reprend le cœur Margolus de `../claude/` sans le modifier et lui ajoute une **passe de pression** pour que l'eau se mette à niveau. Les deux prototypes existants n'y arrivent pas à grande échelle : un dôme d'eau reste après 20 000 pas (voir `../claude/comparaison/`).

## Principe

Tous les pixels d'eau sont identiques. Faire traverser une nappe à un volume d'eau revient donc à **retirer un pixel de la surface haute d'une nappe et à le poser à un endroit libre plus bas de la même nappe**. C'est le principe des vases communicants : la pression se transmet à travers l'eau connexe, quelle que soit sa forme (bassin, tube en U, dôme).

Une passe tous les `k` pas Margolus (`c/pression.h`) :

1. **Nappes.** Étiquetage des composantes connexes d'eau (4-voisinage) à partir des segments horizontaux d'eau de chaque ligne, avec une union-find. Le coût suit le nombre de segments, plus un balayage `memchr` de la grille.
2. **Candidats.** Sources : eau avec de l'air au-dessus. Destinations : air au-dessus d'une surface d'eau, ou air posé sur un appui au bout d'un segment. Chaque colonne fournit jusqu'à `k` candidats empilés, pour qu'une passe tous les `k` pas fasse le travail de `k` passes.
3. **Élagage, tri, appariement.** On écarte les candidats inutiles (gouttes en chute, nappes déjà planes). Dans chaque nappe, on apparie la source la plus haute avec la destination la plus basse, tant que la destination est strictement plus basse. Le débit est limité à 1/8 des pixels de surface de la nappe par pas.

Propriétés vérifiées par `c/tests.c` :

- **Conservation exacte.** Chaque déplacement échange un pixel d'eau et un pixel d'air.
- **Pas d'oscillation.** Chaque déplacement fait baisser l'énergie potentielle de l'eau.
- **Déterminisme.** L'aléa entre cellules de même hauteur vient du hachage du cœur. Le résultat est identique sur 1 fil ou sur n fils, avec 1 bande ou 16.
- **Critère du besoin.** Dans le récipient d'un pixel de large, la surface monte d'un pixel et l'eau est conservée.
- **Vases communicants.** Dans un tube en U rempli d'un seul côté, les deux branches finissent au même niveau, à 1 px près. Sans la passe, l'eau ne remonte jamais.

**Parallélisme.** Le relevé et l'élagage se font par bandes de lignes réparties entre les fils (OpenMP). Seuls les unions entre bandes, le tri et l'appariement restent sur un fil, et ils portent sur peu de données.

## Mesures

Banc `comparaison/comparaison.cpp` : mêmes scènes 1920 × 1080 et mêmes indicateurs que `../claude/comparaison/`, plus une scène **barrage** (colonne d'eau de 400 × 700 lâchée sur un sol plat). Conteneur cloud Intel Xeon 2,1 GHz, 4 cœurs, g++ 13 `-O3 -march=native`, le 30/11/2026.

Le **dénivelé** est l'écart, en pixels, entre la surface libre la plus haute et la plus basse d'une même nappe (nappes d'au moins 2 000 pixels ; 1 = surface plane à un pixel près). La **mise à niveau** est le premier pas où il passe à 1 ou moins (contrôlé tous les 100 pas).

### Mise à niveau

| Scène | C++ | Margolus seul | Margolus + pression k=1 | Margolus + pression k=4 |
|---|---|---|---|---|
| cpp-demo (bassin calme) | jamais (4 px à 20 000) | jamais (3 px) | 200 pas | 200 pas |
| claude-active (nuage qui tombe) | jamais (262 px) | jamais (269 px) | 800 pas | 900 pas |
| pluie-20pc | jamais (3 px) | jamais (3 px) | 100 pas | 900 pas |
| barrage | jamais (464 px) | jamais (669 px) | 1 600 pas | 2 200 pas |

![barrage après 3 000 pas](images/barrage_3000.png)
![scène active après 3 000 pas](images/claude-active_3000.png)

### Temps par pas (moyenne cumulée, ms/pas)

| Scène, pas | C++ | Margolus 1 fil | M+P k=1, 1 fil | M+P k=4, 1 fil | M+P k=4, 4 fils |
|---|---:|---:|---:|---:|---:|
| cpp-demo, 20 000 | 0,029 | 0,695 | 0,861 | 0,745 | 0,501 |
| claude-active, 300 | 8,745 | 1,232 | 6,309 | 2,972 | 1,688 |
| claude-active, 20 000 | 1,659 | 0,708 | 1,045 | 0,793 | 0,515 |
| pluie-20pc, 300 | 9,782 | 3,218 | 9,628 | 5,416 | 2,175 |
| pluie-20pc, 20 000 | 0,316 | 0,723 | 1,133 | 0,859 | 0,524 |
| barrage, 300 | 1,521 | 0,742 | 1,199 | 0,861 | 0,606 |
| barrage, 20 000 | 0,581 | 0,688 | 0,909 | 0,750 | 0,511 |

Coût de la passe seule, ramené au pas, avec k=4 : 0,05 à 0,13 ms sur 1 fil une fois les scènes posées, et 1,7 à 2,1 ms pendant les 300 premiers pas des scènes agitées. Sur 4 fils, ce pire cas descend à 0,8 à 1,0 ms. La colonne « 4 fils » répartit aussi le Margolus sur 4 fils. Les résultats sont identiques pixel pour pixel à ceux sur 1 fil.

```sh
cd c && make && ./tests && ./banc 1000 4 16      # banc : pas, période k, nombre de bandes
cd ../comparaison
git archive origin/prototype/cpp-sdl2 implementations/cpp-sdl2 | tar x --strip-components=1
g++ -O3 -march=native -std=c++17 -fopenmp -w -o comparaison comparaison.cpp cpp-sdl2/world.cpp cpp-sdl2/scene.cpp
OMP_NUM_THREADS=4 OMP_WAIT_POLICY=passive ./comparaison 20000
```

## Constats

- **La mise à niveau est réglée.** Toutes les grandes nappes deviennent planes à 1 px près, en 200 à 2 200 pas, sur toutes les scènes. Sans la passe, aucun moteur n'y arrive en 20 000 pas. L'eau ne flotte plus en dôme : sur la scène active, la hauteur moyenne de l'eau descend à 575 contre 607 à 618.
- **Coût.** Une passe tous les 4 pas (k=4) se met à niveau presque aussi vite que k=1, pour un tiers du coût. Une fois les scènes posées, elle ajoute 7 à 20 % au Margolus sur 1 fil. Le pire cas reste le début des scènes agitées, quand des milliers de petites nappes tombent : le coût par pas y est multiplié par 1,7 à 2,4 sur 1 fil. Sur 4 fils, Margolus + pression passe sous les temps du Margolus seul sur 1 fil, sauf pendant les 300 premiers pas de la scène active (1,69 contre 1,23 ms).
- **Surface.** La surface est plane à 1 px près, mais la dernière rangée incomplète se répartit au hasard sur la largeur du bassin (rugosité 0,5 contre 0,3). Pour obtenir une surface lisse, on pourrait préférer les destinations voisines d'un pixel déjà posé.
- **Déplacement non local.** Un pixel de surface « saute » de la surface haute vers la surface basse de sa nappe. C'est juste pour de l'eau sans état, mais si l'eau porte un état local (température, etc.), il voyage avec le pixel déplacé. Il faudra décider si cela convient ou s'il faut décaler une chaîne de pixels.
- **GPU.** La passe actuelle tourne sur CPU. Sur GPU, l'étiquetage des nappes demanderait des passes de propagation d'étiquettes. Autre option : garder la passe sur CPU tous les k pas, avec un aller-retour de la grille (2 Mo).
- **Limites du prototype.** Grille d'au plus 2048 × 2048 (clés de tri sur 64 bits). Débit fixé (1/8 de la surface par pas), sans modèle physique de vitesse d'écoulement.
