/* Vue interne, en français, du contrat des moteurs (issue #72).
 *
 * Le contrat public est engines/include/sandboxer/sandboxer.h, en anglais :
 * c'est le seul que voit un jeu. Le code des moteurs a été écrit avec les noms
 * ci-dessous ; chaque moteur remplit encore une table `SbxMoteur`, que
 * contract.hpp traduit vers le contrat public (SBX_EXPORT_ENGINE). Les types
 * identiques des deux côtés sont de simples alias. Ce fichier disparaîtra à
 * mesure que le code interne des moteurs sera traduit.
 *
 * L'application de test l'inclut aussi (par application/moteurs/sbx_moteur.h) :
 * ses essais construisent directement les mondes de certains moteurs. */
#ifndef SBX_INTERNE_H
#define SBX_INTERNE_H
#include <stdint.h>
#include "../include/sandboxer/sandboxer.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Matériaux communs (SBX_AIR et SBX_BIT viennent du contrat public). Mêmes
 * codes que sim.h (Claude) et sandboxer::Material (C++). */
#define SBX_EAU SBX_WATER
#define SBX_SABLE SBX_SAND
#define SBX_ROCHE SBX_ROCK
#define SBX_NB_MATERIAUX SBX_MATERIAL_COUNT
/* Valeur de lecture d’une case réservée par un corps extérieur. */
#define SBX_CORPS SBX_BODY
#define SBX_TOUS_MATERIAUX SBX_ALL_MATERIALS
#define SBX_ABSORPTION SBX_SAND_ABSORPTION
#define SBX_EMPREINTES SBX_SAND_FOOTPRINTS
#define SBX_CYCLE_EAU SBX_WATER_CYCLE

/* Parcours des personnages de l'application de test : les moteurs les
 * ignorent, ils ne font pas partie du contrat public.
 * Parcours en pixels du monde, origine en haut à gauche. Un point désigne le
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
#define SBX_BANDE_FIXE SBX_SPAN_FIXED
#define SBX_BANDE_MOBILE SBX_SPAN_MOVING
#define SBX_BANDE_AUTRE_ACTEUR SBX_SPAN_OTHER_ACTOR
typedef sbx_span SbxBande;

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
    unsigned interactions;
    const sbx_cycle_setup *cycle;
} SbxScene;

typedef struct {
    uint8_t materiau;
    int a_etat;            /* 1 si le moteur porte un état local (température, humidité) */
    int16_t temperature;
    uint8_t humidite;
    uint8_t saturation;
} SbxPixel;

/* La valeur implicite 0 du facteur interne équivaut à 1. Le SDK renvoie
 * toujours un facteur strictement positif. */
typedef struct { int64_t libre, retenue; uint32_t unites_par_masse; } SbxEauSable;
typedef sbx_wetting_energy SbxEnergieMouillage;
typedef sbx_retained_transport_energy SbxEnergieTransport;
typedef struct { int x0, x1, y; float pression; int sens; } SbxAppuiSable;
typedef sbx_sand_load_energy SbxEnergieAppui;

/* Capacités */
enum {
    SBX_ETAT_LOCAL = SBX_LOCAL_STATE,    /* sait porter température et humidité par pixel (selon ses réglages) */
    SBX_DETERMINISTE = SBX_DETERMINISTIC,  /* même scène, même graine, même nombre de pas : même grille, quel que soit le nombre de fils */
    SBX_MILIEU_POREUX = SBX_POROUS_MEDIUM, /* le banc indique aussi le relief de la surface libre */
    SBX_VUE_DESSUS = SBX_TOP_VIEW,    /* champ de hauteurs vu d'en haut : chaque pixel est une colonne, la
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
    int (*bilan_eau_sable)(void *monde, SbxEauSable *bilan);
    void (*saturations_sable)(void *monde, uint8_t *sortie);
    int (*energie_mouillage)(void *monde, SbxEnergieMouillage *bilan);
    int (*appuyer_sable)(void *monde, const SbxAppuiSable *appuis, int nombre);
    int (*energie_appuis)(void *monde, SbxEnergieAppui *bilan);
    int (*energie_transport)(void *monde, SbxEnergieTransport *bilan);
    int (*cycle_eau)(void *monde, sbx_cycle_budget *sortie);
    int (*cycle_local)(void *monde, int x, int y, sbx_cycle_cell *sortie);
    int (*cycle_chaleur)(void *monde, int x, int y, int chaleur);
    void (*cycle_image)(void *monde, uint8_t *condensat, uint8_t *depot, uint8_t *pluie);
} SbxMoteur;

/* Nombre de fils de calcul (OpenMP si disponible, sinon 1). */
static inline int sbx_fils(void) { return sbx_thread_count(); }
static inline void sbx_fixer_fils(int n) { sbx_set_thread_count(n); }

#ifdef __cplusplus
}
#endif
#endif
