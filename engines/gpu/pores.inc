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

// x = liquide libre, y = retenu. Un bassin peut alimenter les pores dans
// sa propre maille et sur la face qui le sépare d'un grain voisin.
ivec2 echangePores(int libre, int retenue, int capacite, int autreLibre, int autreRetenue, int autreCapacite, int debit) {
    int local = min(debit, min(libre, capacite - retenue));
    int autreLocal = min(debit, min(autreLibre, autreCapacite - autreRetenue));
    libre -= local; retenue += local;
    autreLibre -= autreLocal; autreRetenue += autreLocal;
    int migration = capillarite(autreRetenue, autreCapacite, retenue, capacite, debit)
                  - capillarite(retenue, capacite, autreRetenue, autreCapacite, debit);
    retenue += migration;
    autreRetenue -= migration;
    int recu = min(debit, min(autreLibre, capacite - retenue));
    int cede = min(debit, min(libre, autreCapacite - autreRetenue));
    return ivec2(libre - cede, retenue + recu);
}
)
