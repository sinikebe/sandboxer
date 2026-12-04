// Noyau du moteur « pbf » (voir pbf.cpp et noyau.hpp), commun au CPU et au GPU.
// Texture X (particules, flottants) : x, y = position ; z, w = vitesse par pas. x < 0 : place libre.
// L'unité de longueur est la taille d'une particule (`echelle` pixels).
// Texture Q (particules, flottants) : x, y = position en cours de correction ; z = lambda.
// Textures GA et GB (grille de recherche, entiers, une case par unité) : numéro + 1 de deux particules de la case
// (la plus grande et la plus petite ; le même numéro s'il n'y en a qu'une), ou 0.
// Texture S (solides, entiers, une maille par pixel) : x = 0 rien, 2 sable, 3 roche.
SBX_NOYAU(

const float PORTEE = 2.0f;           // rayon du noyau, en pixels (espacement au repos : 1)
const float PORTEE2 = 4.0f;
const float POLY6 = 0.0049736f;      // 4 / (pi h^8)
const float POINTE = -0.2984155f;    // -30 / (pi h^5)
const float AU_CENTRE = 0.3183099f;  // noyau à distance nulle
const float PROCHE = 0.2622803f;     // noyau à un demi-pixel
const float REPOS = 1.0f;            // densité au repos
const float VMAX = 0.8f;             // pixels par pas
const int SABLE = 2;

ivec2 adresse(int i) { return ivec2(i % rangee, i / rangee); }
// Paroi pour l'eau : la roche, et le sable posé (sur du sable, de la roche ou
// le fond). Un grain qui tombe traverse l'eau sans la soulever.
bool solide(ivec2 c) {
    if (c.x < 0 || c.y < 0 || c.x >= taille.x || c.y >= taille.y) return true;
    int m = texelFetch(S, c, 0).x;
    if (m != SABLE) return m != 0;
    return c.y + 1 >= taille.y || texelFetch(S, c + ivec2(0, 1), 0).x != 0;
}
// Les deux particules connues de la case `c` (x et y ; 0 = aucune).
ivec2 occupants(ivec2 c) {
    if (c.x < 0 || c.y < 0 || c.x >= cases.x || c.y >= cases.y) return ivec2(0, 0);
    int a = texelFetch(GA, c, 0).x;
    int b = texelFetch(GB, c, 0).x;
    return ivec2(a, b == a ? 0 : b);
}

// Vrai si le point (en unités de particule) est dans un pixel solide.
bool dansSolide(vec2 u) { return solide(ivec2(int(u.x * float(echelle)), int(u.y * float(echelle)))); }

// Déplace une particule de `avant` vers `apres` sans entrer dans un solide :
// le trajet est parcouru par petits pas (moins d'un pixel), et la particule
// glisse le long de la paroi qu'elle rencontre. Si du sable vient de la
// recouvrir, elle remonte d'un pixel par pas. La distance gardée au bord du
// monde dépend de la particule : alignées sur la même verticale, elles
// s'empileraient en colonne le long du bord.
vec2 heurter(vec2 avant, vec2 apres, int moi) {
    float marge = 0.05f + 0.4f * float(moi % 97) / 97.0f;
    float large = float(taille.x) / float(echelle);
    float haut = float(taille.y) / float(echelle);
    apres = vec2(clamp(apres.x, marge, large - marge), clamp(apres.y, 0.05f, haut - 0.05f));
    if (dansSolide(avant)) return vec2(avant.x, max(avant.y - 1.0f / float(echelle), 0.05f));
    vec2 pas = (apres - avant) * (1.0f / float(fins));
    vec2 ici = avant;
    for (int k = 0; k < fins; k++) {
        vec2 la = ici + pas;
        if (!dansSolide(la)) ici = la;
        else if (!dansSolide(vec2(la.x, ici.y))) ici = vec2(la.x, ici.y);
        else if (!dansSolide(vec2(ici.x, la.y))) ici = vec2(ici.x, la.y);
    }
    return ici;
}

// ---- Passe 1 : gravité et position prévue ----
vec4 passePrediction(ivec2 p) {
    vec4 x = texelFetch(X, p, 0);
    if (x.x < 0.0f) return vec4(-1.0f, -1.0f, 0.0f, 0.0f);
    vec2 v = vec2(clamp(x.z, -VMAX, VMAX), clamp(x.w + gravite, -VMAX, VMAX));
    vec2 q = heurter(vec2(x.x, x.y), vec2(x.x, x.y) + v, p.y * rangee + p.x);
    return vec4(q.x, q.y, 0.0f, 0.0f);
}

// ---- Passe 2, à chaque itération : densité autour de la particule et lambda ----
// Lambda mesure de combien la particule doit s'écarter de ses voisines pour
// que l'eau retrouve sa densité de repos. Une eau moins dense que le repos
// n'est pas corrigée : elle tombe librement.
vec4 passeLambda(ivec2 p) {
    vec4 q = texelFetch(Q, p, 0);
    if (q.x < 0.0f) return q;
    int moi = p.y * rangee + p.x + 1;
    ivec2 g = ivec2(int(q.x), int(q.y));
    float densite = AU_CENTRE;
    vec2 somme = vec2(0.0f, 0.0f);
    float carres = 0.0f;
    for (int dy = -2; dy <= 2; dy++) {
        for (int dx = -2; dx <= 2; dx++) {
            ivec2 deux = occupants(g + ivec2(dx, dy));
            for (int n = 0; n < 2; n++) {
                int j = n == 0 ? deux.x : deux.y;
                if (j == 0 || j == moi) continue;
                vec4 o = texelFetch(Q, adresse(j - 1), 0);
                vec2 r = vec2(q.x - o.x, q.y - o.y);
                float r2 = dot(r, r);
                if (r2 >= PORTEE2) continue;
                float k = PORTEE2 - r2;
                densite += POLY6 * k * k * k;
                if (r2 < 0.000001f) continue;
                float d = sqrt(r2);
                vec2 pente = r * (POINTE * (PORTEE - d) * (PORTEE - d) / d);
                somme = somme + pente;
                carres += dot(pente, pente);
            }
        }
    }
    float contrainte = densite / REPOS - 1.0f;
    float lambda = contrainte <= 0.0f ? 0.0f : -contrainte / ((dot(somme, somme) + carres) / (REPOS * REPOS) + souplesse);
    return vec4(q.x, q.y, lambda, densite);
}

// ---- Passe 3, à chaque itération : correction de la position ----
vec4 passeCorrection(ivec2 p) {
    vec4 q = texelFetch(Q, p, 0);
    if (q.x < 0.0f) return q;
    int moi = p.y * rangee + p.x + 1;
    ivec2 g = ivec2(int(q.x), int(q.y));
    vec2 delta = vec2(0.0f, 0.0f);
    for (int dy = -2; dy <= 2; dy++) {
        for (int dx = -2; dx <= 2; dx++) {
            ivec2 deux = occupants(g + ivec2(dx, dy));
            for (int n = 0; n < 2; n++) {
                int j = n == 0 ? deux.x : deux.y;
                if (j == 0 || j == moi) continue;
                vec4 o = texelFetch(Q, adresse(j - 1), 0);
                vec2 r = vec2(q.x - o.x, q.y - o.y);
                float r2 = dot(r, r);
                if (r2 >= PORTEE2) continue;
                if (r2 < 0.000001f) {
                    // Deux particules au même point : elles partent de côtés opposés.
                    delta = delta + vec2(moi > j ? 0.05f : -0.05f, 0.0f);
                    continue;
                }
                float d = sqrt(r2);
                // Répulsion à très courte distance : empêche les particules de s'agglutiner.
                float k = PORTEE2 - r2;
                float proche = POLY6 * k * k * k / PROCHE;
                proche = proche * proche;
                delta = delta + r * ((q.z + o.z - ecartement * proche * proche) * POINTE * (PORTEE - d) * (PORTEE - d) / d);
            }
        }
    }
    delta = vec2(clamp(delta.x / REPOS, -0.3f, 0.3f), clamp(delta.y / REPOS, -0.3f, 0.3f));
    vec2 n = heurter(vec2(q.x, q.y), vec2(q.x, q.y) + delta, moi - 1);
    return vec4(n.x, n.y, q.z, 0.0f);
}

// ---- Passe 4 : vitesse = déplacement réel du pas ----
vec4 passeVitesse(ivec2 p) {
    vec4 x = texelFetch(X, p, 0);
    if (x.x < 0.0f) return x;
    vec4 q = texelFetch(Q, p, 0);
    return vec4(q.x, q.y, (q.x - x.x) * amorti, (q.y - x.y) * amorti);
}

)
