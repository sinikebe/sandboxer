// Mise à niveau « locale » du moteur Margolus (issue #65), commune au CPU et au
// GPU (voir margolus.cpp et noyau.hpp). Chaque maille ne lit que ses voisines :
// aucune nappe n'est parcourue, la carte graphique n'a rien à renvoyer au CPU.
//
// Texture A (une maille par pixel de la grille, bord compris) :
//   x  ligne + 1 du creux le plus bas connu de la nappe (0 : inconnu). Un creux
//      est une maille d'air posée sur une maille d'eau ;
//   y  nombre de sauts d'eau en eau qu'a faits cette nouvelle depuis le creux ;
//   z  son âge : nombre de pas depuis qu'une maille a vu le creux de ses yeux ;
//   w  jeton : ligne d'origine + 1 d'un pixel d'eau en transit (0 : aucun) ;
//      négatif quand le jeton monte vers la surface (voir choix).
//
// Principe : le creux le plus bas se fait connaître de proche en proche dans la
// nappe (un saut par pas) ; une nouvelle qui n'est plus rafraîchie vieillit et
// s'efface au-delà de `portee` pas. Une maille de surface qui connaît un creux
// plus bas qu'elle retire son pixel d'eau et le confie, sous forme de jeton
// invisible, à la maille du dessous ; elle le fait d'autant plus souvent que le
// creux est bas et la nouvelle fraîche (débit proportionnel à la dénivelée et
// inverse de la distance, comme dans un tuyau). Le jeton suit les nouvelles les
// plus fraîches de saut en saut jusqu'au creux, où il redevient un pixel
// d'eau. L'eau visible plus les jetons ne changent jamais ; un pixel n'est
// jamais reposé plus haut que son origine, sauf si la nappe n'a plus de creux
// plus bas (il va alors au plus bas qu'elle connaisse).
//
// Pas pairs : événements (retrait, dépôt). Pas impairs : déplacement des jetons
// dans des blocs 2 × 2 dont le décalage alterne.
SBX_NOYAU(

const int VIDE = 0;
const int EAU_L = 1;

uint hacher(uint x) {
    x ^= x >> 16; x *= 0x7feb352du;
    x ^= x >> 15; x *= ~0x7b935974u;
    x ^= x >> 16;
    return x;
}
uint alea(ivec2 p) { return hacher(uint(p.y * taille.x + p.x) ^ sel); }

bool dedans(ivec2 p) { return p.x >= 1 && p.y >= 1 && p.x < taille.x - 1 && p.y < taille.y - 1; }
ivec4 aux(ivec2 p) { return texelFetch(A, p, 0); }
int origine(int w) { return w < 0 ? -w : w; }

// ---- champ du creux le plus bas ----
// Une nouvelle (x, y, z) vaut d'abord par la ligne de son creux, puis par sa
// note : ses sauts, plus la moitié de son retard (âge au-delà des sauts). Une
// nouvelle fraîche l'emporte ainsi vite sur une plus courte qui n'est plus
// rafraîchie (creux comblé), sans que la note ne dépende du rythme auquel le
// creux se montre (un pixel qui passe dessus le cache un pas sur deux).
int note(ivec4 v) { return v.y + (v.z - v.y) / 2; }
ivec4 mieux(ivec4 a, ivec4 b) {
    if (b.x > a.x || (b.x == a.x && b.x != 0 && (note(b) < note(a) || (note(b) == note(a) && b.z < a.z)))) return b;
    return a;
}
ivec4 parVoisine(ivec4 c, ivec2 q) {
    if (materiau(q) != EAU_L) return c;
    ivec4 v = aux(q);
    if (v.x == 0) return c;
    return mieux(c, ivec4(v.x, v.y + 1, v.z + 1, 0));
}
// Nouvelle valeur du champ en p : la meilleure nouvelle parmi ce que la maille
// voit elle-même (un creux au-dessus d'elle), ce que disent ses voisines d'eau
// (un saut et un pas de plus) et ce qu'elle savait déjà (un pas de plus).
ivec4 champ(ivec2 p, ivec4 moi) {
    if (materiau(p) != EAU_L) return ivec4(0);
    ivec4 c = ivec4(0);
    if (materiau(p + ivec2(0, -1)) == VIDE) c = ivec4(p.y, 0, 0, 0);
    c = parVoisine(c, p + ivec2(-1, 0));
    c = parVoisine(c, p + ivec2(1, 0));
    c = parVoisine(c, p + ivec2(0, -1));
    c = parVoisine(c, p + ivec2(0, 1));
    if (moi.x != 0) c = mieux(c, ivec4(moi.x, moi.y, moi.z + 1, 0));
    if (c.z > portee) c = ivec4(0);
    return ivec4(c.x, c.y, c.z, 0);
}

// ---- événements (pas pairs) ----
// La maille de surface c retire son pixel : elle connaît un creux plus bas
// qu'elle, et la maille du dessous peut porter le jeton. Plus le creux est bas,
// plus le retrait est probable.
bool emet(ivec2 c) {
    if (materiau(c) != EAU_L) return false;
    ivec4 a = aux(c);
    if (a.w != 0 || a.x <= c.y + 1) return false;
    ivec2 h = c + ivec2(0, -1);
    ivec2 b = c + ivec2(0, 1);
    if (materiau(h) != VIDE || aux(h).w != 0) return false;
    if (materiau(b) != EAU_L || aux(b).w != 0) return false;
    // Pas de retrait quand la file des jetons remonte jusque sous la surface.
    if (aux(b + ivec2(-1, 0)).w != 0 || aux(b + ivec2(1, 0)).w != 0) return false;
    if (aux(b + ivec2(0, 1)).w != 0) return false;
    int ecart = a.x - 1 - c.y;
    return int(alea(c) & 255u) < (debit * ecart * 256) / (a.z + 32);
}
// La maille d'eau q pose son jeton dans l'air au-dessus d'elle : ce creux n'est
// pas plus haut que l'origine du pixel, ou bien c'est le plus bas que la nappe
// connaisse (tirage à 1/8 : le champ peut n'être que provisoirement vide).
bool depose(ivec2 q) {
    ivec4 a = aux(q);
    if (a.w == 0 || materiau(q) != EAU_L) return false;
    ivec2 h = q + ivec2(0, -1);
    if (materiau(h) != VIDE || aux(h).w != 0) return false;
    if (q.y >= origine(a.w)) return true;
    return a.x != 0 && a.z == 0 && (alea(q) & 7u) == 0u;
}
int jetonEvenement(ivec2 p, ivec4 moi) {
    int m = materiau(p);
    if (moi.w != 0) {
        if (m == VIDE) return 0;
        if (m == EAU_L && depose(p)) return 0;
        return moi.w;
    }
    if (m == EAU_L && emet(p + ivec2(0, -1))) return p.y;
    return 0;
}
// Nouveau matériau de p après les événements du pas, ou -1 s'il ne change pas.
int evenementGrille(ivec2 p) {
    if (!dedans(p)) return -1;
    int m = materiau(p);
    if (m == VIDE) {
        if (aux(p).w != 0) return EAU_L;
        if (depose(p + ivec2(0, 1))) return EAU_L;
        return -1;
    }
    if (m == EAU_L && emet(p)) return VIDE;
    return -1;
}

// ---- déplacement des jetons (pas impairs) ----
// Cases d'un bloc : 0 1 / 2 3. Voisine horizontale de i : i ^ 1 ; verticale : i ^ 2.
ivec2 caseBloc(ivec2 b, int i) { return b + ivec2(i & 1, i >> 1); }
bool meilleur(ivec4 t, ivec4 d) {
    return d.x != 0 && t.x != 0 && (t.x > d.x || (t.x == d.x && note(t) < note(d)));
}
const int BARRE = -2;
// Case où le jeton de la case i veut aller ; -1 s'il reste ; BARRE s'il reste
// parce que d'autres jetons occupent les voisines où il irait.
//   - Dans l'eau, il va vers une voisine sans jeton dont le champ est
//     strictement meilleur (la verticale ou l'horizontale d'abord, au hasard).
//   - Jeton « montant » (w négatif) : il ne suit plus le champ, il monte tout
//     droit dans l'eau jusqu'à la surface, où il sera déposé.
//   - Enseveli (sable tombé dessus), il gagne l'eau ou l'air voisin, sinon il
//     remonte.
int choix(ivec2 b, int i) {
    ivec2 pi = caseBloc(b, i);
    ivec4 a = aux(pi);
    if (a.w == 0) return -1;
    int m = materiau(pi);
    if (m == VIDE) return -1;
    if (m == EAU_L && a.w < 0) {
        if (i < 2) return -1;
        ivec2 ph = caseBloc(b, i ^ 2);
        if (materiau(ph) == EAU_L && aux(ph).w == 0) return i ^ 2;
        return -1;
    }
    bool barre = false;
    int premier = int(alea(pi) & 1u);
    for (int k = 0; k < 2; ++k) {
        int t = k == premier ? (i ^ 2) : (i ^ 1);
        ivec2 pt = caseBloc(b, t);
        ivec4 at = aux(pt);
        int mt = materiau(pt);
        if (m == EAU_L) {
            if (mt == EAU_L && meilleur(at, a)) {
                if (at.w == 0) return t;
                barre = true;
            }
        } else if (at.w == 0 && (mt == EAU_L || mt == VIDE)) return t;
    }
    if (m != EAU_L) {
        if (i >= 2 && aux(caseBloc(b, i ^ 2)).w == 0) return i ^ 2;
        return -1;
    }
    if (!barre) return -1;
    if (note(a) < sortie) return BARRE;
    // File barrée loin du creux : le jeton se décale vers une voisine libre à
    // peine moins bonne, et la file s'élargit au lieu de s'allonger.
    for (int k = 0; k < 2; ++k) {
        int t = k == premier ? (i ^ 2) : (i ^ 1);
        ivec2 pt = caseBloc(b, t);
        ivec4 at = aux(pt);
        if (at.w == 0 && materiau(pt) == EAU_L && at.x == a.x && note(at) <= note(a) + 1) return t;
    }
    return -1;
}
// Case dont le jeton entre dans la case t (la voisine verticale passe d'abord), ou -1.
int gagnant(ivec2 b, int t) {
    if (choix(b, t ^ 2) == t) return t ^ 2;
    if (choix(b, t ^ 1) == t) return t ^ 1;
    return -1;
}
// Jeton qui reste en p : il devient montant si la file est barrée, et cesse de
// l'être s'il ne peut plus monter ni être déposé là où il est (plafond, ou
// surface plus haute que son origine).
int jetonImmobile(ivec2 p, int w, bool barre) {
    int m = materiau(p);
    if (m != EAU_L) return origine(w);
    if (w > 0) return barre ? -w : w;
    int mh = materiau(p + ivec2(0, -1));
    if (mh == EAU_L) return w;
    if (mh == VIDE && p.y >= -w) return w;
    return -w;
}
int jetonDeplacement(ivec2 p, ivec4 moi) {
    ivec2 b = p - ivec2((p.x - decalage) & 1, (p.y - decalage) & 1);
    if (b.x < 1 || b.y < 1 || b.x + 2 >= taille.x || b.y + 2 >= taille.y) return moi.w;
    int i = (p.x - b.x) + 2 * (p.y - b.y);
    if (moi.w != 0) {
        int t = choix(b, i);
        if (t >= 0 && gagnant(b, t) == i) return 0;
        return jetonImmobile(p, moi.w, t == BARRE);
    }
    int g = gagnant(b, i);
    if (g < 0) return 0;
    return aux(caseBloc(b, g)).w;
}

ivec4 passeAux(ivec2 p) {
    if (!dedans(p)) return ivec4(0);
    ivec4 moi = aux(p);
    ivec4 c = champ(p, moi);
    int j = mode == 0 ? jetonEvenement(p, moi) : jetonDeplacement(p, moi);
    return ivec4(c.x, c.y, c.z, j);
}

)
