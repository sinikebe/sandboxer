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
#define SBX_BIT(m) (1u << (m))
#define SBX_TOUS_MATERIAUX (SBX_BIT(SBX_AIR) | SBX_BIT(SBX_EAU) | SBX_BIT(SBX_SABLE) | SBX_BIT(SBX_ROCHE))

/* Contrat de scène : dimensions, matériau et état initial de chaque pixel,
 * graine de l'aléa. Tableaux de largeur × hauteur, ligne par ligne. */
typedef struct {
    int largeur, hauteur;
    const uint8_t *materiaux;
    const int16_t *temperature;
    const uint8_t *humidite;
    uint32_t graine;
} SbxScene;

typedef struct {
    uint8_t materiau;
    int a_etat;            /* 1 si le moteur porte un état local (température, humidité) */
    int16_t temperature;
    uint8_t humidite;
} SbxPixel;

/* Capacités */
enum {
    SBX_ETAT_LOCAL = 1,    /* température et humidité par pixel */
    SBX_DETERMINISTE = 2,  /* même scène, même graine, même nombre de pas : même grille, quel que soit le nombre de fils */
};

typedef struct SbxMoteur {
    const char *id;            /* stable : réglages, rapports, ligne de commande */
    const char *nom;           /* affiché dans le sélecteur (majuscules, police bitmap) */
    unsigned capacites;
    unsigned materiaux_scene;  /* matériaux que le chargeur sait représenter */
    unsigned materiaux_pinceau;/* matériaux que le pinceau peut déposer */
    const char *mode_actif;    /* libellés d'un mode propre au moteur, ou NULL */
    const char *mode_inactif;

    void *(*creer)(const SbxScene *scene);   /* NULL si échec */
    void  (*detruire)(void *monde);
    void  (*avancer)(void *monde, int pas);
    /* Dépose `materiau` dans les pixels d'air du disque (x, y, rayon). */
    void  (*deposer)(void *monde, int x, int y, int rayon, int materiau);
    /* Écrit le matériau visible de chaque pixel (largeur × hauteur octets). */
    void  (*materiaux)(void *monde, uint8_t *sortie);
    /* Facultatifs (NULL si absent) */
    int   (*inspecter)(void *monde, int x, int y, SbxPixel *pixel);
    void  (*statistique)(void *monde, char *texte, int taille);
    /* nouveau < 0 : lit le mode ; 0 ou 1 : le fixe. Renvoie l'état du mode. */
    int   (*mode)(void *monde, int nouveau);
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
