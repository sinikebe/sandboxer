// Noyau du moteur « pbf » (voir pbf.cpp et noyau.hpp), commun au CPU et au GPU.
// Tout est calculé en entiers, pour que la carte et le CPU donnent le même résultat au bit près.
// L'unité de longueur est la taille d'une particule (`echelle` pixels), découpée en 65 536 (UN).
// Texture X (particules) : x, y = position ; z, w = vitesse par pas. x < 0 : place libre.
// Texture Q (particules) : x, y = position en cours de correction ; z = pression à appliquer à la prochaine
// correction ; w = pression cumulée du pas, gardée d'un pas au suivant (2^20 = 1).
// Texture G (grille de recherche, une case par unité) : x, y = numéro + 1 de deux particules de la case
// (la plus grande et la plus petite ; le même numéro s'il n'y en a qu'une), ou 0. Une seule texture :
// chaque lecture coûte sur un téléphone, et une passe en fait jusqu'à 25 dans la grille.
// Texture S (une maille par pixel) : matériau (0 rien, 2 sable, 3 roche, 4 corps),
// eau retenue par le grain, identifiant du dernier donneur et montant reçu.
// Texture W (particules) : eau libre en 1/256 de pixel source, lorsque l’absorption est active.
SBX_NOYAU(

const int UN = 65536;
const int DEMI = 32768;
const int PORTEE = 8192;             // rayon du noyau : 2 particules (2^12 = 1)
const int PORTEE2 = 67108864;        // son carré (2^24 = 1)
const int REPOS = 36700160;          // somme des (h² - r²)³ voisins au repos : 140 (2^18 = 1), une particule par case
const int SOUPLE = 575;              // relâchement de la contrainte de densité (2^10 = 1)
const int PRESSION_MAX = 2097152;    // 2 (2^20 = 1)
const int REPRISE = 860;             // part de la pression du pas précédent appliquée d'emblée, sur 1024 (plus : l'eau bat ; moins : elle se tasse)
const int AMORTI = 1019;             // part de la vitesse gardée à chaque pas, sur 1024
const int VMAX = 52429;              // 0,8 particule par pas
const int RECUL = 19661;             // correction la plus grande par itération : 0,3 particule
const int BORD = 3277;               // 0,05 particule
const int ECART = 19;                // force de la répulsion à très courte distance
const int SABLE = 2;

// Décalage et division qui arrondissent vers zéro, aussi pour les nombres négatifs.
int dec(int v, int n) { return v >= 0 ? v >> n : -((-v) >> n); }
int quotient(int a, int b) { return a >= 0 ? a / b : -((-a) / b); }
// a × 4096 / b sans dépasser 32 bits (a >= 0, 0 < b < 2^21) ; plafonné à 2^27.
int diviser12(int a, int b) {
    int q1 = a / b;
    if (q1 >= 32768) return 134217728;
    int r = (a - q1 * b) << 6;
    int q2 = r / b;
    r = (r - q2 * b) << 6;
    return (q1 << 12) + (q2 << 6) + r / b;
}

ivec2 adresse(int i) { return ivec2(i % rangee, i / rangee); }
// Paroi pour l'eau : la roche, les corps, et le sable posé (sur du sable, de
// la roche ou le fond). Un grain qui tombe traverse l'eau sans la soulever.
bool solide(ivec2 c) {
    if (c.x < 0 || c.y < 0 || c.x >= taille.x || c.y >= taille.y) return true;
    int m = texelFetch(S, c, 0).x;
    if (m != SABLE) return m != 0;
    return c.y + 1 >= taille.y || texelFetch(S, c + ivec2(0, 1), 0).x != 0;
}
// Les deux particules connues de la case `c` (x et y ; 0 = aucune). x = -1 : la case est une paroi
// (pixel central solide, voir passeVide), ou hors du monde.
ivec2 occupants(ivec2 c) {
    if (c.x < 0 || c.y < 0 || c.x >= cases.x || c.y >= cases.y) return ivec2(-1, 0);
    ivec4 g = texelFetch(G, c, 0);
    return ivec2(g.x, g.y == g.x ? 0 : g.y);
}

// Vrai si le point est dans un pixel solide.
bool dansSolide(ivec2 u) { return solide(ivec2((u.x * echelle) >> 16, (u.y * echelle) >> 16)); }

// Noyau pour un écart (ex, ey) entre deux particules. x, y : pente du noyau,
// dirigée comme l'écart, de longueur (h - d)² (2^14 = 1) ; z : (h² - d²)³
// (2^18 = 1), ou -1 hors de portée ; w : distance d (2^12 = 1).
ivec4 lissage(int ex, int ey) {
    if (ex >= 131072 || ex <= -131072 || ey >= 131072 || ey <= -131072) return ivec4(0, 0, -1, 0);
    int rx = dec(ex, 4);
    int ry = dec(ey, 4);
    int r2 = rx * rx + ry * ry;
    if (r2 >= PORTEE2) return ivec4(0, 0, -1, 0);
    int ka = (PORTEE2 - r2) >> 13;
    int k3 = (((ka * ka) >> 10) * ka) >> 5;
    // Racine entière : l'arrondi de la racine flottante est rattrapé, pour un résultat exact partout.
    int d = int(sqrt(float(r2)));
    if (d * d > r2) d = d - 1;
    if (d * d > r2) d = d - 1;
    if ((d + 1) * (d + 1) <= r2) d = d + 1;
    if ((d + 1) * (d + 1) <= r2) d = d + 1;
    int hd = PORTEE - d;
    // Sous un huitième de particule, la pente décroît vers zéro avec la distance.
    int w = (hd * hd) / max(d, 512);
    return ivec4(dec(rx * w, 10), dec(ry * w, 10), k3, d);
}

// Déplace une particule de `avant` vers `apres` sans entrer dans un solide :
// le trajet est parcouru par petits pas (moins d'un pixel), et la particule
// glisse le long de la paroi qu'elle rencontre. Si du sable vient de la
// recouvrir, elle remonte d'un pixel par pas. La distance gardée au bord du
// monde dépend de la particule : alignées sur la même verticale, elles
// s'empileraient en colonne le long du bord.
ivec2 heurter(ivec2 avant, ivec2 apres, int moi) {
    int marge = BORD + (26214 * (moi % 97)) / 97;
    int large = (taille.x * UN) / echelle;
    int haut = (taille.y * UN) / echelle;
    apres = ivec2(clamp(apres.x, marge, large - marge), clamp(apres.y, BORD, haut - BORD));
    if (dansSolide(avant)) return ivec2(avant.x, max(avant.y - UN / echelle, BORD));
    ivec2 pas = ivec2(quotient(apres.x - avant.x, fins), quotient(apres.y - avant.y, fins));
    ivec2 ici = avant;
    for (int k = 0; k < fins; k++) {
        ivec2 la = ici + pas;
        if (!dansSolide(la)) ici = la;
        else if (!dansSolide(ivec2(la.x, ici.y))) ici = ivec2(la.x, ici.y);
        else if (!dansSolide(ivec2(ici.x, la.y))) ici = ivec2(ici.x, la.y);
    }
    return ici;
}

// ---- Passe 1 : gravité et position prévue ----
// La pression du pas précédent est reprise : sans elle, quelques itérations
// ne suffisent pas à porter une colonne d'eau, qui se tasse sous son poids.
ivec4 passePrediction(ivec2 p) {
    ivec4 x = texelFetch(X, p, 0);
    if (x.x < 0 || (absorption != 0 && texelFetch(W, p, 0).x == 0)) return ivec4(-1, -1, 0, 0);
    int vx = clamp(x.z, -VMAX, VMAX);
    int vy = clamp(x.w + gravite, -VMAX, VMAX);
    ivec2 q = heurter(ivec2(x.x, x.y), ivec2(x.x + vx, x.y + vy), p.y * rangee + p.x);
    int garde = (clamp(texelFetch(Q, p, 0).w, 0, PRESSION_MAX) * REPRISE) >> 10;
    return ivec4(q.x, q.y, garde, garde);
}

// La contribution d'une particule à la densité et aux forces de pression
// suit la masse libre qu'elle conserve après le contact avec les pores.
int fractionLibre(ivec2 a) {
    return min(256, (texelFetch(W, a, 0).x + echelle * echelle / 2) / (echelle * echelle));
}
int pondere(int v, int fraction) {
    if (fraction == 256) return v;
    // Le noyau de densité atteint 2^24 : répartir le produit évite de
    // déborder un entier signé quand les particules sont presque pleines.
    int entier = dec(v, 8);
    return entier * fraction + dec((v - entier * 256) * fraction, 8);
}

// ---- Passe 2, à chaque itération : densité autour de la particule et pression ----
// La pression mesure de combien la particule doit s'écarter de ses voisines
// pour que l'eau retrouve sa densité de repos. Elle reste positive ou nulle :
// l'eau pousse, elle ne retient pas ; une eau moins dense tombe librement.
ivec4 passeLambda(ivec2 p) {
    ivec4 q = texelFetch(Q, p, 0);
    if (q.x < 0) return q;
    int moi = p.y * rangee + p.x + 1;
    ivec2 g = ivec2(q.x >> 16, q.y >> 16);
    int densite = 0;
    int sx = 0;
    int sy = 0;
    int carres = 0;
    for (int dy = -2; dy <= 2; dy++) {
        for (int dx = -2; dx <= 2; dx++) {
            ivec2 ou = g + ivec2(dx, dy);
            // Une case de paroi compte comme une particule immobile en son centre :
            // sans elle l'eau, moins dense près des parois, s'y tasserait.
            ivec2 deux = occupants(ou);
            if (deux.x < 0) {
                ivec4 n = lissage(q.x - ou.x * UN - DEMI, q.y - ou.y * UN - DEMI);
                if (n.z >= 0) {
                    densite += n.z;
                    sx += n.x;
                    sy += n.y;
                }
                continue;
            }
            for (int i = 0; i < 2; i++) {
                int j = i == 0 ? deux.x : deux.y;
                if (j == 0 || j == moi) continue;
                ivec2 a = adresse(j - 1);
                ivec4 o = texelFetch(Q, a, 0);
                ivec4 n = lissage(q.x - o.x, q.y - o.y);
                if (n.z < 0) continue;
                if (absorption != 0) {
                    int fraction = fractionLibre(a);
                    n.x = pondere(n.x, fraction);
                    n.y = pondere(n.y, fraction);
                    n.z = pondere(n.z, fraction);
                }
                densite += n.z;
                sx += n.x;
                sy += n.y;
                int px = dec(n.x, 4);
                int py = dec(n.y, 4);
                carres += px * px + py * py;
            }
        }
    }
    sx = clamp(dec(sx, 4), -16384, 16384);
    sy = clamp(dec(sy, 4), -16384, 16384);
    int raideur = ((sx * sx + sy * sy + carres) >> 10) + SOUPLE;
    int contrainte = densite - REPOS;
    int correction = diviser12(contrainte >= 0 ? contrainte : -contrainte, raideur) / 60;
    // La pression reste positive ou nulle.
    int cumul = clamp(q.w + (contrainte >= 0 ? correction : -correction), 0, PRESSION_MAX);
    return ivec4(q.x, q.y, cumul - q.w, cumul);
}

// Répulsion à très courte distance, d'après le (h² - d²)³ du noyau : elle
// empêche les particules de s'agglutiner, et de se coller aux parois.
int repulsion(int k3) {
    int proche = ((k3 >> 6) * 78) >> 12;
    proche = (proche * proche) >> 12;
    proche = (proche * proche) >> 12;
    return (proche * ECART) >> 4;
}

// ---- Passe 3, à chaque itération : correction de la position ----
ivec4 passeCorrection(ivec2 p) {
    ivec4 q = texelFetch(Q, p, 0);
    if (q.x < 0) return q;
    int moi = p.y * rangee + p.x + 1;
    ivec2 g = ivec2(q.x >> 16, q.y >> 16);
    int ax = 0;
    int ay = 0;
    for (int dy = -2; dy <= 2; dy++) {
        for (int dx = -2; dx <= 2; dx++) {
            ivec2 ou = g + ivec2(dx, dy);
            ivec2 deux = occupants(ou);
            if (deux.x < 0) {
                ivec4 n = lissage(q.x - ou.x * UN - DEMI, q.y - ou.y * UN - DEMI);
                if (n.z >= 0) {
                    int l = dec(q.z, 5) + repulsion(n.z);
                    ax += dec(l * dec(n.x, 3), 10);
                    ay += dec(l * dec(n.y, 3), 10);
                }
                continue;
            }
            for (int i = 0; i < 2; i++) {
                int j = i == 0 ? deux.x : deux.y;
                if (j == 0 || j == moi) continue;
                ivec2 a = adresse(j - 1);
                ivec4 o = texelFetch(Q, a, 0);
                ivec4 n = lissage(q.x - o.x, q.y - o.y);
                if (n.z < 0) continue;
                int fraction = absorption != 0 ? fractionLibre(a) : 256;
                if (n.w < 64) {
                    // Deux particules au même point : elles partent de côtés opposés.
                    ax += pondere(moi > j ? BORD : -BORD, fraction);
                    continue;
                }
                int l = pondere(dec(q.z + o.z, 5) + repulsion(n.z), fraction);
                ax += dec(l * dec(n.x, 3), 10);
                ay += dec(l * dec(n.y, 3), 10);
            }
        }
    }
    ivec2 n = heurter(ivec2(q.x, q.y), ivec2(q.x + clamp(ax, -RECUL, RECUL), q.y + clamp(ay, -RECUL, RECUL)), moi - 1);
    return ivec4(n.x, n.y, q.z, q.w);
}

// ---- Passe 4 : vitesse = déplacement réel du pas ----
ivec4 passeVitesse(ivec2 p) {
    ivec4 x = texelFetch(X, p, 0);
    if (x.x < 0) return x;
    ivec4 q = texelFetch(Q, p, 0);
    if (q.x < 0) return ivec4(-1, -1, 0, 0);
    return ivec4(q.x, q.y, dec((q.x - x.x) * AMORTI, 10), dec((q.y - x.y) * AMORTI, 10));
}

)
