// Noyaux de calcul communs au CPU et à la carte graphique (issue #59).
//
// Un moteur « par passes » écrit chaque passe comme une fonction qui calcule
// la nouvelle valeur d'une maille à partir de textures lues autour d'elle
// (rien n'est écrit ailleurs : c'est ce que sait faire un « fragment shader »).
// Le texte de ces fonctions est écrit une seule fois, dans un fichier .inc, en
// GLSL ES 3.0 restreint aux entiers ; il est
//   - compilé tel quel en C++ grâce aux types ci-dessous (ivec2, ivec4,
//     texelFetch...) : c'est le calcul sur CPU, réparti sur les fils ;
//   - donné tel quel à la carte graphique : c'est le calcul sur GPU.
// Les deux calculs suivent donc la même règle, et comme tout est entier, ils
// donnent la même grille au bit près.
//
// Règles d'écriture d'un .inc : tout le texte est dans SBX_NOYAU( ... ) ; pas
// de directive #, pas de « swizzle » (.xy), pas de paramètres out ; divisions
// et modulos sur des entiers positifs seulement ; texelFetch toujours dans la
// texture (tester les bords avant).
#pragma once
#include "gpu.hpp"
#include "sbx_moteur.h"

#include <algorithm>
#include <cstdlib>
#include <string>
#include <vector>

namespace sbx::noyau {

typedef unsigned int uint;
struct ivec2 {
    int x, y;
    ivec2() : x(0), y(0) {}
    ivec2(int a, int b) : x(a), y(b) {}
    explicit ivec2(int a) : x(a), y(a) {}
};
inline ivec2 operator+(ivec2 a, ivec2 b) { return ivec2(a.x + b.x, a.y + b.y); }
inline ivec2 operator-(ivec2 a, ivec2 b) { return ivec2(a.x - b.x, a.y - b.y); }
struct ivec4 {
    int x, y, z, w;
    ivec4() : x(0), y(0), z(0), w(0) {}
    ivec4(int a, int b, int c, int d) : x(a), y(b), z(c), w(d) {}
    explicit ivec4(int a) : x(a), y(a), z(a), w(a) {}
};
inline ivec4 operator+(ivec4 a, ivec4 b) { return ivec4(a.x + b.x, a.y + b.y, a.z + b.z, a.w + b.w); }
inline bool operator==(ivec4 a, ivec4 b) { return a.x == b.x && a.y == b.y && a.z == b.z && a.w == b.w; }
inline int min(int a, int b) { return a < b ? a : b; }
inline int max(int a, int b) { return a > b ? a : b; }
inline int abs(int a) { return a < 0 ? -a : a; }
inline int clamp(int v, int a, int b) { return v < a ? a : (v > b ? b : v); }

// Texture vue par un noyau sur CPU.
struct isampler2D {
    const ivec4* d = nullptr;
    int w = 0;
};
inline ivec4 texelFetch(const isampler2D& t, ivec2 p, int) { return t.d[std::size_t(p.y) * std::size_t(t.w) + std::size_t(p.x)]; }

// Un champ de largeur × hauteur mailles de quatre entiers, en deux
// exemplaires (lu, écrit) pour les passes ; il vit soit en mémoire, soit sur
// la carte.
class Champ {
public:
    int w = 0, h = 0;
    std::vector<ivec4> lu, ecrit;      // CPU
    gpu::Cible cibles[2];              // GPU : cibles[courante] est lue
    int courante = 0;

    void creer(int largeur, int hauteur) {
        w = largeur; h = hauteur;
        lu.assign(std::size_t(w) * h, ivec4());
        ecrit.assign(lu.size(), ivec4());
    }
    isampler2D cpu() const { return {lu.data(), w}; }
    GLuint texture() const { return cibles[courante].texture; }
    void echanger(bool surGpu) {
        if (surGpu) courante = 1 - courante;
        else lu.swap(ecrit);
    }
    // Demandent une Session ouverte.
    bool creerGpu() {
        return gpu::creerCible(cibles[0], w, h, gpu::ENTIERS4) && gpu::creerCible(cibles[1], w, h, gpu::ENTIERS4);
    }
    void detruireGpu() { for (auto& c : cibles) gpu::detruireCible(c); }
    void versGpu() { gpu::ecrire(cibles[courante], lu.data()); }
    void versCpu() { gpu::relire(cibles[courante], lu.data()); }
};

// Applique `f(ivec2) -> ivec4` à toutes les mailles de `c` (écrit dans c.ecrit).
template<class F>
void passer(Champ& c, F f) {
    const int w = c.w, h = c.h;
    ivec4* sortie = c.ecrit.data();
#pragma omp parallel for schedule(static)
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x) sortie[std::size_t(y) * w + x] = f(ivec2(x, y));
}

// Programme d'une passe : déclarations (uniformes), texte commun du noyau et
// appel de la fonction de la passe. `sortie` : "ivec4" pour un Champ, "vec4"
// pour une image en octets (la fonction rend alors des valeurs de 0 à 255).
inline GLuint compilerPasse(const char* declarations, const char* texte, const char* fonction, bool octets = false) {
    std::string s = declarations;
    s += "\n";
    s += texte;
    s += octets ? "\nout vec4 couleur;\nvoid main() { couleur = vec4(" : "\nout ivec4 couleur;\nvoid main() { couleur = (";
    s += fonction;
    s += octets ? "(ivec2(gl_FragCoord.xy))) / 255.0; }\n" : "(ivec2(gl_FragCoord.xy))); }\n";
    return gpu::programme(s.c_str());
}

} // namespace sbx::noyau
