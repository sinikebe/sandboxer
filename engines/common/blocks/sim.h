/*
 * Cœur de simulation du prototype de Claude (non définitif).
 *
 * Choix illustrés (voir ../README.md) :
 *  - grille dense, un octet par cellule (identifiant de matériau) ;
 *  - bord d'une cellule de ROCHE autour du monde : bords solides sans test ;
 *  - mise à jour par blocs 2 × 2 décalés d'une cellule en diagonale à chaque
 *    pas (partitionnement de Margolus) : les blocs sont indépendants, les
 *    pixels ne font qu'échanger leur place, le nombre de chaque matériau est
 *    conservé par construction ;
 *  - densité relative par matériau pour décider des échanges ;
 *  - aléa par hachage (graine, pas, position du bloc) : aucun état partagé,
 *    même résultat quel que soit l'ordre de calcul (CPU, plusieurs fils, GPU).
 *
 * Fichier autonome (aucune dépendance à la libc) : il se compile en natif et
 * en WebAssembly avec le même code, ce qui sert de référence dans le navigateur.
 */
#ifndef SIM_H
#define SIM_H

#include <stdint.h>

enum { AIR = 0, EAU = 1, SABLE = 2, ROCHE = 3 };

/* Largeur de ligne en mémoire : monde + 2 cellules de bord, arrondie à 4 pour
 * que le GPU range 4 cellules par mot de 32 bits. Hauteur : monde + 2. */
#define LARGEUR_LIGNE(w) ((((w) + 2) + 3) & ~3)
#define TAILLE_GRILLE(w, h) (LARGEUR_LIGNE(w) * ((h) + 2))

typedef struct {
    int w, h;        /* taille du monde visible */
    int ligne;       /* cellules par ligne en mémoire */
    int hp;          /* lignes en mémoire (h + 2) */
    uint8_t *c;      /* ligne * hp cellules */
} grille;

static inline uint8_t *cellule(grille *g, int x, int y) {
    return g->c + (y + 1) * g->ligne + (x + 1);
}

/* lowbias32 (Chris Wellons) : deux multiplications, bonne avalanche. Même
 * calcul en C, en JavaScript et en WGSL (arithmétique 32 bits modulo 2^32). */
static inline uint32_t hash32(uint32_t x) {
    x ^= x >> 16; x *= 0x7feb352du;
    x ^= x >> 15; x *= 0x846ca68bu;
    x ^= x >> 16;
    return x;
}
static inline uint32_t sel_du_pas(uint32_t graine, uint32_t pas) {
    return hash32(graine ^ hash32(pas));
}
/* 4 bits d'aléa par bloc. indice = position de la cellule haut-gauche du bloc. */
static inline uint32_t alea_bloc(uint32_t sel, uint32_t indice) {
    return hash32(indice ^ sel) & 15u;
}

static const uint8_t DENSITE[4] = { 0, 1, 2, 255 };

/* a descend à la place de b (et b monte) ? La roche ne bouge jamais. */
static inline int coule_dans(uint8_t a, uint8_t b) {
    return a != ROCHE && b != ROCHE && DENSITE[a] > DENSITE[b];
}
static inline int eau_et_air(uint8_t a, uint8_t b) {
    return (a == EAU && b == AIR) || (a == AIR && b == EAU);
}
#define ECHANGE(p, q) do { uint8_t t_ = (p); (p) = (q); (q) = t_; } while (0)

/*
 * Règle d'un bloc 2 × 2 :   a b   (haut)
 *                           c d   (bas)
 * 1. chute : dans chaque colonne, le plus dense passe dessous ;
 * 2. glissement : un pixel bloqué glisse en diagonale vers le bas si la case
 *    d'arrivée et la case voisine du haut sont moins denses (talus à 45°) ;
 * 3. écoulement : dans chaque ligne, l'eau échange sa place avec l'air voisin
 *    avec une probabilité de 3/4 (2 bits d'aléa par ligne).
 * Seuls des échanges ont lieu : le nombre de pixels de chaque matériau ne
 * change jamais.
 */
static inline void regle_bloc(uint8_t *pa, uint8_t *pb, uint8_t *pc, uint8_t *pd,
                              uint32_t alea) {
    uint8_t a = *pa, b = *pb, c = *pc, d = *pd;
    if (coule_dans(a, c)) ECHANGE(a, c);
    if (coule_dans(b, d)) ECHANGE(b, d);
    if (coule_dans(a, d) && coule_dans(a, b)) ECHANGE(a, d);
    else if (coule_dans(b, c) && coule_dans(b, a)) ECHANGE(b, c);
    if ((alea & 3u) && eau_et_air(a, b)) ECHANGE(a, b);
    if (((alea >> 2) & 3u) && eau_et_air(c, d)) ECHANGE(c, d);
    *pa = a; *pb = b; *pc = c; *pd = d;
}

/* Étape de référence : simple, sur un fil, règle appelée bloc par bloc. */
static inline void pas_reference(grille *g, uint32_t graine, uint32_t pas) {
    int o = (int)(pas & 1u);
    uint32_t sel = sel_du_pas(graine, pas);
    for (int y = o; y + 1 < g->hp; y += 2) {
        uint8_t *l0 = g->c + y * g->ligne, *l1 = l0 + g->ligne;
        for (int x = o; x + 1 < g->ligne; x += 2) {
            uint32_t al = alea_bloc(sel, (uint32_t)(y * g->ligne + x));
            regle_bloc(l0 + x, l0 + x + 1, l1 + x, l1 + x + 1, al);
        }
    }
}

/* Table de transition : 8 bits d'état (4 cellules × 2 bits) + 4 bits d'aléa.
 * 4 096 octets, tient dans le cache L1. Générée à partir de regle_bloc : la
 * règle n'est écrite qu'une fois, le GPU reçoit la même table. */
static uint8_t TABLE[4096];
/* INERTE[s] = 1 si le bloc s ne change pour aucun aléa (air pur, sable posé…). */
static uint8_t INERTE[256];

static inline void construire_table(void) {
    for (uint32_t s = 0; s < 256; s++) {
        int inerte = 1;
        for (uint32_t al = 0; al < 16; al++) {
            uint8_t a = s & 3, b = (s >> 2) & 3, c = (s >> 4) & 3, d = (s >> 6) & 3;
            regle_bloc(&a, &b, &c, &d, al);
            uint8_t r = (uint8_t)(a | b << 2 | c << 4 | d << 6);
            TABLE[s << 4 | al] = r;
            if (r != s) inerte = 0;
        }
        INERTE[s] = (uint8_t)inerte;
    }
}

#define CORPS_PAS_TABLE(SAUT)                                                   \
    uint8_t *l0 = g->c + y * g->ligne, *l1 = l0 + g->ligne;                    \
    for (int x = o; x + 1 < g->ligne; x += 2) {                                \
        uint32_t s = l0[x] | l0[x + 1] << 2 | l1[x] << 4 | l1[x + 1] << 6;     \
        if (SAUT && INERTE[s]) continue;                                       \
        uint32_t r = TABLE[s << 4 | alea_bloc(sel, (uint32_t)(y * g->ligne + x))]; \
        l0[x] = r & 3; l0[x + 1] = (r >> 2) & 3;                                \
        l1[x] = (r >> 4) & 3; l1[x + 1] = (uint8_t)(r >> 6);                    \
    }

/* Variante table, sur un fil. */
static inline void pas_table(grille *g, uint32_t graine, uint32_t pas) {
    int o = (int)(pas & 1u);
    uint32_t sel = sel_du_pas(graine, pas);
    for (int y = o; y + 1 < g->hp; y += 2) { CORPS_PAS_TABLE(0) }
}

/* Variante table + saut des blocs inertes (pas de hachage ni d'écriture). */
static inline void pas_table_saut(grille *g, uint32_t graine, uint32_t pas) {
    int o = (int)(pas & 1u);
    uint32_t sel = sel_du_pas(graine, pas);
    for (int y = o; y + 1 < g->hp; y += 2) { CORPS_PAS_TABLE(1) }
}

#ifdef _OPENMP
/* Variante table + saut, lignes de blocs réparties sur plusieurs fils. Les
 * blocs ne se chevauchent pas : aucune coordination n'est nécessaire. */
static inline void pas_table_saut_mt(grille *g, uint32_t graine, uint32_t pas) {
    int o = (int)(pas & 1u);
    uint32_t sel = sel_du_pas(graine, pas);
    #pragma omp parallel for schedule(static)
    for (int y = o; y < g->hp - 1; y += 2) { CORPS_PAS_TABLE(1) }
}
#endif

/* ---- scènes ---- */

static inline void grille_vide(grille *g, int w, int h, uint8_t *memoire) {
    g->w = w; g->h = h; g->ligne = LARGEUR_LIGNE(w); g->hp = h + 2; g->c = memoire;
    int n = g->ligne * g->hp;
    for (int i = 0; i < n; i++) g->c[i] = ROCHE;
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++) *cellule(g, x, y) = AIR;
}

/* Scène du besoin : sol de sable, creux rempli d'eau dans le coin gauche. */
static inline void scene_demo(grille *g) {
    int w = g->w, h = g->h;
    int sol = h * 55 / 100, rayon = w / 4, profondeur = h / 4;
    for (int x = 0; x < w; x++) {
        int creux = 0;
        if (x < rayon)
            creux = profondeur - (int)((int64_t)profondeur * x * x / ((int64_t)rayon * rayon));
        int fond = sol + creux;
        for (int y = sol; y < h; y++) {
            if (y >= fond) *cellule(g, x, y) = SABLE;
            else if (y >= sol + h / 50) *cellule(g, x, y) = EAU;
        }
    }
}

/* Scène active : la scène du besoin + un grand nuage mêlé de sable, d'eau et
 * d'air qui tombe. Une grande partie des pixels bouge pendant des centaines
 * de pas. */
static inline void scene_active(grille *g, uint32_t graine) {
    scene_demo(g);
    int w = g->w, h = g->h;
    for (int y = h / 20; y < h * 45 / 100; y++)
        for (int x = w / 8; x < w * 7 / 8; x++) {
            uint32_t r = hash32((uint32_t)(y * w + x) ^ hash32(graine + 0x51u)) % 10u;
            *cellule(g, x, y) = r < 4 ? SABLE : r < 7 ? EAU : AIR;
        }
}

static inline uint32_t empreinte(grille *g) {   /* FNV-1a sur les cellules visibles */
    uint32_t e = 2166136261u;
    for (int y = 0; y < g->h; y++)
        for (int x = 0; x < g->w; x++) { e ^= *cellule(g, x, y); e *= 16777619u; }
    return e;
}

static inline int compter(grille *g, uint8_t m) {
    int n = 0;
    for (int y = 0; y < g->h; y++)
        for (int x = 0; x < g->w; x++) n += *cellule(g, x, y) == m;
    return n;
}

#endif
