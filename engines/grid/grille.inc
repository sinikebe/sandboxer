// Noyau du moteur « grille » (voir grille.cpp et noyau.hpp), commun au CPU et au GPU.
// Texture M (matière)  : x = solide (0 rien, 2 sable, 3 roche), y = eau libre de la maille (PLEIN = pleine), z = eau retenue par son grain.
// Texture V (vitesses) : x = vitesse à travers la face gauche (positive vers la droite),
//                        y = vitesse à travers la face du haut (positive vers le bas), en 1/1024 de maille par pas.
// Texture P (pression) : x = pression (en 1/16 d'unité de vitesse), part basse (15 bits), y = second membre,
//                        z = nature (0 sèche, 1 mouillée, 2 solide), w = part haute de la pression.
// Les trois textures tiennent en entiers de 16 bits.
SBX_NOYAU(

const int PLEIN = 1024;
const int PMAX = 4194304;   // plafond de la pression : une poche sans issue ne la fait pas monter sans fin
const int DEMI = 512;
const int CHASSE = 256;      // eau qu'un grain posé rend par pas, au plus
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
    ivec4 t = texelFetch(P, p, 0);
    return ivec4(t.w * 32768 + t.x, t.y, t.z, 0);
}
// Maille de la texture P : la pression (de 0 à PMAX) est rangée en deux parts.
ivec4 enPression(int pr, int second, int nature) { return ivec4(pr & 32767, second, nature, pr >> 15); }
// Sable posé : sur du sable ou de la roche. Un grain qui tombe laisse passer
// l'eau, il descend dans l'eau sans la soulever. Une fois posé il prend toute
// la place de sa maille : elle ne peut plus contenir d'eau, et celle qui s'y
// trouve est chassée vers les voisines (passeSecondMembre). Le niveau monte
// alors du volume du sable.
bool pose(ivec2 p, ivec4 m) { return m.x == SABLE && matiere(p + ivec2(0, 1)).x != 0; }
int contenance(ivec2 p, ivec4 m) { return pose(p, m) ? 0 : PLEIN; }
// Paroi pour l'eau : la roche, et le sable posé qui n'a plus d'eau à rendre.
bool ferme(ivec2 p) {
    ivec4 m = matiere(p);
    if (m.x == ROCHE) return true;
    return m.y <= 0 && pose(p, m);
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
    // Un grain posé rend son eau. Elle passe de grain mouillé en grain mouillé
    // jusqu'au bord du tas ; le sable sec reste une paroi.
    if (pose(p, moi)) {
        // Poche de sable mouillé sans issue : la pression a atteint son plafond,
        // on repart de zéro au lieu de la laisser pousser sur une paroi.
        if (pression(p).x >= PMAX) return ivec4(0, 0, 2, 0);
        cible = min(moi.y, CHASSE);
    }
    return enPression(pression(p).x, divergence - cible, 1);
}

// ---- Passe 3, répétée : une demi-itération de relaxation (rouge-noir) ----
// Les mailles d'un damier sont recalculées d'après leurs voisines (toutes de
// l'autre damier) ; `omega` (sur 256) permet de pousser le résultat plus loin
// (256 : Gauss-Seidel simple, ce qu'il faut avant et après la correction par
// les grilles grossières). La pression (en 1/16 d'unité de vitesse) ne descend
// pas sous zéro : l'eau peut se détacher, elle n'est pas aspirée.
ivec4 passePression(ivec2 p) {
    ivec4 moi = pression(p);
    if (moi.z != 1 || ((p.x + p.y) & 1) != damier) return enPression(moi.x, moi.y, moi.z);
    ivec4 a = pression(p + ivec2(-1, 0));
    ivec4 b = pression(p + ivec2(1, 0));
    ivec4 c = pression(p + ivec2(0, -1));
    ivec4 d = pression(p + ivec2(0, 1));
    int n = (a.z != 2 ? 1 : 0) + (b.z != 2 ? 1 : 0) + (c.z != 2 ? 1 : 0) + (d.z != 2 ? 1 : 0);
    int somme = (a.z == 1 ? a.x : 0) + (b.z == 1 ? b.x : 0) + (c.z == 1 ? c.x : 0) + (d.z == 1 ? d.x : 0) - moi.y * 16;
    int cible = (n == 0 || somme <= 0) ? 0 : somme / n;
    int ecart = cible - moi.x;
    return enPression(clamp(moi.x + ecart + part(ecart * (omega - 256), 8), 0, PMAX), moi.y, 1);
}

// ---- Correction de la pression par des grilles plus grossières (multigrille) ----
// Les demi-itérations ci-dessus ne propagent la pression que d'une maille à la
// fois. Entre deux d'entre elles, l'erreur qui reste est résolue sur des
// grilles deux, quatre, huit et seize fois plus grossières, où elle se propage
// vite, puis rapportée à la grille fine.
// Un niveau grossier tient en deux textures de 16 bits (sur un téléphone, une
// texture de 16 bits coûte deux fois moins à lire et à écrire qu'une de 32) :
// Texture CX : la correction, en deux parts (x = part basse, y = part haute).
// Texture CS : ce que la relaxation ne change pas. x, y = second membre, en
//   deux parts ; z = diagonale (nombre de liens de la maille ; 0 : rien à
//   résoudre) + 2048 x liens avec la maille du bas ; w = liens avec la maille
//   de gauche + 32 x liens avec celle du haut + 1024 x liens avec celle de droite.
// Texture GX : la correction du niveau encore plus grossier, lue pour la remonter.
int divs(int a, int b) { return a >= 0 ? a / b : -((-a) / b); }
bool dansC(ivec2 p) { return p.x >= 0 && p.y >= 0 && p.x < tailleC.x && p.y < tailleC.y; }
// Un entier de 32 bits en deux parts de 16 bits, et retour.
ivec4 enDeux(int v) {
    int h = (v + 32768) >> 16;
    return ivec4(v - h * 65536, h, 0, 0);
}
int corr(ivec2 p) {
    if (!dansC(p)) return 0;
    ivec4 t = texelFetch(CX, p, 0);
    return t.y * 65536 + t.x;
}
int grossiere(ivec2 p) {
    ivec4 t = texelFetch(GX, ivec2(p.x >> 1, p.y >> 1), 0);
    return t.y * 65536 + t.x;
}
ivec4 fixe(ivec2 p) {
    if (!dansC(p)) return ivec4(0);
    return texelFetch(CS, p, 0);
}
int membre(ivec4 s) { return s.y * 65536 + s.x; }
int diagonale(ivec4 s) { return s.z & 2047; }
int lienB(ivec4 s) { return (s.z >> 11) & 31; }
int lienG(ivec4 s) { return s.w & 31; }
int lienH(ivec4 s) { return (s.w >> 5) & 31; }
int lienD(ivec4 s) { return (s.w >> 10) & 31; }
// Diagonale et liens rangés comme dans CS (z et w). 16 liens vers le bas font
// dépasser 32767 : la valeur est ramenée dans les 16 bits signés de la texture.
ivec4 enLiens(int premier, int diag, int g, int h, int d, int b) {
    int z = diag + 2048 * b;
    if (z >= 32768) z = z - 65536;
    return ivec4(premier, 0, z, g + 32 * h + 1024 * d);
}
// Ce qu'une maille fine apporte à la grille grossière : x = résidu de son
// équation, z et w = sa diagonale et ses liens avec ses quatre voisines.
ivec4 apportFin(ivec2 p) {
    ivec4 moi = pression(p);
    if (moi.z != 1) return ivec4(0);
    ivec4 a = pression(p + ivec2(-1, 0));
    ivec4 b = pression(p + ivec2(1, 0));
    ivec4 c = pression(p + ivec2(0, -1));
    ivec4 d = pression(p + ivec2(0, 1));
    int n = (a.z != 2 ? 1 : 0) + (b.z != 2 ? 1 : 0) + (c.z != 2 ? 1 : 0) + (d.z != 2 ? 1 : 0);
    int somme = (a.z == 1 ? a.x : 0) + (b.z == 1 ? b.x : 0) + (c.z == 1 ? c.x : 0) + (d.z == 1 ? d.x : 0) - moi.y * 16;
    int r = somme - n * moi.x;
    // Une pression retenue à zéro (l'eau se détache) n'a rien à corriger.
    if (moi.x == 0 && r < 0) r = 0;
    if (moi.x >= PMAX && r > 0) r = 0;
    return enLiens(r, n, a.z == 1 ? 1 : 0, c.z == 1 ? 1 : 0, b.z == 1 ? 1 : 0, d.z == 1 ? 1 : 0);
}
// La même chose pour une maille d'un niveau grossier.
ivec4 apportNiveau(ivec2 p) {
    ivec4 s = fixe(p);
    int z = diagonale(s);
    if (z == 0) return ivec4(0, 0, s.z, s.w);
    int r = membre(s) - z * corr(p) + lienG(s) * corr(p + ivec2(-1, 0)) + lienD(s) * corr(p + ivec2(1, 0))
          + lienH(s) * corr(p + ivec2(0, -1)) + lienB(s) * corr(p + ivec2(0, 1));
    return ivec4(r, 0, s.z, s.w);
}
// Maille grossière faite de quatre mailles : somme des résidus, liens qui
// sortent du carré (les liens internes disparaissent de la diagonale). Le
// résultat est une maille de CS ; sa correction (CX) repart de zéro.
ivec4 reunir(ivec4 hg, ivec4 hd, ivec4 bg, ivec4 bd) {
    ivec4 second = enDeux(hg.x + hd.x + bg.x + bd.x);
    ivec4 liens = enLiens(0, diagonale(hg) + diagonale(hd) + diagonale(bg) + diagonale(bd)
                             - 2 * (lienG(hd) + lienG(bd) + lienH(bg) + lienH(bd)),
                          lienG(hg) + lienG(bg), lienH(hg) + lienH(hd), lienD(hd) + lienD(bd), lienB(bg) + lienB(bd));
    return ivec4(second.x, second.y, liens.z, liens.w);
}
ivec4 passeRestreindreFin(ivec2 q) {
    ivec2 p = ivec2(q.x * 2, q.y * 2);
    return reunir(apportFin(p), apportFin(p + ivec2(1, 0)), apportFin(p + ivec2(0, 1)), apportFin(p + ivec2(1, 1)));
}
ivec4 passeRestreindre(ivec2 q) {
    ivec2 p = ivec2(q.x * 2, q.y * 2);
    return reunir(apportNiveau(p), apportNiveau(p + ivec2(1, 0)), apportNiveau(p + ivec2(0, 1)), apportNiveau(p + ivec2(1, 1)));
}
// Une demi-itération (Gauss-Seidel rouge-noir) sur un niveau grossier : rend
// la maille de CX.
ivec4 passeLisser(ivec2 p) {
    ivec4 s = fixe(p);
    int z = diagonale(s);
    if (z == 0 || ((p.x + p.y) & 1) != damier) return texelFetch(CX, p, 0);
    int somme = membre(s) + lienG(s) * corr(p + ivec2(-1, 0)) + lienD(s) * corr(p + ivec2(1, 0))
              + lienH(s) * corr(p + ivec2(0, -1)) + lienB(s) * corr(p + ivec2(0, 1));
    return enDeux(divs(somme, z));
}
// Sur la carte, une itération entière en une seule passe : même résultat que
// les deux demi-itérations, damier 0 puis damier 1. Avec neuf = 1 le niveau
// vient d'être créé : sa correction vaut zéro partout, la texture CX n'est pas
// lue. Avec prolonge = 1 la passe ajoute d'abord la correction du niveau plus
// grossier, comme passeProlonger. Une maille sans diagonale n'a aucun lien :
// ce qu'on lit chez elle est multiplié par zéro.
int recue(ivec2 p) {
    if (!dansC(p)) return 0;
    int c = neuf != 0 ? 0 : corr(p);
    if (prolonge != 0) c += grossiere(p);
    return c;
}
// Correction d'une maille (dont `s` est la maille de CS) après la demi-itération du damier 0.
int apresDamier0(ivec2 p, ivec4 s) {
    int z = diagonale(s);
    if (z == 0) return 0;
    if (((p.x + p.y) & 1) != 0) return recue(p);
    int somme = membre(s) + lienG(s) * recue(p + ivec2(-1, 0)) + lienD(s) * recue(p + ivec2(1, 0))
              + lienH(s) * recue(p + ivec2(0, -1)) + lienB(s) * recue(p + ivec2(0, 1));
    return divs(somme, z);
}
ivec4 passeLisserDeux(ivec2 p) {
    ivec4 s = fixe(p);
    int z = diagonale(s);
    if (z == 0) return ivec4(0);
    if (((p.x + p.y) & 1) == 0) return enDeux(apresDamier0(p, s));
    int somme = membre(s) + lienG(s) * apresDamier0(p + ivec2(-1, 0), fixe(p + ivec2(-1, 0)))
              + lienD(s) * apresDamier0(p + ivec2(1, 0), fixe(p + ivec2(1, 0)))
              + lienH(s) * apresDamier0(p + ivec2(0, -1), fixe(p + ivec2(0, -1)))
              + lienB(s) * apresDamier0(p + ivec2(0, 1), fixe(p + ivec2(0, 1)));
    return enDeux(divs(somme, z));
}
// La correction du niveau plus grossier s'ajoute à celle de ce niveau...
ivec4 passeProlonger(ivec2 p) {
    if (diagonale(fixe(p)) == 0) return texelFetch(CX, p, 0);
    return enDeux(corr(p) + grossiere(p));
}
// ... et celle du premier niveau à la pression, qui reste positive. Une maille
// sans pression qui a encore de la place (second membre positif : l'eau y est
// détendue ou s'y détache) ne reçoit pas de correction : les grilles grossières
// ne savent pas qu'elle ne résiste pas, et la mettre sous pression arrêterait
// l'eau qui retombe au lieu de la laisser se retasser. L'itération fine qui
// suit lui rend sa pression si ses voisines en ont assez.
int recevoir(ivec4 moi, int correction) {
    if (moi.x == 0 && moi.y > 0 && correction > 0) return 0;
    return clamp(moi.x + correction, 0, PMAX);
}
ivec4 passeProlongerFin(ivec2 p) {
    ivec4 moi = pression(p);
    if (moi.z != 1) return enPression(moi.x, moi.y, moi.z);
    return enPression(recevoir(moi, grossiere(p)), moi.y, moi.z);
}

// Sur la carte, la même prolongation et la demi-itération du damier 0 qui la
// suit, en une seule passe.
ivec4 pressionRecue(ivec2 p) {
    ivec4 c = pression(p);
    if (c.z != 1) return c;
    return ivec4(recevoir(c, grossiere(p)), c.y, c.z, 0);
}
ivec4 passeProlongerFinDamier0(ivec2 p) {
    ivec4 moi = pressionRecue(p);
    if (moi.z != 1 || ((p.x + p.y) & 1) != 0) return enPression(moi.x, moi.y, moi.z);
    ivec4 a = pressionRecue(p + ivec2(-1, 0));
    ivec4 b = pressionRecue(p + ivec2(1, 0));
    ivec4 c = pressionRecue(p + ivec2(0, -1));
    ivec4 d = pressionRecue(p + ivec2(0, 1));
    int n = (a.z != 2 ? 1 : 0) + (b.z != 2 ? 1 : 0) + (c.z != 2 ? 1 : 0) + (d.z != 2 ? 1 : 0);
    int somme = (a.z == 1 ? a.x : 0) + (b.z == 1 ? b.x : 0) + (c.z == 1 ? c.x : 0) + (d.z == 1 ? d.x : 0) - moi.y * 16;
    int cible = (n == 0 || somme <= 0) ? 0 : somme / n;
    int ecart = cible - moi.x;
    return enPression(clamp(moi.x + ecart + part(ecart * (omega - 256), 8), 0, PMAX), moi.y, 1);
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
    int cd = contenance(amont, d);
    int ca = contenance(aval, a);
    // Entre deux grains posés et mouillés l'eau circule : celle du cœur d'un
    // tas rejoint ainsi son bord.
    if (cd == 0 && ca == 0 && a.y > 0) ca = PLEIN;
    int fd = min(d.y, cd);
    int fa = min(a.y, ca);
    bool bord = a.y < VIDE || r.y < VIDE || ferme(derriere);
    // Arrondi tiré au sort, le même pour les deux mailles de la face : sans
    // lui, une vitesse faible ne transporte rien (moins d'une unité par pas) et
    // une eau un peu détendue ne se retasse jamais.
    int alea = int(hacher(uint((amont.y + aval.y) * taille.x * 2 + amont.x + aval.x) ^ sel) & 1023u);
    int flux;
    // L'eau chassée par un grain posé sort au volume que la vitesse demande,
    // si peu qu'il en reste : la pression a compté ce volume.
    if (cd == 0) flux = c;
    else if (bord) {
        flux = ((fa * c + alea) >> 10) + max((((ca - fa) * c) >> 10) - (cd - fd), 0);
        if (d.y > cd) flux += ((d.y - cd) * c) >> 10;
    } else {
        flux = (d.y * c + alea) >> 10;
    }
    // La maille aval ne reçoit que ce qu'elle peut contenir, compte tenu de ce
    // qu'elle laisse elle-même partir (`suite` : vitesse à sa face opposée,
    // positive quand l'eau en sort).
    int place = ca - a.y + (suite > 0 ? (fa * suite) >> 10 : 0);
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
    return ivec4(moi.x, eau, moi.z, moi.w);
}

// La réserve de chaque grain reçoit au plus 1/4 de maille. L'eau propre à
// la maille et l'eau qui touche la face active alimentent les pores.
ReservePore reserveGrille(ivec2 p, ivec4 m) {
    int cin = 0;
    if (m.y > 0 && m.x != ROCHE) {
        ivec4 v = vitesse(p);
        int vx = (v.x + vitesse(p + ivec2(1,0)).x) / 2;
        int vy = (v.y + vitesse(p + ivec2(0,1)).y) / 2;
        cin = (vx * vx + vy * vy) / (8 * gravite);
    }
    ReservePore r = reservePore(m.x == ROCHE ? 0 : m.y, m.z, m.x == SABLE ? PLEIN / 4 : 0,
                       -256 * p.y, -256 * p.y, 0, cin);
    r.cinetiqueLiee = 256 * (m.w >> 3);
    return r;
}
MouillagePore effetPores(ivec2 p) {
    ivec4 m = matiere(p);
    if (m.x == ROCHE || (m.x != SABLE && m.y == 0)) return mouillagePore(m, ivec4(0));
    ivec2 q = voisinePores(p, phase);
    ivec4 v = matiere(q);
    if ((m.x != SABLE && v.x != SABLE) || (m.y == 0 && v.y == 0 && m.z == 0 && v.z == 0))
        return mouillagePore(m, ivec4(0));
    MouillagePore r = echangePores(reserveGrille(p, m), reserveGrille(q, v), PLEIN / 32);
    r.matiere = ivec4(m.x, r.matiere.x, r.matiere.y, r.matiere.y > 0 ? m.w : (m.w & 7));
    return r;
}
ivec4 passePores(ivec2 p) { return effetPores(p).matiere; }
ivec4 energieAuPixel(ivec2 p) { return effetPores(p).energie; }

// ---- Passe 6 : le sable, par blocs de 2 × 2 (règle de Margolus) ----
// Un grain seul dans son bloc part parfois en diagonale (une fois sur quatre
// dans l'air, trois fois sur quatre dans l'eau : il s'éloigne de la pile au
// lieu de tomber le long de sa paroi) ; sinon il tombe dans la maille libre du
// dessous, sinon il glisse en diagonale (talus à 45°). L'eau ne bouge pas avec lui : le grain
// arrivé dans une maille d'eau la chasse ensuite par la pression (contenance).
int sourceBlocSable(ivec2 p, ivec2 b, ivec4 hg, ivec4 hd, ivec4 bg, ivec4 bd) {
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
            if (hg.x == SABLE && bg.x != 0 && hd.x == 0 && bd.x == 0 && (int(alea & 255u) >= min(248, hg.z * 3 / 4 + (hg.w & 7) * 24))) { oHG = 3; oBD = 0; }
            else if (hd.x == SABLE && bd.x != 0 && hg.x == 0 && bg.x == 0 && (int(alea & 255u) >= min(248, hd.z * 3 / 4 + (hd.w & 7) * 24))) { oHD = 2; oBG = 1; }
        }
    }
    int place = (p.x - b.x) + 2 * (p.y - b.y);
    return place == 0 ? oHG : (place == 1 ? oHD : (place == 2 ? oBG : oBD));
}

ivec2 origineSable(ivec2 p) {
    ivec2 b = p - ivec2((p.x - phase) & 1, (p.y - (phase >> 1)) & 1);
    if (b.x < 0 || b.y < 0 || b.x + 1 >= taille.x || b.y + 1 >= taille.y) return p;
    ivec4 hg = matiere(b);
    ivec4 hd = matiere(b + ivec2(1, 0));
    ivec4 bg = matiere(b + ivec2(0, 1));
    ivec4 bd = matiere(b + ivec2(1, 1));
    int origine = sourceBlocSable(p, b, hg, hd, bg, bd);
    return b + ivec2(origine & 1, origine >> 1);
}

ivec4 passeSable(ivec2 p) {
    ivec4 moi = matiere(p);
    ivec2 b = p - ivec2((p.x - phase) & 1, (p.y - (phase >> 1)) & 1);
    if (b.x < 0 || b.y < 0 || b.x + 1 >= taille.x || b.y + 1 >= taille.y) return moi;
    ivec4 hg = matiere(b);
    ivec4 hd = matiere(b + ivec2(1, 0));
    ivec4 bg = matiere(b + ivec2(0, 1));
    ivec4 bd = matiere(b + ivec2(1, 1));
    int place = (p.x - b.x) + 2 * (p.y - b.y);
    int origine = sourceBlocSable(p, b, hg, hd, bg, bd);
    if (origine == place) return moi;
    ivec4 autre = origine == 0 ? hg : (origine == 1 ? hd : (origine == 2 ? bg : bd));
    // Le signe signale une chute effective jusqu'à la passe de contact. Les
    // trois bits bas sont disponibles pour le tassement de la semelle.
    int memoire = autre.x == SABLE && autre.z > 0 ? -(autre.w + 8) - 1 : autre.w;
    return ivec4(autre.x, moi.y, autre.z, memoire);
}

// ---- Pinceau ----
// K spécifique de l'eau portée = m·g fois le nombre de lignes réellement
// descendues depuis le repos. Une file de grains qui tombe ensemble ne
// dissipe rien avant d'être portée par de la roche, un corps ou le fond.
MouillagePore effetVol(ivec2 p) {
    ivec4 s = matiere(p);
    if (s.x != SABLE || s.z == 0) return mouillagePore(s, ivec4(0));
    bool descendu = s.w < 0;
    int memoire = descendu ? -(s.w + 1) : s.w;
    int hauteur = memoire >> 3;
    if (hauteur == 0) return mouillagePore(s, ivec4(0));
    int y = p.y + 1;
    while (y < taille.y && matiere(ivec2(p.x,y)).x == SABLE) ++y;
    bool pose = y == taille.y || matiere(ivec2(p.x,y)).x != 0;
    int chute = descendu ? s.z : 0;
    int choc = pose ? s.z * hauteur : 0;
    s.w = pose ? (memoire & 7) : memoire;
    return mouillagePore(s, ivec4(-chute,chute-choc,choc,0));
}
ivec4 passeVol(ivec2 p) { return effetVol(p).matiere; }
ivec4 energieVol(ivec2 p) { return effetVol(p).energie; }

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
    return ivec4(moi.x != 0 ? moi.x : (moi.y >= DEMI ? 1 : 0), saturationPores(moi.z, PLEIN / 4), 0, 255);
}

)
