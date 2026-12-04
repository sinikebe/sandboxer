// Noyau du moteur « grille » (voir grille.cpp et noyau.hpp), commun au CPU et au GPU.
// Texture M (matière)  : x = solide (0 rien, 2 sable, 3 roche), y = eau de la maille (PLEIN = pleine).
// Texture V (vitesses) : x = vitesse à travers la face gauche (positive vers la droite),
//                        y = vitesse à travers la face du haut (positive vers le bas), en 1/1024 de maille par pas.
// Texture P (pression) : x = pression (en 1/16 d'unité de vitesse), y = second membre, z = nature (0 sèche, 1 mouillée, 2 solide).
SBX_NOYAU(

const int PLEIN = 1024;
const int DEMI = 512;
const int VIDE = 64;        // en dessous, une maille compte comme sèche pour le transport
const int VMAX = 960;       // moins d'une maille par pas
const int SABLE = 2;
const int ROCHE = 3;

bool dedans(ivec2 p) { return p.x >= 0 && p.y >= 0 && p.x < taille.x && p.y < taille.y; }
ivec4 matiere(ivec2 p) {
    if (!dedans(p)) return ivec4(ROCHE, 0, 0, 0);
    return texelFetch(M, p, 0);
}
ivec4 vitesse(ivec2 p) {
    if (!dedans(p)) return ivec4(0);
    return texelFetch(V, p, 0);
}
ivec4 pression(ivec2 p) {
    if (!dedans(p)) return ivec4(0, 0, 2, 0);
    return texelFetch(P, p, 0);
}
// Paroi pour l'eau : la roche, et le sable posé (sur du sable ou de la roche).
// Un grain qui tombe laisse passer l'eau : il descend dans l'eau sans la soulever.
bool ferme(ivec2 p) {
    int m = matiere(p).x;
    if (m == ROCHE) return true;
    return m == SABLE && matiere(p + ivec2(0, 1)).x != 0;
}
int part(int v, int k) { return v >= 0 ? v >> k : -((-v) >> k); }
uint hacher(uint x) {
    x ^= x >> 16; x *= 0x7feb352du;
    x ^= x >> 15; x *= ~0x7b935974u;
    x ^= x >> 16;
    return x;
}

// ---- Passe 1 : vitesses transportées par le courant, puis gravité ----
// Vitesse horizontale lue en un point (X, Y) donné en 1/256 de maille.
int lireU(int X, int Y) {
    X = clamp(X, 0, taille.x * 256);
    Y = clamp(Y - 128, 0, (taille.y - 1) * 256);
    ivec2 c = ivec2(X >> 8, Y >> 8);
    int fx = X & 255;
    int fy = Y & 255;
    int haut = vitesse(c).x * (256 - fx) + vitesse(c + ivec2(1, 0)).x * fx;
    int bas = vitesse(c + ivec2(0, 1)).x * (256 - fx) + vitesse(c + ivec2(1, 1)).x * fx;
    return (((haut + 128) >> 8) * (256 - fy) + ((bas + 128) >> 8) * fy + 128) >> 8;
}
int lireV(int X, int Y) {
    X = clamp(X - 128, 0, (taille.x - 1) * 256);
    Y = clamp(Y, 0, taille.y * 256);
    ivec2 c = ivec2(X >> 8, Y >> 8);
    int fx = X & 255;
    int fy = Y & 255;
    int haut = vitesse(c).y * (256 - fx) + vitesse(c + ivec2(1, 0)).y * fx;
    int bas = vitesse(c + ivec2(0, 1)).y * (256 - fx) + vitesse(c + ivec2(1, 1)).y * fx;
    return (((haut + 128) >> 8) * (256 - fy) + ((bas + 128) >> 8) * fy + 128) >> 8;
}
ivec4 passeVitesses(ivec2 p) {
    ivec4 moi = matiere(p);
    ivec4 gauche = matiere(p + ivec2(-1, 0));
    ivec4 haut = matiere(p + ivec2(0, -1));
    ivec4 v = vitesse(p);
    int u = 0;
    int w = 0;
    bool libre = !ferme(p);
    if (libre && !ferme(p + ivec2(-1, 0))) {
        if (moi.y > 0 || gauche.y > 0) {
            int travers = part(v.y + vitesse(p + ivec2(-1, 0)).y + vitesse(p + ivec2(0, 1)).y + vitesse(p + ivec2(-1, 1)).y, 2);
            u = lireU(p.x * 256 - part(v.x, 2), p.y * 256 + 128 - part(travers, 2));
            u -= part(u, amorti);
        } else {
            // Face dans l'air : elle prend la moyenne de ses voisines, pour que
            // l'eau qui arrive y trouve déjà sa vitesse.
            u = part(vitesse(p + ivec2(-1, 0)).x + vitesse(p + ivec2(1, 0)).x + vitesse(p + ivec2(0, -1)).x + vitesse(p + ivec2(0, 1)).x, 2);
        }
    }
    if (libre && !ferme(p + ivec2(0, -1))) {
        if (moi.y > 0 || haut.y > 0) {
            int travers = part(v.x + vitesse(p + ivec2(1, 0)).x + vitesse(p + ivec2(0, -1)).x + vitesse(p + ivec2(1, -1)).x, 2);
            w = lireV(p.x * 256 + 128 - part(travers, 2), p.y * 256 - part(v.y, 2));
            w -= part(w, amorti);
            if (haut.y > 0) w += gravite;
        } else {
            w = part(vitesse(p + ivec2(-1, 0)).y + vitesse(p + ivec2(1, 0)).y + vitesse(p + ivec2(0, -1)).y + vitesse(p + ivec2(0, 1)).y, 2);
        }
    }
    return ivec4(clamp(u, -VMAX, VMAX), clamp(w, -VMAX, VMAX), 0, 0);
}

// ---- Passe 2 : second membre de la pression ----
// Une maille pleine ne doit ni gagner ni perdre d'eau ; une maille trop pleine
// doit en rendre, une maille pas encore pleine peut en recevoir.
ivec4 passeSecondMembre(ivec2 p) {
    ivec4 moi = matiere(p);
    if (ferme(p)) return ivec4(0, 0, 2, 0);
    if (moi.y <= 0) return ivec4(0, 0, 0, 0);
    ivec4 v = vitesse(p);
    int divergence = vitesse(p + ivec2(1, 0)).x - v.x + vitesse(p + ivec2(0, 1)).y - v.y;
    int cible = part(moi.y - PLEIN, 2);
    return ivec4(pression(p).x, divergence - cible, 1, 0);
}

// ---- Passe 3, répétée : une demi-itération de sur-relaxation (SOR rouge-noir) ----
// Les mailles d'une damier du damier sont recalculées d'après leurs voisines
// (toutes de l'autre damier) ; le résultat est poussé plus loin d'un facteur
// `omega` (sur 256), ce qui fait converger en un nombre d'itérations de l'ordre
// de la profondeur de l'eau au lieu de son carré. La pression (en 1/16 d'unité
// de vitesse) ne descend pas sous zéro : l'eau peut se détacher, elle n'est pas aspirée.
ivec4 passePression(ivec2 p) {
    ivec4 moi = pression(p);
    if (moi.z != 1 || ((p.x + p.y) & 1) != damier) return moi;
    ivec4 a = pression(p + ivec2(-1, 0));
    ivec4 b = pression(p + ivec2(1, 0));
    ivec4 c = pression(p + ivec2(0, -1));
    ivec4 d = pression(p + ivec2(0, 1));
    int n = (a.z != 2 ? 1 : 0) + (b.z != 2 ? 1 : 0) + (c.z != 2 ? 1 : 0) + (d.z != 2 ? 1 : 0);
    int somme = (a.z == 1 ? a.x : 0) + (b.z == 1 ? b.x : 0) + (c.z == 1 ? c.x : 0) + (d.z == 1 ? d.x : 0) - moi.y * 16;
    int cible = (n == 0 || somme <= 0) ? 0 : somme / n;
    int ecart = cible - moi.x;
    return ivec4(max(moi.x + ecart + part(ecart * (omega - 256), 8), 0), moi.y, 1, 0);
}

// ---- Passe 4 : la pression corrige les vitesses ----
ivec4 passeProjection(ivec2 p) {
    ivec4 moi = pression(p);
    ivec4 v = vitesse(p);
    if (moi.z == 2) return ivec4(0);
    ivec4 gauche = pression(p + ivec2(-1, 0));
    ivec4 haut = pression(p + ivec2(0, -1));
    int u = gauche.z == 2 ? 0 : v.x - part(moi.x - gauche.x, 4);
    int w = haut.z == 2 ? 0 : v.y - part(moi.x - haut.x, 4);
    return ivec4(clamp(u, -VMAX, VMAX), clamp(w, -VMAX, VMAX), 0, 0);
}

// ---- Passe 5, une fois par axe : transport de l'eau ----
// Eau qui traverse une face pendant le pas, de `amont` vers `aval` (donneur-
// accepteur de Hirt et Nichols) : une maille de bord se vide entièrement et une
// maille ne mouille sa voisine sèche qu'une fois pleine, pour que le bord de
// l'eau reste net. `c` : vitesse à la face ; `autre` : vitesse à l'autre face
// de la maille amont, comptée positive quand l'eau en sort aussi.
int traverse(int c, int autre, int suite, ivec2 derriere, ivec2 amont, ivec2 aval) {
    ivec4 d = matiere(amont);
    ivec4 a = matiere(aval);
    if (d.y <= 0 || ferme(amont) || ferme(aval)) return 0;
    ivec4 r = matiere(derriere);
    int fd = min(d.y, PLEIN);
    int fa = min(a.y, PLEIN);
    bool bord = a.y < VIDE || r.y < VIDE || ferme(derriere);
    int flux;
    if (bord) {
        flux = ((fa * c) >> 10) + max((((PLEIN - fa) * c) >> 10) - (PLEIN - fd), 0);
        if (d.y > PLEIN) flux += ((d.y - PLEIN) * c) >> 10;
    } else {
        flux = (d.y * c) >> 10;
    }
    // La maille aval ne reçoit que ce qu'elle peut contenir, compte tenu de ce
    // qu'elle laisse elle-même partir (`suite` : vitesse à sa face opposée,
    // positive quand l'eau en sort).
    int place = PLEIN - a.y + (suite > 0 ? (fa * suite) >> 10 : 0);
    if (suite < 0) place = place >> 1;
    flux = min(flux, max(place, 0));
    return min(flux, autre > 0 ? d.y >> 1 : d.y);
}
ivec4 passeTransport(ivec2 p) {
    ivec4 moi = matiere(p);
    if (moi.x == ROCHE) return moi;
    ivec2 e = axe == 0 ? ivec2(1, 0) : ivec2(0, 1);
    ivec4 v0 = vitesse(p);
    ivec4 v1 = vitesse(p + e);
    ivec4 vm = vitesse(p - e);
    ivec4 vp = vitesse(p + e + e);
    int c0 = axe == 0 ? v0.x : v0.y;   // face d'entrée de la maille (gauche ou haut)
    int c1 = axe == 0 ? v1.x : v1.y;   // face de sortie (droite ou bas)
    int cm = axe == 0 ? vm.x : vm.y;   // face d'entrée de la maille précédente
    int cp = axe == 0 ? vp.x : vp.y;   // face de sortie de la maille suivante
    int eau = moi.y;
    if (c0 > 0) eau += traverse(c0, -cm, c1, p - e - e, p - e, p);
    else if (c0 < 0) eau -= traverse(-c0, c1, -cm, p + e, p, p - e);
    if (c1 > 0) eau -= traverse(c1, -c0, cp, p - e, p, p + e);
    else if (c1 < 0) eau += traverse(-c1, cp, -c0, p + e + e, p + e, p);
    return ivec4(moi.x, eau, 0, 0);
}

// ---- Passe 6 : le sable, par blocs de 2 × 2 (règle de Margolus) ----
// Un grain seul dans son bloc part parfois en diagonale (une fois sur quatre
// dans l'air, trois fois sur quatre dans l'eau : il s'éloigne de la pile au
// lieu de tomber le long de sa paroi) ; sinon il tombe dans la maille libre du
// dessous, sinon il glisse en diagonale (talus à 45°). L'eau ne bouge pas avec lui : elle
// reste dans sa maille (le sable posé sous l'eau garde de l'eau entre ses grains).
ivec4 passeSable(ivec2 p) {
    ivec4 moi = matiere(p);
    ivec2 b = p - ivec2((p.x - phase) & 1, (p.y - (phase >> 1)) & 1);
    if (b.x < 0 || b.y < 0 || b.x + 1 >= taille.x || b.y + 1 >= taille.y) return moi;
    ivec4 hg = matiere(b);
    ivec4 hd = matiere(b + ivec2(1, 0));
    ivec4 bg = matiere(b + ivec2(0, 1));
    ivec4 bd = matiere(b + ivec2(1, 1));
    uint alea = hacher(uint(b.y * taille.x + b.x) ^ sel);
    // origine de chaque place : 0 hg, 1 hd, 2 bg, 3 bd
    int oHG = 0;
    int oHD = 1;
    int oBG = 2;
    int oBD = 3;
    int libres = (hg.x == 0 ? 1 : 0) + (hd.x == 0 ? 1 : 0) + (bg.x == 0 ? 1 : 0) + (bd.x == 0 ? 1 : 0);
    int vol = int(alea & 3u);
    if (libres == 3 && hg.x == SABLE && vol < (bd.y >= DEMI ? 3 : 1)) { oHG = 3; oBD = 0; }
    else if (libres == 3 && hd.x == SABLE && vol < (bg.y >= DEMI ? 3 : 1)) { oHD = 2; oBG = 1; }
    else {
        bool chuteG = hg.x == SABLE && bg.x == 0;
        bool chuteD = hd.x == SABLE && bd.x == 0;
        if (chuteG) { oHG = 2; oBG = 0; }
        if (chuteD) { oHD = 3; oBD = 1; }
        if (!chuteG && !chuteD) {
            if (hg.x == SABLE && bg.x != 0 && hd.x == 0 && bd.x == 0) { oHG = 3; oBD = 0; }
            else if (hd.x == SABLE && bd.x != 0 && hg.x == 0 && bg.x == 0) { oHD = 2; oBG = 1; }
        }
    }
    int place = (p.x - b.x) + 2 * (p.y - b.y);
    int origine = place == 0 ? oHG : (place == 1 ? oHD : (place == 2 ? oBG : oBD));
    if (origine == place) return moi;
    ivec4 autre = origine == 0 ? hg : (origine == 1 ? hd : (origine == 2 ? bg : bd));
    return ivec4(autre.x, moi.y, 0, 0);
}

// ---- Pinceau ----
ivec4 passeDepot(ivec2 p) {
    ivec4 moi = matiere(p);
    ivec2 e = p - centre;
    if (moi.x != 0 || e.x * e.x + e.y * e.y > rayon * rayon) return moi;
    if (depot == SABLE) return ivec4(SABLE, moi.y, 0, 0);
    if (moi.y >= DEMI) return moi;
    return ivec4(0, moi.y + PLEIN, 0, 0);
}

// ---- Image : matériau visible ----
ivec4 passeImage(ivec2 p) {
    ivec4 moi = matiere(p);
    return ivec4(moi.x != 0 ? moi.x : (moi.y >= DEMI ? 1 : 0), 0, 0, 255);
}

)
