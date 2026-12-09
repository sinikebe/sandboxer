// Passes entières du moteur « pbf » : sable par blocs de Margolus, pinceau, image.
// Mêmes textures que pbf.inc.
SBX_NOYAU(

const int SABLE = 2;

ivec4 solideEn(ivec2 c) {
    if (c.x < 0 || c.y < 0 || c.x >= taille.x || c.y >= taille.y) return ivec4(3, 0, 0, 0);
    return texelFetch(S, c, 0);
}
// Vrai si une particule d'eau se trouve dans le pixel.
bool mouille(ivec2 c) {
    if (c.x < 0 || c.y < 0 || c.x >= taille.x || c.y >= taille.y) return false;
    return texelFetch(G, ivec2(c.x / echelle, c.y / echelle), 0).x > 0;
}
uint hacher(uint x) {
    x ^= x >> 16; x *= 0x7feb352du;
    x ^= x >> 15; x *= ~0x7b935974u;
    x ^= x >> 16;
    return x;
}

// Une particule pleine pèse 256 * echelle² unités ; un pixel de sable
// retient au plus 64 unités. Le sens testé tourne d'un pas sur l'autre.
ivec2 directionMouillage() {
    if (phasePores == 0) return ivec2(0, 1);
    if (phasePores == 1) return ivec2(1, 0);
    if (phasePores == 2) return ivec2(0, -1);
    return ivec2(-1, 0);
}

ivec2 positionPixel(ivec4 x) {
    return ivec2(min(taille.x - 1, (x.x * echelle) >> 16),
                 min(taille.y - 1, (x.y * echelle) >> 16));
}

int sourcePore(ivec2 p) {
    ivec2 direction = directionMouillage();
    ivec2 q = p;
    for (int k = 0; k <= 1 + echelle / 2; k++) {
        if (k > 0 && solideEn(q).x != 0) break;
        ivec4 occ = texelFetch(G, ivec2(q.x / echelle, q.y / echelle), 0);
        for (int j = 0; j < 2; j++) {
            int id = j == 0 ? occ.x : occ.y;
            if (id <= 0) continue;
            ivec2 a = ivec2((id - 1) % rangee, (id - 1) / rangee);
            ivec4 x = texelFetch(X, a, 0);
            if (x.x < 0 || texelFetch(W, a, 0).x == 0) continue;
            ivec2 c = positionPixel(x);
            if (c.x == q.x && c.y == q.y) return id;
        }
        q = q - direction;
    }
    return 0;
}

// Le grain garde l'identifiant de la particule débitrice et son versement
// dans z,w le temps de la seconde passe. Une particule rencontre un seul
// premier grain sur ce rayon, même quand plusieurs particules se superposent.
ReservePore reserveGrain(ivec2 p, ivec4 s) {
    // Le centre d'un pixel se trouve un demi-pixel sous son bord supérieur.
    ReservePore r = reservePore(0, s.y, s.x == SABLE ? 64 : 0, 0, -256 * p.y - 128, 0, 0);
    r.cinetiqueLiee = 256 * (s.w >> 7);
    return r;
}
MouillagePore effetPores(ivec2 p) {
    ivec4 s = solideEn(p);
    if (s.x != SABLE) return mouillagePore(ivec4(s.x, 0, 0, 0), ivec4(0));
    ivec2 voisin = voisinePores(p, phasePores);
    ReservePore a = reserveGrain(p, s), b = reserveGrain(voisin, solideEn(voisin));
    VersementPore entre = versementPore(b, a, true, capillarite(b.liee, b.capacite, a.liee, a.capacite, 8));
    VersementPore sort = versementPore(a, b, true, capillarite(a.liee, a.capacite, b.liee, b.capacite, 8));
    a.liee += entre.q - sort.q;
    int id = a.liee < a.capacite ? sourcePore(p) : 0;
    if (id == 0) return mouillagePore(ivec4(s.x, a.liee, 0, a.liee>0 ? (s.w & ~15) : (s.w & 112)), entre.energie);
    ivec2 adresse = ivec2((id - 1) % rangee, (id - 1) / rangee);
    ivec4 x = texelFetch(X, adresse, 0);
    int vx = (x.z / 64) * echelle, vy = (x.w / 64) * echelle;
    // Unités d'énergie m·g/256 pixel. La gravité appliquée à X est
    // 1311/echelle en unités de particule 16.16 par pas carré.
    int cin = (vx * vx + vy * vy) / max(1, (1311 / echelle) * echelle / 8);
    ReservePore particule = reservePore(texelFetch(W, adresse, 0).x, 0, 0,
                                         -(x.y * echelle / 256), 0, 0, cin);
    VersementPore recu = versementPore(particule, a, false, 8);
    int retenue = a.liee + recu.q;
    int memoire = retenue > 0 ? (s.w & ~15) : (s.w & 112);
    return mouillagePore(ivec4(s.x, retenue, id, memoire + recu.q), entre.energie + recu.energie);
}
ivec4 passePores(ivec2 p) { return effetPores(p).matiere; }
ivec4 energieAuPixel(ivec2 p) { return effetPores(p).energie; }

ivec4 passePoids(ivec2 a) {
    int poids = texelFetch(W, a, 0).x;
    if (poids == 0) return ivec4(0);
    ivec4 x = texelFetch(X, a, 0);
    ivec2 q = positionPixel(x);
    ivec2 direction = directionMouillage();
    int id = a.y * rangee + a.x + 1;
    for (int k = 0; k <= 1 + echelle / 2; k++) {
        ivec4 s = solideEn(q);
        if (s.x != 0) {
            if (s.z == id && s.x == SABLE) poids -= s.w & 15;
            break;
        }
        q = q + direction;
    }
    return ivec4(poids, 0, 0, 0);
}

// Sable : même règle que le moteur « grille » (vol, chute, glissement). L'eau
// est faite de particules : elles sont chassées du pixel où un grain arrive.
ivec2 origineSable(ivec2 p) {
    ivec2 b = p - ivec2((p.x - phase) & 1, (p.y - phase) & 1);
    if (b.x < 0 || b.y < 0 || b.x + 1 >= taille.x || b.y + 1 >= taille.y) return p;
    int hg = solideEn(b).x;
    int hd = solideEn(b + ivec2(1, 0)).x;
    int bg = solideEn(b + ivec2(0, 1)).x;
    int bd = solideEn(b + ivec2(1, 1)).x;
    uint alea = hacher(uint(b.y * taille.x + b.x) ^ sel);
    int oHG = 0;
    int oHD = 1;
    int oBG = 2;
    int oBD = 3;
    int libres = (hg == 0 ? 1 : 0) + (hd == 0 ? 1 : 0) + (bg == 0 ? 1 : 0) + (bd == 0 ? 1 : 0);
    int vol = int(alea & 3u);
    if (libres == 3 && hg == SABLE && vol < (mouille(b + ivec2(1, 1)) ? 3 : 1)) { oHG = 3; oBD = 0; }
    else if (libres == 3 && hd == SABLE && vol < (mouille(b + ivec2(0, 1)) ? 3 : 1)) { oHD = 2; oBG = 1; }
    else {
        bool chuteG = hg == SABLE && bg == 0;
        bool chuteD = hd == SABLE && bd == 0;
        if (chuteG) { oHG = 2; oBG = 0; }
        if (chuteD) { oHD = 3; oBD = 1; }
        if (!chuteG && !chuteD) {
            if (hg == SABLE && bg != 0 && hd == 0 && bd == 0 && int(alea & 255u) >= min(248, solideEn(b).y * 3 + ((solideEn(b).w >> 4) & 7) * 24)) { oHG = 3; oBD = 0; }
            else if (hd == SABLE && bd != 0 && hg == 0 && bg == 0 && int(alea & 255u) >= min(248, solideEn(b + ivec2(1, 0)).y * 3 + ((solideEn(b + ivec2(1, 0)).w >> 4) & 7) * 24)) { oHD = 2; oBG = 1; }
        }
    }
    int place = (p.x - b.x) + 2 * (p.y - b.y);
    int origine = place == 0 ? oHG : (place == 1 ? oHD : (place == 2 ? oBG : oBD));
    return b + ivec2(origine & 1, origine >> 1);
}
ivec4 passeSable(ivec2 p) {
    ivec2 origine = origineSable(p);
    ivec4 grain = solideEn(origine);
    if (p.y > origine.y && grain.x == SABLE && grain.y > 0) grain.w = -(grain.w + 128) - 1;
    return grain;
}

// K spécifique de l'eau portée = m·g fois le nombre de lignes réellement
// descendues depuis le repos. Une file de grains qui tombe ensemble ne
// dissipe rien avant d'être portée par de la roche, un corps ou le fond.
MouillagePore effetVol(ivec2 p) {
    ivec4 s = solideEn(p);
    if (s.x != SABLE || s.y == 0) return mouillagePore(s, ivec4(0));
    bool descendu = s.w < 0;
    int memoire = descendu ? -(s.w + 1) : s.w;
    int hauteur = memoire >> 7;
    if (hauteur == 0) return mouillagePore(s, ivec4(0));
    int y = p.y + 1;
    while (y < taille.y && solideEn(ivec2(p.x,y)).x == SABLE) ++y;
    bool pose = y == taille.y || solideEn(ivec2(p.x,y)).x != 0;
    int chute = descendu ? s.y : 0;
    int choc = pose ? s.y * hauteur : 0;
    s.w = pose ? (memoire & 127) : memoire;
    return mouillagePore(s, ivec4(-chute,chute-choc,choc,0));
}
ivec4 passeVol(ivec2 p) { return effetVol(p).matiere; }
ivec4 energieVol(ivec2 p) { return effetVol(p).energie; }

ivec4 passeDepot(ivec2 p) {
    ivec4 moi = solideEn(p);
    ivec2 e = p - centre;
    if (moi.x != 0 || e.x * e.x + e.y * e.y > rayon * rayon || mouille(p)) return moi;
    return ivec4(SABLE, 0, 0, 0);
}

// Paroi pour l'eau (comme dans pbf.inc) : roche, corps, ou sable posé.
bool paroi(ivec2 c) {
    int m = solideEn(c).x;
    if (m != SABLE) return m != 0;
    return solideEn(c + ivec2(0, 1)).x != 0;
}
// Grille de recherche avant le rangement des particules : -1 dans les cases
// de paroi (pixel central solide), 0 ailleurs.
ivec4 passeVide(ivec2 p) {
    int v = paroi(ivec2(p.x * echelle + echelle / 2, p.y * echelle + echelle / 2)) ? -1 : 0;
    return ivec4(v, v, 0, 0);
}
// Vrai si la case `c` contient une particule que le pixel `p` peut « voir » :
// aucune paroi entre eux (trajet horizontal puis vertical). Sans ce contrôle,
// une grosse particule posée sur une cloison mince paraîtrait la traverser.
bool vue(ivec2 p, ivec2 c) {
    if (c.x < 0 || c.y < 0 || c.x >= cases.x || c.y >= cases.y) return false;
    int j = texelFetch(G, c, 0).x;
    if (j <= 0) return false;
    ivec4 o = texelFetch(X, ivec2((j - 1) % rangee, (j - 1) / rangee), 0);
    ivec2 but = ivec2((o.x * echelle) >> 16, (o.y * echelle) >> 16);
    if (absorption != 0) {
        int poids = texelFetch(W, ivec2((j - 1) % rangee, (j - 1) / rangee), 0).x;
        ivec2 ecart = p - but;
        if (poids < 256 * echelle * echelle && 256 * (ecart.x * ecart.x + ecart.y * ecart.y) > poids) return false;
    }
    ivec2 q = p;
    for (int k = 0; k < 2 * echelle; k++) {
        if (q.x == but.x) break;
        q.x += q.x < but.x ? 1 : -1;
        if (paroi(q)) return false;
    }
    for (int k = 0; k < 2 * echelle; k++) {
        if (q.y == but.y) break;
        q.y += q.y < but.y ? 1 : -1;
        if (paroi(q)) return false;
    }
    return true;
}

// Image : un pixel montre de l'eau s'il voit une particule dans sa case, ou
// dans au moins trois des quatre cases voisines (les particules ne sont pas
// rangées en quadrillage : sans cela l'eau paraîtrait trouée).
ivec4 passeImage(ivec2 p) {
    ivec4 sol = solideEn(p);
    if (sol.x != 0) return ivec4(sol.x, saturationPores(sol.y, 64), 0, 255);
    ivec2 c = ivec2(p.x / echelle, p.y / echelle);
    if (vue(p, c)) return ivec4(1, 0, 0, 255);
    int autour = (vue(p, c + ivec2(-1, 0)) ? 1 : 0) + (vue(p, c + ivec2(1, 0)) ? 1 : 0)
               + (vue(p, c + ivec2(0, -1)) ? 1 : 0) + (vue(p, c + ivec2(0, 1)) ? 1 : 0);
    return ivec4(autour >= 3 ? 1 : 0, 0, 0, 255);
}

)
