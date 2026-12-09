// Noyau du moteur « tuyaux » (voir tuyaux.cpp et noyau.hpp), commun au CPU et au GPU.
// Texture T (terrain) : x = hauteur de sable, y = profondeur d'eau, z = 1 pour un mur, sinon deux fois l'eau liée par les sites faibles ; w = toute l'eau retenue.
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
    int q = min(moi.x >> 2, ecart >> 3);
    // Un paquet humide de huit hauteurs de sable emporte un site fort et
    // un faible. La capacité ne change pas par arrondi pendant le transport.
    return (moi.w != 0 || voisin.w != 0) ? (q / 8) * 8 : q;
}

// Passe 2 : l'eau suit les débits, le sable glisse. Ce qui sort d'une maille
// entre dans sa voisine : rien ne se perd.
// Les pores forts et faibles occupés voyagent sans changer de classe.
// Une même séquence de sites est partitionnée entre les quatre sorties :
// même à saturation, aucun quantum ne sort deux fois et les pores restants
// restent capables de contenir leur eau.
int partSites(int n, int occupes, int capacite) {
    if (n == 0 || occupes == 0) return 0;
    if (occupes == capacite) return n;
    if (n <= 2147483647 / occupes) return n * occupes / capacite;
    // Division longue du produit, seulement pour une colonne très haute.
    int q = 0, r = 0;
    for (int bit = 30; bit >= 0; --bit) {
        q *= 2;
        if (r >= capacite - r) { r -= capacite - r; ++q; } else r += r;
        if (((n >> bit) & 1) != 0) {
            if (r >= capacite - occupes) { r -= capacite - occupes; ++q; }
            else r += occupes;
        }
    }
    return q;
}
ivec2 poresEmportes(ivec4 m, int avant, int volume) {
    if (m.w == 0 || volume == 0) return ivec2(0);
    int debut = avant / 8, fin = debut + volume / 8;
    int faibles = m.z / 2, forts = m.w - faibles;
    int cf = m.x / 8, cl = m.x / 4 - cf;
    return ivec2(partSites(fin, forts, cf) - partSites(debut, forts, cf),
                 partSites(fin, faibles, cl) - partSites(debut, faibles, cl));
}
// Les quatre tuyaux débitent comme auparavant. Les éboulements secs
// conservent leurs quatre sorties simultanées. Un contact humide utilise la
// face appariée du pas, afin de borner son travail sur deux colonnes réelles.
int glisserSec(ivec4 a, ivec4 b) { return a.w == 0 && b.w == 0 ? glisser(a,b) : 0; }
// F.w enregistre 1 + la hauteur minimale du sable qui n'a pas quitté
// la colonne depuis le dernier appui. Un sable entrant simultanément par
// une autre face ne reconstitue pas la couche qui vient d'être érodée.
ivec4 passeDebits(ivec2 p) {
    ivec4 moi = terrain(p);
    ivec4 f = tuyaux(p);
    int assise = f.w;
    if (assise > 0) {
        int reste = moi.x - glisserSec(moi,terrain(p+ivec2(-1,0))) - glisserSec(moi,terrain(p+ivec2(1,0)))
                          - glisserSec(moi,terrain(p+ivec2(0,-1))) - glisserSec(moi,terrain(p+ivec2(0,1)));
        assise = min(assise,reste+1);
    }
    return ivec4(pousser(terrain(p+ivec2(-1,0)),moi,f.x),pousser(terrain(p+ivec2(0,-1)),moi,f.y),0,assise);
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
    int sable = moi.x - glisserSec(moi,tg) - glisserSec(moi,td) - glisserSec(moi,th) - glisserSec(moi,tb)
                       + glisserSec(tg,moi) + glisserSec(td,moi) + glisserSec(th,moi) + glisserSec(tb,moi);
    return ivec4(sable, eau, moi.z, moi.w);
}

ReservePore reserveColonne(ivec4 t) {
    if (t.z == MUR) return reservePore(0,0,0,0,0,1,0);
    // Demi-unités de hauteur : centre du solide h_s/2, fond du
    // liquide h_s. Les positions x,y sur la carte ne sont pas des altitudes.
    return reservePore(t.y, t.w, t.x / 4, 2 * t.x, t.x, 1, 0);
}
struct GlissementPore {
    ivec4 source, cible;
    int variationEau, travailSolide;
};
GlissementPore glissementPore(ivec4 a, ivec4 b) {
    GlissementPore r; r.source=a; r.cible=b; r.variationEau=0; r.travailSolide=0;
    if ((a.w == 0 && b.w == 0) || a.x <= b.x) return r;
    // La tête de liquide intervient par sa différence. La borne garantit
    // les produits entiers même sous deux lacs hauts presque au même niveau.
    int ecartLiquide = b.y - a.y;
    int amplitude = max(max(1,a.x),max(ecartLiquide,-ecartLiquide));
    int q = min(glisser(a,b), min(1024, (2147483647 / amplitude) / 8)) / 8 * 8;
    for (; q >= 8; q = (q / 16) * 8) {
        ivec2 pores = poresEmportes(a,0,q);
        int eau = pores.x + pores.y;
        // P_liee = R H, en demi-unités de hauteur. L'eau déjà dans les
        // colonnes change aussi d'altitude lorsque le lit change d'épaisseur.
        // Les tranches libres gardent leur épaisseur pendant le glissement.
        // Leur base descend de q à la source, et monte d'autant à l'arrivée.
        int dp = q * ((b.w + eau) - (a.w - eau)) + eau * (b.x - a.x)
               + 2 * q * ecartLiquide;
        // Le poids sec est 2,5 fois celui de l'eau. La baisse effective de
        // 2,5 (Ha² + Hb²) peut lever la part liée ; son surplus appartient
        // à l'éboulement sec et ne chauffe pas le bilan du mouillage.
        int disponible = 5 * q * (a.x - b.x - q);
        if (dp > disponible) continue;
        r.source = ivec4(a.x-q,a.y,a.z-2*pores.y,a.w-eau);
        r.cible = ivec4(b.x+q,b.y,b.z+2*pores.y,b.w+eau);
        r.variationEau = dp; r.travailSolide = max(0,dp);
        break;
    }
    return r;
}
MouillagePore effetPores(ivec2 p) {
    ivec4 m = terrain(p);
    if (m.z == MUR) return mouillagePore(m, ivec4(0));
    ivec2 q = voisinePores(p, phasePores);
    ivec4 v = terrain(q);
    if ((m.x < 4 && v.x < 4) || (m.y == 0 && v.y == 0 && m.w == 0 && v.w == 0))
        return mouillagePore(m, ivec4(0));
    bool recoitSable = m.x < v.x;
    GlissementPore glisse = recoitSable ? glissementPore(v,m) : glissementPore(m,v);
    m = recoitSable ? glisse.cible : glisse.source;
    v = recoitSable ? glisse.source : glisse.cible;
    MouillagePore r = echangePores(reserveColonne(m), reserveColonne(v),32);
    if (recoitSable) {
        // Les deux couches d'eau (liée et surnageante) sont entraînées par
        // le lit. Le travail de portage du sable est compté explicitement.
        int dp = glisse.variationEau;
        r.transport = ivec4(dp,0,glisse.travailSolide-dp,glisse.travailSolide);
    }
    // Avant l'échange, un site faible peut céder son eau à un site fort
    // laissé vacant par le mélange des sables. La relaxation libère de la
    // chaleur à altitude et masse constantes.
    int relaxes = m.z / 2 - max(0, m.w - m.x / 8);
    int liberee = relaxes * (LIAISON_FORTE - LIAISON_FAIBLE);
    r.energie = r.energie + ivec4(0, 0, -liberee, liberee);
    int faibles = max(0, r.matiere.y - m.x / 8);
    r.matiere = ivec4(m.x, r.matiere.x, 2 * faibles, r.matiere.y);
    return r;
}
ivec4 passePores(ivec2 p) { return effetPores(p).matiere; }
ivec4 energieVol(ivec2 p) { return effetPores(p).transport; }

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
    int assise = f.w > 0 ? min(f.w, texelFetch(N,p,0).x + 1) : 0;
    return ivec4(fx, fy, f.z, assise);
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
