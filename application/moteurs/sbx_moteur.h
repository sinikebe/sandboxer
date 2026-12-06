/* Interface commune des moteurs de l'application de test.
 *
 * Chaque moteur exporte un seul symbole `const SbxMoteur sbx_moteur_<id>`.
 * La liste des moteurs compilés est dans application/moteurs.cmake. La coquille
 * (fenêtre, pinceau, scènes, banc de mesure) ne connaît les moteurs que par
 * cette interface. Écrite en C pour que les moteurs C et C++ s'y branchent. */
#ifndef SBX_MOTEUR_H
#define SBX_MOTEUR_H
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Matériaux communs. Mêmes codes que sim.h (Claude) et sandboxer::Material (C++). */
enum { SBX_AIR = 0, SBX_EAU = 1, SBX_SABLE = 2, SBX_ROCHE = 3, SBX_NB_MATERIAUX = 4 };
/* Valeur de lecture d’une case réservée par un corps extérieur. */
#define SBX_CORPS 4
#define SBX_BIT(m) (1u << (m))
#define SBX_TOUS_MATERIAUX (SBX_BIT(SBX_AIR) | SBX_BIT(SBX_EAU) | SBX_BIT(SBX_SABLE) | SBX_BIT(SBX_ROCHE))

/* Parcours en pixels du monde, origine en haut à gauche. Un point désigne le
 * milieu des pieds. Le point de surface du volant est une profondeur maximale. */
typedef struct { int x, y; } SbxPoint;
enum { SBX_HUMAIN, SBX_GRENOUILLE, SBX_LIBELLULE };
enum { SBX_MAX_POINTS = 4 };
typedef struct {
    int espece, largeur, hauteur, nb_points, point_surface; /* -1 : aucun */
    SbxPoint points[SBX_MAX_POINTS];
} SbxParcours;

/* Centre mouillé, rayon en pixels, sens horizontal (-1 ou +1). */
typedef struct { int x, y, rayon, sens; } SbxContactEau;

/* Empreinte physique, x0 inclus et x1 exclu. Seule l'union des bandes
 * occupe du volume. Par défaut toutes sont fixes pendant le placement.
 * Lors d'un essai individuel, un seul acteur est mobile. S'il touche un
 * autre acteur, une poche comprimée peut être évacuée par son empreinte.
 * Les objets, les parois natives et les autres acteurs restent étanches. */
enum { SBX_BANDE_FIXE, SBX_BANDE_MOBILE, SBX_BANDE_AUTRE_ACTEUR };
typedef struct { int y, x0, x1, role; } SbxBande;

/* Contrat de scène : dimensions, matériau et état initial de chaque pixel,
 * graine de l'aléa. Tableaux de largeur × hauteur, ligne par ligne. */
typedef struct {
    int largeur, hauteur;
    const uint8_t *materiaux;
    const int16_t *temperature;
    const uint8_t *humidite;
    uint32_t graine;
    const SbxParcours *parcours;
    int nb_parcours;
} SbxScene;

typedef struct {
    uint8_t materiau;
    int a_etat;            /* 1 si le moteur porte un état local (température, humidité) */
    int16_t temperature;
    uint8_t humidite;
} SbxPixel;

/* Capacités */
enum {
    SBX_ETAT_LOCAL = 1,    /* sait porter température et humidité par pixel (selon ses réglages) */
    SBX_DETERMINISTE = 2,  /* même scène, même graine, même nombre de pas : même grille, quel que soit le nombre de fils */
    SBX_MILIEU_POREUX = 4, /* le banc indique aussi le relief de la surface libre */
    SBX_VUE_DESSUS = 8,    /* champ de hauteurs vu d'en haut : chaque pixel est une colonne, la
                              gravité est perpendiculaire à l'image (les essais de vue de côté
                              ne s'appliquent pas) */
};

/* Un moteur = un modèle physique. Ses variantes sont des réglages (issue #33).
 * Un réglage a une liste de valeurs ; la valeur courante est un indice. */
typedef struct {
    const char *id;                  /* stable : ligne de commande, rapports ("niveau") */
    const char *nom;                 /* affiché (majuscules, police bitmap) */
    int nb_valeurs;
    const char *const *valeurs;      /* identifiants stables des valeurs ("aucun", "flux") */
    const char *const *libelles;     /* libellés affichés des valeurs */
    int a_chaud;                     /* 1 : modifiable pendant la simulation ; 0 : fixé à la
                                        création du monde (le changer recharge la scène) */
} SbxReglage;

/* Préréglage : un jeu de valeurs qui porte un nom. Les identifiants des anciens
 * moteurs (« claude-pression », « cpp-vases »...) sont des préréglages : les
 * rapports, les réglages enregistrés et la ligne de commande restent valables. */
typedef struct {
    const char *id;
    const char *nom;
    const int *valeurs;              /* nb_reglages indices de valeurs */
} SbxPrereglage;

/* Dimensions de la grille de calcul en mailles. */
typedef struct {
    int largeur, hauteur;
} SbxGrille;

typedef struct SbxMoteur {
    const char *id;            /* stable : réglages, rapports, ligne de commande */
    const char *nom;           /* affiché dans le sélecteur (majuscules, police bitmap) */
    unsigned capacites;
    unsigned materiaux_scene;  /* matériaux que le chargeur sait représenter */
    unsigned materiaux_pinceau;/* matériaux que le pinceau peut déposer */
    int nb_reglages;
    const SbxReglage *reglages;
    int nb_prereglages;        /* au moins 1 ; le premier est le préréglage par défaut */
    const SbxPrereglage *prereglages;
    const char *parametres;    /* paramètres numériques fixes des réglages, pour les rapports, ou NULL */

    /* valeurs : nb_reglages indices, ou NULL pour le préréglage par défaut.
     * NULL si échec (mémoire, combinaison impossible à cette taille). */
    void *(*creer)(const SbxScene *scene, const int *valeurs);
    void  (*detruire)(void *monde);
    void  (*avancer)(void *monde, int pas);
    /* Dépose `materiau` dans les pixels d'air du disque (x, y, rayon). */
    void  (*deposer)(void *monde, int x, int y, int rayon, int materiau);
    /* Écrit le matériau visible de chaque pixel (largeur × hauteur octets). */
    void  (*materiaux)(void *monde, uint8_t *sortie);
    /* Facultatifs (NULL si absent) */
    int   (*inspecter)(void *monde, int x, int y, SbxPixel *pixel);
    void  (*statistique)(void *monde, char *texte, int taille);
    /* Réglage `indice` : nouveau < 0 le lit, sinon le fixe s'il est modifiable à
     * chaud. Renvoie la valeur en vigueur (inchangée si le changement est refusé). */
    int   (*reglage)(void *monde, int indice, int nouveau);
    /* Facultatif : quantité d'eau exacte, dans l'unité entière du moteur, quand
     * le nombre de pixels d'eau visibles ne la donne pas (LBM : masse
     * fractionnaire). Elle ne doit jamais changer sans dépôt d'eau. */
    int64_t (*masse_eau)(void *monde);
    /* Facultatif : sans rappel, chaque pixel est une maille. */
    SbxGrille (*grille_physique)(void *monde);
    /* Facultatif : quantité exacte portée par les grains si leur contour est rasterisé. */
    int64_t (*masse_sable)(void *monde);
    /* Contact cinématique avant le pas. Le moteur fournit l'eau du sillage avec
     * sa matière existante. Travail mécanique extérieur, aucun dépôt ni retrait.
     * Commandes groupées pour permettre aussi leur traitement sur GPU. */
    void (*remuer_eau)(void *monde, const SbxContactEau *contacts, int nombre);
    /* Remplace l'union des volumes cinématiques. Une liste vide libère la place.
     * Les solides natifs restent dans le solveur. Un refus (cuve pleine)
     * conserve la géométrie précédente et toute la matière. */
    int (*occuper)(void *monde, const SbxBande *bandes, int nombre);
    /* Facultatif (vue de dessus) : écart entre la plus haute et la plus basse
     * surface d'eau, en niveaux ; -1 sans eau. */
    int   (*relief_eau)(void *monde);
    /* Facultatif : nuance de chaque pixel (largeur × hauteur octets, 255 = couleur
     * normale du matériau, moins = plus sombre), pour montrer une hauteur ou une
     * profondeur. */
    void  (*nuances)(void *monde, uint8_t *sortie);
} SbxMoteur;

/* Registre généré par CMake à partir de moteurs.cmake */
extern const SbxMoteur *const sbx_moteurs[];
extern const int sbx_nb_moteurs;

/* Nombre de fils de calcul (OpenMP si disponible, sinon 1). */
int sbx_fils(void);
void sbx_fixer_fils(int n);

#ifdef __cplusplus
}
#endif
#endif
