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

// Sable : même règle que le moteur « grille » (vol, chute, glissement). L'eau
// est faite de particules : elles sont chassées du pixel où un grain arrive.
ivec4 passeSable(ivec2 p) {
    ivec4 moi = solideEn(p);
    ivec2 b = p - ivec2((p.x - phase) & 1, (p.y - phase) & 1);
    if (b.x < 0 || b.y < 0 || b.x + 1 >= taille.x || b.y + 1 >= taille.y) return moi;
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
            if (hg == SABLE && bg != 0 && hd == 0 && bd == 0) { oHG = 3; oBD = 0; }
            else if (hd == SABLE && bd != 0 && hg == 0 && bg == 0) { oHD = 2; oBG = 1; }
        }
    }
    int place = (p.x - b.x) + 2 * (p.y - b.y);
    int origine = place == 0 ? oHG : (place == 1 ? oHD : (place == 2 ? oBG : oBD));
    return ivec4(origine == 0 ? hg : (origine == 1 ? hd : (origine == 2 ? bg : bd)), 0, 0, 0);
}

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
    int m = solideEn(p).x;
    if (m != 0) return ivec4(m, 0, 0, 255);
    ivec2 c = ivec2(p.x / echelle, p.y / echelle);
    if (vue(p, c)) return ivec4(1, 0, 0, 255);
    int autour = (vue(p, c + ivec2(-1, 0)) ? 1 : 0) + (vue(p, c + ivec2(1, 0)) ? 1 : 0)
               + (vue(p, c + ivec2(0, -1)) ? 1 : 0) + (vue(p, c + ivec2(0, 1)) ? 1 : 0);
    return ivec4(autour >= 3 ? 1 : 0, 0, 0, 255);
}

)
