// Face disjointe d'une passe capillaire. Les quatre phases visitent chaque
// face horizontale et verticale : une réserve ne peut être débitée deux fois.
SBX_NOYAU(
ivec2 voisinePores(ivec2 p, int phasePores) {
    bool vertical = (phasePores & 1) != 0;
    int position = vertical ? p.y : p.x;
    int sens = ((position + (phasePores >> 1)) & 1) == 0 ? 1 : -1;
    return p + (vertical ? ivec2(0, sens) : ivec2(sens, 0));
}

int saturationPores(int retenue, int capacite) {
    if (capacite <= 0) return 0;
    // Le champ de hauteur peut dépasser la plage d'un produit par 255.
    int unite = 1 + capacite / 8388608;
    return min(255, ((retenue / unite) * 255) / max(1, capacite / unite));
}

// Eau retenue qui passe du sable le plus saturé au moins saturé.
// Les deux extrémités évaluent exactement le même transfert entier.
int capillarite(int source, int cs, int cible, int cc, int debit) {
    if (cs == 0 || cc == 0) return 0;
    int gradient = saturationPores(source, cs) - saturationPores(cible, cc);
    if (gradient <= 0) return 0;
    int petite = min(cs, cc);
    int q = (petite / 512) * gradient + ((petite % 512) * gradient) / 512;
    return min(min(source, cc - cible), min(q, debit));
}

// Une unité d'eau est à l'équilibre dans deux familles de pores. Le premier
// demi-volume libère plus d'énergie de surface que le second. L'énergie est
// mesurée en m·g fois l'unité de hauteur du moteur.
const int LIAISON_FORTE = 1024;
const int LIAISON_FAIBLE = 128;
struct ReservePore {
    int libre, liee, capacite;
    int baseLiquide, centreSable, colonne, cinetique, cinetiqueLiee;
};
ReservePore reservePore(int libre, int liee, int capacite, int baseLiquide, int centreSable, int colonne, int cinetique) {
    ReservePore r;
    r.libre = libre; r.liee = liee; r.capacite = capacite;
    r.baseLiquide = baseLiquide; r.centreSable = centreSable; r.colonne = colonne; r.cinetique = cinetique; r.cinetiqueLiee = 0;
    return r;
}
int liaisonAjoutee(int avant, int capacite, int q) {
    int forte = min(q, max(0, capacite / 2 - avant));
    return forte * LIAISON_FORTE + (q - forte) * LIAISON_FAIBLE;
}
struct VersementPore { int q; ivec4 energie; };
VersementPore versementPore(ReservePore source, ReservePore cible, bool liee, int demande) {
    VersementPore t;
    t.q = 0; t.energie = ivec4(0);
    int haut = min(demande, min(liee ? source.liee : source.libre, cible.capacite - cible.liee));
    if (haut <= 0) return t;
    // Un prélèvement réunit jusqu'à trois transactions par colonne ; ses
    // contributions sont ajoutées au travail du glissement. Fractionner les
    // grands transferts en hauteur avant tout produit conserve ces sommes
    // signées sur 32 bits sans réduire le débit aux hauteurs ordinaires.
    int altitude0 = liee ? source.centreSable : source.baseLiquide + source.colonne * (2 * source.libre);
    int ecart0 = cible.centreSable - altitude0;
    int deltaCin = cible.cinetiqueLiee - (liee ? source.cinetiqueLiee : source.cinetique);
    int ecartMax = max(max(ecart0,-ecart0),max(max(deltaCin,-deltaCin),LIAISON_FORTE));
    haut = min(haut, (2147483647 / 8) / (ecartMax + haut));
    // Le travail moyen croît avec le volume : une recherche décroissante
    // n'est nécessaire que si le transfert proposé dépasse sa réserve.
    for (int q = haut; q > 0; --q) {
        // En plan, baseLiquide = 2 h_s. Retirer q au sommet d'une couche
        // change son premier moment de q (2 h_s + 2 h_e - q), exactement.
        int altitude = liee ? source.centreSable : source.baseLiquide + source.colonne * (2 * source.libre - q);
        int potentiel = q * (cible.centreSable - altitude);
        int cinetique = q * deltaCin;
        int surface = (liee ? liaisonAjoutee(source.liee - q, source.capacite, q) : 0)
                    - liaisonAjoutee(cible.liee, cible.capacite, q);
        int chaleur = -potentiel - cinetique - surface;
        if (chaleur >= 0) { t.q = q; t.energie = ivec4(potentiel, cinetique, surface, chaleur); break; }
    }
    return t;
}
struct MouillagePore { ivec4 matiere; ivec4 energie; ivec4 transport; };
MouillagePore mouillagePore(ivec4 matiere, ivec4 energie) {
    MouillagePore r; r.matiere = matiere; r.energie = energie; r.transport = ivec4(0); return r;
}
// Une seule extrémité inscrit l'énergie de chaque transfert : le receveur.
MouillagePore echangePores(ReservePore a, ReservePore b, int debit) {
    VersementPore ici = versementPore(a, a, false, debit);
    VersementPore la = versementPore(b, b, false, debit);
    a.libre -= ici.q; a.liee += ici.q; b.libre -= la.q; b.liee += la.q;
    VersementPore entre = versementPore(b, a, true, capillarite(b.liee, b.capacite, a.liee, a.capacite, debit));
    VersementPore sort = versementPore(a, b, true, capillarite(a.liee, a.capacite, b.liee, b.capacite, debit));
    a.liee += entre.q - sort.q; b.liee += sort.q - entre.q;
    VersementPore recu = versementPore(b, a, false, debit);
    VersementPore cede = versementPore(a, b, false, debit);
    return mouillagePore(ivec4(a.libre - cede.q, a.liee + recu.q, 0, 0), ici.energie + entre.energie + recu.energie);
}
)
