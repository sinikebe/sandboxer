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
#include "sbx_interne.h"

#include <algorithm>
#include <cmath>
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

// Nombres flottants (moteurs à particules) : même texte des deux côtés, mais
// les arrondis du CPU et de la carte diffèrent ; les résultats sont proches,
// pas identiques. Écrire les constantes avec le suffixe f (1.0f).
struct vec2 {
    float x, y;
    vec2() : x(0), y(0) {}
    vec2(float a, float b) : x(a), y(b) {}
    explicit vec2(ivec2 v) : x(float(v.x)), y(float(v.y)) {}
};
inline vec2 operator+(vec2 a, vec2 b) { return vec2(a.x + b.x, a.y + b.y); }
inline vec2 operator-(vec2 a, vec2 b) { return vec2(a.x - b.x, a.y - b.y); }
inline vec2 operator*(vec2 a, float k) { return vec2(a.x * k, a.y * k); }
inline float dot(vec2 a, vec2 b) { return a.x * b.x + a.y * b.y; }
struct vec4 {
    float x, y, z, w;
    vec4() : x(0), y(0), z(0), w(0) {}
    vec4(float a, float b, float c, float d) : x(a), y(b), z(c), w(d) {}
};
inline float min(float a, float b) { return a < b ? a : b; }
inline float max(float a, float b) { return a > b ? a : b; }
inline float clamp(float v, float a, float b) { return v < a ? a : (v > b ? b : v); }
using std::sqrt;

// Textures vues par un noyau sur CPU.
struct isampler2D {
    const ivec4* d = nullptr;
    int w = 0;
};
inline ivec4 texelFetch(const isampler2D& t, ivec2 p, int) { return t.d[std::size_t(p.y) * std::size_t(t.w) + std::size_t(p.x)]; }
// Texture d'un seul entier par maille.
struct isampler2D1 {
    const int* d = nullptr;
    int w = 0;
};
inline ivec4 texelFetch(const isampler2D1& t, ivec2 p, int) { return ivec4(t.d[std::size_t(p.y) * std::size_t(t.w) + std::size_t(p.x)], 0, 0, 0); }
// Texture de deux entiers par maille.
struct isampler2D2 {
    const ivec2* d = nullptr;
    int w = 0;
};
inline ivec4 texelFetch(const isampler2D2& t, ivec2 p, int) {
    const ivec2& v = t.d[std::size_t(p.y) * std::size_t(t.w) + std::size_t(p.x)];
    return ivec4(v.x, v.y, 0, 0);
}
struct sampler2D {
    const vec4* d = nullptr;
    int w = 0;
};
inline vec4 texelFetch(const sampler2D& t, ivec2 p, int) { return t.d[std::size_t(p.y) * std::size_t(t.w) + std::size_t(p.x)]; }

// Un champ de largeur × hauteur mailles de quatre nombres (entiers ou
// flottants), en deux exemplaires (lu, écrit) pour les passes ; il vit soit en
// mémoire, soit sur la carte.
template<class T, class Echantillon, int FORMAT>
class ChampDe {
public:
    int w = 0, h = 0;
    std::vector<T> lu, ecrit;          // CPU
    gpu::Cible cibles[2];              // GPU : cibles[courante] est lue
    int courante = 0;

    void creer(int largeur, int hauteur) {
        w = largeur; h = hauteur;
        lu.assign(std::size_t(w) * h, T());
        ecrit.assign(lu.size(), T());
    }
    Echantillon cpu() const { return {lu.data(), w}; }
    GLuint texture() const { return cibles[courante].texture; }
    void echanger(bool surGpu) {
        if (surGpu) courante = 1 - courante;
        else lu.swap(ecrit);
    }
    // Demandent une Session ouverte.
    bool creerGpu() {
        return gpu::creerCible(cibles[0], w, h, gpu::Format(FORMAT)) && gpu::creerCible(cibles[1], w, h, gpu::Format(FORMAT));
    }
    void detruireGpu() { for (auto& c : cibles) gpu::detruireCible(c); }
    void versGpu() { gpu::ecrire(cibles[courante], lu.data()); }
    void versCpu() { gpu::relire(cibles[courante], lu.data()); }
};
using Champ = ChampDe<ivec4, isampler2D, gpu::ENTIERS4>;
// Même champ, rangé sur la carte en entiers de 16 bits (valeurs de -32768 à 32767).
using ChampCourt = ChampDe<ivec4, isampler2D, gpu::ENTIERS4_COURTS>;
using Champ1 = ChampDe<int, isampler2D1, gpu::ENTIER1>;
using Champ2 = ChampDe<ivec2, isampler2D2, gpu::ENTIERS2>;
using ChampF = ChampDe<vec4, sampler2D, gpu::FLOTTANTS4>;

// Applique `f(ivec2)` à toutes les mailles de `c` (écrit dans c.ecrit).
template<class C, class F>
void passer(C& c, F f) {
    const int w = c.w, h = c.h;
    auto* sortie = c.ecrit.data();
#pragma omp parallel for schedule(static)
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x) sortie[std::size_t(y) * w + x] = f(ivec2(x, y));
}

// Tuiles de 32 × 32 mailles : sur CPU, une passe peut ne recalculer que les
// tuiles où quelque chose peut changer. Le résultat reste celui de la passe
// entière tant que la passe rend, hors de ces tuiles, la valeur déjà présente.
struct Tuiles {
    static const int COTE = 32;
    int w = 0, h = 0, tw = 0, th = 0;
    std::vector<unsigned char> actives;
    void creer(int largeur, int hauteur, bool toutes) {
        w = largeur; h = hauteur;
        tw = (w + COTE - 1) / COTE; th = (h + COTE - 1) / COTE;
        actives.assign(std::size_t(tw) * th, toutes ? 1 : 0);
    }
    void remplir(bool v) { std::fill(actives.begin(), actives.end(), static_cast<unsigned char>(v ? 1 : 0)); }
    bool active(int tx, int ty) const { return actives[std::size_t(ty) * tw + tx] != 0; }
    // Chaque tuile devient active si elle ou une de ses huit voisines l'est dans `brut`.
    void dilater(const Tuiles& brut) {
        for (int ty = 0; ty < th; ++ty)
            for (int tx = 0; tx < tw; ++tx) {
                unsigned char v = 0;
                for (int j = std::max(ty - 1, 0); j <= std::min(ty + 1, th - 1); ++j)
                    for (int i = std::max(tx - 1, 0); i <= std::min(tx + 1, tw - 1); ++i) v |= brut.actives[std::size_t(j) * tw + i];
                actives[std::size_t(ty) * tw + tx] = v;
            }
    }
    void unir(const Tuiles& autre) { for (std::size_t i = 0; i < actives.size(); ++i) actives[i] |= autre.actives[i]; }
    int nombre() const { int n = 0; for (unsigned char v : actives) n += v; return n; }
};

// Applique `f(ivec2)` aux `lignes` premières lignes de `c` (écrit dans c.ecrit).
template<class C, class F>
void passerLignes(C& c, int lignes, F f) {
    const int w = c.w, h = std::min(lignes, c.h);
    auto* sortie = c.ecrit.data();
#pragma omp parallel for schedule(static)
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x) sortie[std::size_t(y) * w + x] = f(ivec2(x, y));
}

// Appelle `g(x0, x1, y)` pour chaque ligne de chaque tuile active (x de x0 à x1 exclu).
template<class G>
void parTuiles(const Tuiles& t, G g) {
#pragma omp parallel for schedule(dynamic, 1)
    for (int ty = 0; ty < t.th; ++ty) {
        const int y1 = std::min((ty + 1) * Tuiles::COTE, t.h);
        for (int tx = 0; tx < t.tw; ++tx) {
            if (!t.active(tx, ty)) continue;
            int fin = tx + 1;
            while (fin < t.tw && t.active(fin, ty)) ++fin;
            const int x0 = tx * Tuiles::COTE, x1 = std::min(fin * Tuiles::COTE, t.w);
            for (int y = ty * Tuiles::COTE; y < y1; ++y) g(x0, x1, y);
            tx = fin;
        }
    }
}

// La même chose sur une grille `niveau` fois deux fois plus grossière, de
// `w` × `h` mailles : les tuiles y couvrent 32 >> niveau mailles de côté.
template<class G>
void parTuiles(const Tuiles& t, int niveau, int w, int h, G g) {
    const int cote = Tuiles::COTE >> niveau;
#pragma omp parallel for schedule(dynamic, 1)
    for (int ty = 0; ty < t.th; ++ty) {
        const int y1 = std::min((ty + 1) * cote, h);
        for (int tx = 0; tx < t.tw; ++tx) {
            if (!t.active(tx, ty)) continue;
            int fin = tx + 1;
            while (fin < t.tw && t.active(fin, ty)) ++fin;
            const int x0 = tx * cote, x1 = std::min(fin * cote, w);
            for (int y = ty * cote; y < y1; ++y) g(x0, x1, y);
            tx = fin;
        }
    }
}

// Applique `f(ivec2)` aux mailles des tuiles actives de `c` (écrit dans c.ecrit).
template<class C, class F>
void passer(C& c, const Tuiles& t, F f) {
    const int w = c.w;
    auto* sortie = c.ecrit.data();
    parTuiles(t, [&](int x0, int x1, int y) {
        for (int x = x0; x < x1; ++x) sortie[std::size_t(y) * w + x] = f(ivec2(x, y));
    });
}

// Programme d'une passe : déclarations (uniformes), texte commun du noyau et
// appel de la fonction de la passe, qui rend la valeur de la maille.
enum Sortie { ENTIERS, FLOTTANTS, OCTETS };  // OCTETS : image, la fonction rend des ivec4 de 0 à 255
inline GLuint compilerPasse(const char* declarations, const char* texte, const char* fonction, Sortie sortie = ENTIERS) {
    std::string s = declarations;
    s += "\n";
    s += texte;
    s += sortie == ENTIERS ? "\nout ivec4 couleur;\nvoid main() { couleur = (" : sortie == FLOTTANTS ? "\nout vec4 couleur;\nvoid main() { couleur = (" : "\nout vec4 couleur;\nvoid main() { couleur = vec4(";
    s += fonction;
    s += sortie == OCTETS ? "(ivec2(gl_FragCoord.xy))) / 255.0; }\n" : "(ivec2(gl_FragCoord.xy))); }\n";
    const GLuint p = gpu::programme(s.c_str());
    gpu::nommer(p, fonction);  // pour le temps par passe du banc
    return p;
}

} // namespace sbx::noyau
