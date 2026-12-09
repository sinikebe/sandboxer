// Noyau du moteur « tuyaux » (voir tuyaux.cpp et noyau.hpp), commun au CPU et au GPU.
// Texture T (terrain) : x = hauteur de sable, y = profondeur d'eau, z = 1 pour un mur, w = eau retenue par le sable.
// Texture F (tuyaux)  : débit du tuyau de gauche (x, positif vers la droite) et du tuyau du haut
//                       (y, positif vers le bas) ; ceux de droite et du bas sont chez les voisines.
// Hauteurs en 1/256 de niveau, débits en 1/16 de cette unité par pas (pour que
// l'eau coule encore sur une pente très faible).
SBX_NOYAU(

const int MUR = 1;

ivec4 terrain(ivec2 p) {
    if (p.x < 0 || p.y < 0 || p.x >= taille.x || p.y >= taille.y) return ivec4(0, 0, MUR, 0);
    return texelFetch(T, p, 0);
}
ivec4 tuyaux(ivec2 p) {
    if (p.x < 0 || p.y < 0 || p.x >= taille.x || p.y >= taille.y) return ivec4(0);
    return texelFetch(F, p, 0);
}

// Partage signé : même arrondi (vers zéro) dans les deux sens.
int part(int v, int k) { return v >= 0 ? v >> k : -((-v) >> k); }

// Nouveau débit du tuyau qui va de `amont` vers `aval` (positif dans ce sens) :
// il garde son élan, perd un peu par frottement (davantage dans un film d'eau
// mince) et accélère selon l'écart des surfaces. Il ne peut pas emporter plus
// d'eau que n'en a la maille d'où il part.
int pousser(ivec4 amont, ivec4 aval, int debit) {
    if (amont.z == MUR || aval.z == MUR) return 0;
    int ecart = (amont.x + amont.y) - (aval.x + aval.y);
    debit = debit - part(debit, frottement) + ecart * 5;
    int source = debit > 0 ? amont.y : aval.y;
    if (source < mince) debit = debit - part(debit, 1);
    return clamp(debit, -aval.y * 16, amont.y * 16);
}

// Passe 1 : débit des tuyaux de gauche (x) et du haut (y) de la maille.
ivec4 passeDebits(ivec2 p) {
    ivec4 moi = terrain(p);
    ivec4 f = tuyaux(p);
    return ivec4(pousser(terrain(p + ivec2(-1, 0)), moi, f.x), pousser(terrain(p + ivec2(0, -1)), moi, f.y), 0, 0);
}

// Fraction (sur 1024) de ses débits sortants qu'une maille peut honorer : elle
// ne donne pas plus d'eau qu'elle n'en a.
// Sur CPU, la fraction est calculée une fois par maille et gardée (plus un)
// dans le z des tuyaux ; sur la carte ce z vaut zéro et elle est recalculée.
int honore(ivec2 p) {
    ivec4 f = tuyaux(p);
    if (f.z != 0) return f.z - 1;
    int sort = max(-part(f.x, 4), 0) + max(-part(f.y, 4), 0) + max(part(tuyaux(p + ivec2(1, 0)).x, 4), 0) + max(part(tuyaux(p + ivec2(0, 1)).y, 4), 0);
    int eau = terrain(p).y;
    if (sort <= eau) return 1024;
    return (eau << 10) / sort;
}
// Eau réellement passée par un tuyau pendant le pas, de `amont` vers `aval`.
int reel(int seizieme, ivec2 amont, ivec2 aval) {
    int debit = part(seizieme, 4);
    if (debit > 0) { int k = honore(amont); return k == 1024 ? debit : (debit * k) >> 10; }
    if (debit < 0) { int k = honore(aval); return k == 1024 ? debit : -((-debit * k) >> 10); }
    return 0;
}

// Sable qui glisse de `moi` vers `voisin` quand la pente dépasse le talus.
int glisser(ivec4 moi, ivec4 voisin) {
    if (moi.z == MUR || voisin.z == MUR) return 0;
    int cohesion = moi.w == 0 ? 0 : (talus * saturationPores(moi.w, moi.x / 4)) / 255;
    int ecart = moi.x - voisin.x - talus - cohesion;
    if (ecart <= 0) return 0;
    return min(moi.x >> 2, ecart >> 3);
}

// Passe 2 : l'eau suit les débits, le sable glisse. Ce qui sort d'une maille
// entre dans sa voisine : rien ne se perd.
// Le grain emporte sa part d'eau liée. Le même flux entier est débité et
// crédité aux deux extrémités. Sur une très haute colonne, le partage en
// 255 fractions évite le débordement du produit.
int eauEmportee(ivec4 sable, int volume) {
    if (sable.w == 0 || volume == 0) return 0;
    if (volume <= 2147483647 / sable.w) return (volume * sable.w) / sable.x;
    int partLiee = saturationPores(sable.w, sable.x);
    return min(sable.w / 4, (volume / 255) * partLiee + ((volume % 255) * partLiee) / 255);
}

ivec4 passeHauteurs(ivec2 p) {
    ivec4 moi = terrain(p);
    if (moi.z == MUR) return moi;
    ivec2 g = p + ivec2(-1, 0);
    ivec2 d = p + ivec2(1, 0);
    ivec2 h = p + ivec2(0, -1);
    ivec2 b = p + ivec2(0, 1);
    ivec4 f = tuyaux(p);
    int eau = moi.y + reel(f.x, g, p) + reel(f.y, h, p) - reel(tuyaux(d).x, p, d) - reel(tuyaux(b).y, p, b);
    ivec4 tg = terrain(g);
    ivec4 td = terrain(d);
    ivec4 th = terrain(h);
    ivec4 tb = terrain(b);
    ivec4 sort = ivec4(glisser(moi, tg), glisser(moi, td), glisser(moi, th), glisser(moi, tb));
    ivec4 entre = ivec4(glisser(tg, moi), glisser(td, moi), glisser(th, moi), glisser(tb, moi));
    int sable = moi.x - sort.x - sort.y - sort.z - sort.w + entre.x + entre.y + entre.z + entre.w;
    int retenue = moi.w;
    if (absorption != 0) {
        retenue += eauEmportee(tg, entre.x) + eauEmportee(td, entre.y) + eauEmportee(th, entre.z) + eauEmportee(tb, entre.w)
                 - eauEmportee(moi, sort.x) - eauEmportee(moi, sort.y) - eauEmportee(moi, sort.z) - eauEmportee(moi, sort.w);
        int exces = max(0, retenue - sable / 4);
        retenue -= exces;
        eau += exces;
    }
    return ivec4(sable, eau, 0, retenue);
}

ReservePore reserveColonne(ivec4 t) {
    if (t.z == MUR) return reservePore(0,0,0,0,0,1,0);
    // Demi-unités de hauteur : centre du solide h_s/2, fond du
    // liquide h_s. Les positions x,y sur la carte ne sont pas des altitudes.
    return reservePore(t.y, t.w, t.x / 4, 2 * t.x, t.x, 1, 0);
}
MouillagePore effetPores(ivec2 p) {
    ivec4 m = terrain(p);
    if (m.z == MUR || (m.x == 0 && m.y == 0)) return mouillagePore(m, ivec4(0));
    ivec2 q = voisinePores(p, phasePores);
    ivec4 v = terrain(q);
    if ((m.x < 4 && v.x < 4) || (m.y == 0 && v.y == 0 && m.w == 0 && v.w == 0))
        return mouillagePore(m, ivec4(0));
    MouillagePore r = echangePores(reserveColonne(m), reserveColonne(v), 32);
    r.matiere = ivec4(m.x, r.matiere.x, m.z, r.matiere.y);
    return r;
}
ivec4 passePores(ivec2 p) { return effetPores(p).matiere; }

// Après l'absorption, le liquide à l'entrée de chaque tuyau a perdu une
// fraction de sa masse. Cette fraction de son débit est immobilisée dans
// le sable ; l'énergie cinétique perdue par la conduite devient chaleur.
int freinerFace(ivec2 amont, int debit) {
    if (debit == 0) return 0;
    int avant = terrain(amont).y;
    if (avant <= 0) return debit;
    int pris = avant - texelFetch(N, amont, 0).y;
    if (pris <= 0) return debit;
    int f = max(debit, -debit);
    // Le débit transportable reste borné à 16 fois la hauteur du donneur
    // au pas précédent. Répartir le produit évite f * pris pour les hautes colonnes.
    int freine = (f / avant) * pris;
    int reste = f % avant;
    if (reste > 0) {
        if (reste <= 2147483647 / pris) freine += (reste * pris) / avant;
        else {
            int cumul = 0;
            for (int k = 0; k < pris; ++k) {
                if (cumul >= avant - reste) { cumul -= avant - reste; ++freine; }
                else cumul += reste;
            }
        }
    }
    return debit < 0 ? debit + freine : debit - freine;
}
ivec4 passeFreinPores(ivec2 p) {
    ivec4 f = tuyaux(p);
    int fx = freinerFace(f.x > 0 ? p + ivec2(-1,0) : p, f.x);
    int fy = freinerFace(f.y > 0 ? p + ivec2(0,-1) : p, f.y);
    return ivec4(fx, fy, f.z, f.w);
}
// Pour un gain du débit de 5/16, l'énergie cinétique de chaque conduite
// en demi-unités de hauteur est Q²/80 (Q a quatre bits fractionnaires).
int perteConduite(int debit, int finalDebit) {
    int a = max(debit, -debit), b = max(finalDebit, -finalDebit), d = a - b;
    int r = b % 80;
    return d * (a / 80 + b / 80) + (d * (a % 80 + r) + (r * r) % 80) / 80;
}
int chaleurConduites(ivec2 p, ivec4 apres) {
    ivec4 f = tuyaux(p);
    return perteConduite(f.x, apres.x) + perteConduite(f.y, apres.y);
}
ivec4 energieAuPixel(ivec2 p) {
    ivec4 e = effetPores(p).energie;
    int perte = chaleurConduites(p, passeFreinPores(p));
    return ivec4(e.x, e.y - perte, e.z, e.w + perte);
}

// Pinceau : ajoute `quantite` de sable (x) ou d'eau (y) dans le disque.
ivec4 passeDepot(ivec2 p) {
    ivec4 moi = terrain(p);
    ivec2 e = p - centre;
    if (moi.z == MUR || e.x * e.x + e.y * e.y > rayon * rayon) return moi;
    return moi + quantite;
}

// Image : x = matériau visible (0 air, 1 eau, 2 sable, 3 roche), y = nuance de 0 à 255.
ivec4 passeImage(ivec2 p) {
    ivec4 moi = terrain(p);
    if (moi.z == MUR) return ivec4(3, 255, 0, 255);
    if (moi.y >= seuil) return ivec4(1, 255 - min(moi.y >> 5, 160), 0, 255);
    if (moi.x > 0) return ivec4(2, 135 + min(moi.x >> 6, 120), saturationPores(moi.w, moi.x / 4), 255);
    return ivec4(0, 255, 0, 255);
}

)
