/* Moteur 3 : eau en Lattice Boltzmann à surface libre, sable en pixels
 * (prototype ../../claude-lbm). Les scènes viennent de scenes.h, converties
 * en grille 0 air / 1 eau / 2 sable pour lbm_charge. */
#include "../../claude-lbm/lbm.h"
#include "scenes.h"

static const float GRAVITE = 1e-4f, TAU = 0.6f;
static lbm S;
static int pret;

int lbm_creer(int w, int h, int scene) {
    lbm_detruire();
    uint8_t *mem = (uint8_t *)malloc((size_t)TAILLE_GRILLE(w, h)), *c = (uint8_t *)malloc((size_t)w * h);
    if (!mem || !c) { free(mem); free(c); return 0; }
    grille g; grille_vide(&g, w, h, mem);
    scene_remplir(&g, scene);
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++) {
            uint8_t v = *cellule(&g, x, y);
            c[y * w + x] = v == SABLE ? 2 : v == EAU ? 1 : 0;
        }
    lbm_init(&S, w, h, GRAVITE, TAU);
    pret = S.f[1] != 0;
    if (pret) lbm_charge(&S, c);
    free(mem); free(c);
    return pret;
}
void lbm_detruire(void) { if (pret) lbm_libere(&S); pret = 0; }
void lbm_avancer(int n) { for (int i = 0; i < n; i++) lbm_pas(&S); }

/* Seul le sable se peint, et seulement dans l'air (cellules sans masse d'eau) :
 * ajouter de l'eau demanderait de créer des distributions et une interface. */
void lbm_peindre(int cx, int cy, int r, int m) {
    if (m != SABLE) return;
    for (int y = cy - r; y <= cy + r; y++)
        for (int x = cx - r; x <= cx + r; x++) {
            if (x < 0 || y < 0 || x >= S.w || y >= S.h || (x - cx) * (x - cx) + (y - cy) * (y - cy) > r * r) continue;
            int i = idx(&S, x, y);
            if (S.t[i] == GAZ && S.m[i] == 0) { S.t[i] = SABLE_L; S.ligne_ca[y + 1] = 1; }
        }
}

static inline uint32_t melange(uint32_t a, uint32_t b, float t) {
    int k = (int)(t * 256.f);
    if (k < 0) k = 0;
    if (k > 256) k = 256;
    uint32_t r = ((a & 0xff) * (256 - k) + (b & 0xff) * k) >> 8;
    uint32_t v = (((a >> 8) & 0xff) * (256 - k) + ((b >> 8) & 0xff) * k) >> 8;
    uint32_t bl = (((a >> 16) & 0xff) * (256 - k) + ((b >> 16) & 0xff) * k) >> 8;
    return 0xff000000u | bl << 16 | v << 8 | r;
}
void lbm_couleurs(uint32_t *px) {
    for (int y = 0; y < S.h; y++)
        for (int x = 0; x < S.w; x++) {
            int i = idx(&S, x, y);
            uint8_t t = S.t[i];
            uint32_t c = t == SABLE_L ? COULEURS[SABLE] : t == FLUIDE ? COULEURS[EAU]
                       : t == INTERF ? melange(COULEURS[AIR], COULEURS[EAU], S.eps[i])
                       : t == ROCHE_L ? COULEURS[ROCHE] : COULEURS[AIR];
            px[(long)y * S.w + x] = c;
        }
}
long long lbm_masse_eau(void) { return pret ? (long long)lbm_masse(&S) : 0; }
