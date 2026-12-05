// Moteur Margolus : un seul cœur de blocs 2 × 2 et cinq réglages (issue #33).
//
//   gpu          non / oui      à chaud         les blocs sont calculés par la carte graphique
//   état local   non / oui      à la création   température et humidité suivent chaque pixel
//   tuiles       non / oui      à la création   tuiles actives de 32 × 32 : ne change que le coût
//   surface      non / oui      à chaud         l'eau qu'un jet de sable soulève va à la surface (issue #14)
//   niveau       aucun / union / flux / local   à chaud  mise à niveau de l'eau (issues #24, #65)
//
// Il remplace quatre anciens moteurs, qui restent disponibles comme préréglages :
//   claude-margolus, cpp-margolus-etat, cpp-flux-tuile, claude-pression.
// Depuis le changement de règle de #40, leur grille n'est plus celle des
// anciens moteurs. Tous mettent l'eau à niveau : la mise à niveau est une
// propriété du liquide, pas un choix de moteur (#40). claude-margolus et
// cpp-margolus-etat, qui n'en avaient pas, utilisent « union » ; le réglage
// « aucun » reste disponible pour comparer.
//
// Les réglages qui touchent la boucle interne (état, tuiles, marquage de la
// passe de surface) sont des paramètres de modèle C++ : le test est fait à la
// compilation, pas à chaque bloc. Les passes (surface, niveau) sont choisies
// une fois par pas.
//
// Une seule règle, écrite ici (permutationBloc) : elle dit quel pixel va où.
// La table de transitions des matériaux en est déduite. Elle diffère de
// regle_bloc (sim.h, prototypes) par le vol du sable et l'écoulement de l'eau
// posée, ajoutés pour que les piles et les bosses s'étalent plus vite (#40).
//
// Stockage : la grille de matériaux de sim.h (un octet par pixel, bord de
// roche) dans tous les cas ; avec état, un mot de 32 bits par pixel dans un
// tableau parallèle de même forme. Les passes ne lisent que les octets.
//
// GPU : le pas de blocs est un « fragment shader » qui lit la même table de
// permutations ; la grille vit dans une texture de quatre octets par pixel
// (matériau, température sur deux octets, humidité). Même hachage, même table :
// la grille est identique, pixel pour pixel, à celle du CPU. Les passes de
// surface et de mise à niveau suivent des nappes entières et restent sur le
// CPU : la grille est relue de la carte quand une passe en a besoin (à chaque
// pas où de l'eau est soulevée, et à chaque passe de mise à niveau), puis
// renvoyée si la passe l'a modifiée. Avec surface=non et niveau=aucun, aucun
// aller-retour n'a lieu pendant le calcul.
//
// Niveau « local » (issue #65) : la mise à niveau est une passe de voisinage
// (margolus_local.inc), écrite une fois pour le CPU et pour la carte. Elle ne
// suit aucune nappe : sur GPU la grille n'est jamais relue pour elle. L'eau en
// route vers un creux voyage sous forme de jetons invisibles ; masse_eau les
// compte avec l'eau visible.
#include "sbx_moteur.h"
#include "gpu.hpp"
#include "noyau.hpp"
#include "../../prototypes/claude-pression/c/pression.h"
#include "../../prototypes/claude/c/surface.h"

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <functional>
#include <new>
#include <string>
#include <utility>
#include <vector>

namespace {

enum { R_GPU, R_ETAT, R_TUILES, R_SURFACE, R_NIVEAU, NB_REGLAGES };
enum { N_AUCUN, N_UNION, N_FLUX, N_LOCAL, NB_NIVEAUX };
// Niveau « local » : probabilité de retrait d'un pixel de surface, en seizièmes par ligne d'écart.
enum { LOCAL_DEBIT = 4, LOCAL_SORTIE = 8 };

// Paramètres numériques des passes de mise à niveau (valeurs des prototypes).
enum { UNION_PERIODE = 4, UNION_DEBIT_DIV = 8 };
// Au repos (voir calme_), une passe de mise à niveau tous les NIVEAU_PERIODE_CALME pas.
enum { NIVEAU_PERIODE_CALME = 64 };
enum { FLUX_PERIODE_ACTIVE = 8, FLUX_PERIODE_REPOS = 32, FLUX_DEBIT_DIV = 8, FLUX_SEGMENT_MIN = 16, FLUX_INERTIE = 3 };
enum { TUILE = 32 };

constexpr std::uint8_t IDENTITE = 0xe4;

// PERMUTATION[s << 4 | aléa] : pour chaque case du bloc (2 bits), la case
// d'origine du pixel qui s'y trouve après la règle. La règle n'est écrite
// qu'ici, en suivant les pixels ; TABLE et INERTE (sim.h) en sont déduites.
std::uint8_t PERMUTATION[4096];
// MOUVEMENT[s << 4 | aléa] : bits 0 et 1, les cases du haut où l'eau prend la
// place d'un grain (LEVE de surface.h) ; bit 2, un pixel a changé de ligne.
std::uint8_t MOUVEMENT[4096];
enum { M_LEVE = 3, M_VERTICAL = 4 };
bool tablesValides = false;
// Vrai si un bloc qui ne déplace aucun pixel ne lève aucun drapeau : le shader
// peut alors lire PERMUTATION et MOUVEMENT sans consulter INERTE.
bool tablesGpuValides = false;

// Probabilités du vol du sable, en quarts (2 bits d'aléa du bloc).
enum { VOL_AIR = 1, VOL_EAU = 3 };

// Règle d'un bloc 2 × 2 :   0 1   (haut)
//                           2 3   (bas)
// 1. vol : un grain de sable seul en haut du bloc, sans rien de solide sous
//    lui ni à côté, part en diagonale avec une probabilité de VOL_AIR / 4 dans
//    l'air et de VOL_EAU / 4 dans l'eau. Un grain qui vient de glisser repart
//    du même côté au pas suivant : le sable qui se détache d'une pile s'en
//    éloigne au lieu de tomber le long de la paroi, où il empêchait les grains
//    suivants de glisser (une tour s'écroulait d'un grain par pas) ;
// 2. chute : dans chaque colonne, le plus dense passe dessous ;
// 3. glissement : un pixel bloqué glisse en diagonale vers le bas si la case
//    d'arrivée et la case voisine du haut sont moins denses (talus à 45°) ;
// 4. écoulement : dans chaque ligne, l'eau échange sa place avec l'air voisin,
//    toujours si rien n'est tombé ni n'a glissé dans le bloc (eau posée : un
//    pixel de surface file alors d'un pixel par pas jusqu'au premier creux, au
//    lieu d'errer), sinon avec une probabilité de 3/4 (2 bits d'aléa par
//    ligne), qui disperse l'eau qui tombe.
// Seuls des échanges ont lieu : le nombre de pixels de chaque matériau ne
// change jamais.
std::uint8_t permutationBloc(unsigned s, unsigned alea) {
    std::array<std::uint8_t, 4> src{0, 1, 2, 3};
    const auto mat = [&](int c) { return std::uint8_t((s >> (2 * src[c])) & 3u); };
    const auto coule = [&](int a, int b) { return coule_dans(mat(a), mat(b)); };
    const auto libre = [&](int c) { return mat(c) == AIR || mat(c) == EAU; };
    const auto vol = [&](int grain, int voisin, int dessous, int diagonale) {
        if (mat(grain) != SABLE || !libre(voisin) || !libre(dessous) || !libre(diagonale)) return false;
        if (int(alea & 3u) >= (mat(diagonale) == AIR ? VOL_AIR : VOL_EAU)) return false;
        std::swap(src[grain], src[diagonale]);
        return true;
    };
    bool bouge = vol(0, 1, 2, 3) || vol(1, 0, 3, 2);
    if (!bouge) {
        if (coule(0, 2)) { std::swap(src[0], src[2]); bouge = true; }
        if (coule(1, 3)) { std::swap(src[1], src[3]); bouge = true; }
        if (coule(0, 3) && coule(0, 1)) { std::swap(src[0], src[3]); bouge = true; }
        else if (coule(1, 2) && coule(1, 0)) { std::swap(src[1], src[2]); bouge = true; }
    }
    const bool sur = !bouge;
    if ((sur || (alea & 3u)) && eau_et_air(mat(0), mat(1))) std::swap(src[0], src[1]);
    if ((sur || ((alea >> 2) & 3u)) && eau_et_air(mat(2), mat(3))) std::swap(src[2], src[3]);
    return std::uint8_t(src[0] | src[1] << 2 | src[2] << 4 | src[3] << 6);
}

void construireTables() {
    static bool fait = false;
    if (fait) return;
    bool ok = true, okGpu = true;
    for (unsigned s = 0; s < 256; ++s) {
        bool inerte = true;
        for (unsigned alea = 0; alea < 16; ++alea) {
            const unsigned i = s << 4 | alea;
            const std::uint8_t p = permutationBloc(s, alea);
            PERMUTATION[i] = p;
            unsigned r = 0;
            for (int c = 0; c < 4; ++c) r |= ((s >> (2 * ((p >> (2 * c)) & 3u))) & 3u) << (2 * c);
            TABLE[i] = std::uint8_t(r);
            // Un pixel change de ligne si une case reçoit un pixel de l'autre ligne.
            bool vertical = false;
            for (int c = 0; c < 4; ++c) vertical |= (((p >> (2 * c)) & 3u) >> 1) != unsigned(c >> 1);
            MOUVEMENT[i] = std::uint8_t(leve_bloc(s, r) | (vertical ? M_VERTICAL : 0));
            inerte &= r == s;
            // Un bloc dont les matériaux ne changent pas ne déplace aucun pixel.
            ok &= (p == IDENTITE) == (r == s);
            okGpu &= p != IDENTITE || MOUVEMENT[i] == 0;
        }
        INERTE[s] = inerte;
    }
    construire_surface();
    tablesValides = ok;
    tablesGpuValides = ok && okGpu;
    fait = true;
}

inline std::uint32_t emballer(std::int16_t temperature, std::uint8_t humidite) {
    return std::uint32_t(std::uint16_t(temperature)) | std::uint32_t(humidite) << 16;
}

// ---- GPU : programmes et table communs à tous les mondes ----
// Octet rouge d'un pixel de la texture : bits 0-1 matériau, bit 2 « l'eau a
// pris ici la place d'un grain » (LEVE), bit 3 « un pixel du bloc a changé de
// ligne ». Les drapeaux ne valent que pour le dernier pas.
const char* const SHADER_BLOCS = R"(
uniform sampler2D grille;
uniform sampler2D table;
uniform int phase;
uniform uint sel;
uniform ivec2 taille;
out vec4 couleur;
uint hash32(uint x) {
    x ^= x >> 16; x *= 0x7feb352du;
    x ^= x >> 15; x *= ~0x7b935974u; // 0x846ca68b, y compris sur SwiftShader Android.
    x ^= x >> 16;
    return x;
}
uint octet(float v) { return uint(v * 255.0 + 0.5); }
void main() {
    ivec2 p = ivec2(gl_FragCoord.xy);
    ivec2 b = p - ((p - phase) & 1);
    if (b.x < 0 || b.y < 0 || b.x + 1 >= taille.x || b.y + 1 >= taille.y) {
        vec4 moi = texelFetch(grille, p, 0);
        couleur = vec4(float(octet(moi.r) & 3u) / 255.0, moi.gba);
        return;
    }
    vec4 t0 = texelFetch(grille, b, 0);
    vec4 t1 = texelFetch(grille, b + ivec2(1, 0), 0);
    vec4 t2 = texelFetch(grille, b + ivec2(0, 1), 0);
    vec4 t3 = texelFetch(grille, b + ivec2(1, 1), 0);
    uint s = (octet(t0.r) & 3u) | (octet(t1.r) & 3u) << 2 | (octet(t2.r) & 3u) << 4 | (octet(t3.r) & 3u) << 6;
    uint alea = hash32(uint(b.y * taille.x + b.x) ^ sel) & 15u;
    vec4 e = texelFetch(table, ivec2(int(s), int(alea)), 0);
    uint perm = octet(e.r), mouv = octet(e.g);
    int c = (p.x - b.x) + 2 * (p.y - b.y);
    uint src = (perm >> uint(2 * c)) & 3u;
    vec4 v = src == 0u ? t0 : (src == 1u ? t1 : (src == 2u ? t2 : t3));
    uint drapeaux = (c < 2 && ((mouv >> uint(c)) & 1u) != 0u ? 4u : 0u) | ((mouv & 4u) != 0u ? 8u : 0u);
    couleur = vec4(float((octet(v.r) & 3u) | drapeaux) / 255.0, v.gba);
}
)";
// Réunit les drapeaux de 8 × 8 pixels en un seul : deux passes ramènent la
// grille à quelques centaines de pixels, relus pour savoir si une passe du CPU
// a du travail.
const char* const SHADER_REDUIRE = R"(
uniform sampler2D source;
uniform ivec2 taille;
uniform int decalage;
out vec4 couleur;
void main() {
    ivec2 o = ivec2(gl_FragCoord.xy) * 8;
    uint bits = 0u;
    for (int y = 0; y < 8; ++y)
        for (int x = 0; x < 8; ++x) {
            ivec2 q = o + ivec2(x, y);
            if (q.x < taille.x && q.y < taille.y) bits |= uint(texelFetch(source, q, 0).r * 255.0 + 0.5);
        }
    couleur = vec4(float((bits >> uint(decalage)) & 3u) / 255.0, 0.0, 0.0, 1.0);
}
)";
// Range les octets rouges de quatre pixels voisins dans un seul : sans état
// local, une relecture ne transporte que les matériaux (un octet par pixel au
// lieu de quatre).
const char* const SHADER_PAQUET = R"(
uniform sampler2D source;
out vec4 couleur;
void main() {
    ivec2 q = ivec2(int(gl_FragCoord.x) * 4, int(gl_FragCoord.y));
    couleur = vec4(texelFetch(source, q, 0).r, texelFetch(source, q + ivec2(1, 0), 0).r,
                   texelFetch(source, q + ivec2(2, 0), 0).r, texelFetch(source, q + ivec2(3, 0), 0).r);
}
)";
struct ProgrammesGpu {
    bool essaye = false, ok = false;
    GLuint blocs = 0, reduire = 0, paquet = 0;
    GLint uPhase = -1, uSel = -1, uTaille = -1, uTailleReduire = -1, uDecalage = -1;
    sbx::gpu::Cible table;
} gpuCommun;

// À appeler dans une Session.
bool preparerGpuCommun() {
    auto& g = gpuCommun;
    if (g.essaye) return g.ok;
    g.essaye = true;
    if (!tablesGpuValides) return false;
    g.blocs = sbx::gpu::programme(SHADER_BLOCS);
    g.reduire = sbx::gpu::programme(SHADER_REDUIRE);
    g.paquet = sbx::gpu::programme(SHADER_PAQUET);
    if (!g.blocs || !g.reduire || !g.paquet) return false;
    g.uPhase = glGetUniformLocation(g.blocs, "phase");
    g.uSel = glGetUniformLocation(g.blocs, "sel");
    g.uTaille = glGetUniformLocation(g.blocs, "taille");
    g.uTailleReduire = glGetUniformLocation(g.reduire, "taille");
    g.uDecalage = glGetUniformLocation(g.reduire, "decalage");
    // Table : colonne = état du bloc (256), ligne = aléa (16).
    std::vector<std::uint8_t> t(256 * 16 * 4, 0);
    for (unsigned s = 0; s < 256; ++s)
        for (unsigned a = 0; a < 16; ++a) {
            t[(a * 256 + s) * 4] = PERMUTATION[s << 4 | a];
            t[(a * 256 + s) * 4 + 1] = MOUVEMENT[s << 4 | a];
        }
    g.ok = sbx::gpu::creerCible(g.table, 256, 16, sbx::gpu::OCTETS4, t.data());
    return g.ok;
}

// ---- Niveau « local » : noyau commun au CPU et au GPU ----
namespace local {
using namespace sbx::noyau;

struct Noyau {
    const std::uint8_t* c = nullptr;  // grille de matériaux, bord compris
    int ligne = 0;
    isampler2D A;
    ivec2 taille;
    uint sel = 0;
    int mode = 0, decalage = 0, debit = LOCAL_DEBIT, portee = 0, sortie = LOCAL_SORTIE;
    int materiau(ivec2 p) const { return c[std::size_t(p.y) * std::size_t(ligne) + std::size_t(p.x)]; }
#define SBX_NOYAU(...) __VA_ARGS__
#include "margolus_local.inc"
#undef SBX_NOYAU
};

const char* const TEXTE =
#define SBX_NOYAU(...) #__VA_ARGS__
#include "margolus_local.inc"
#undef SBX_NOYAU
    ;
const char* const DECLARATIONS =
    "uniform sampler2D grille; uniform isampler2D A; uniform ivec2 taille; uniform uint sel;"
    "uniform int mode; uniform int decalage; uniform int debit; uniform int portee; uniform int sortie;\n"
    "int materiau(ivec2 p) { return int(texelFetch(grille, p, 0).r * 255.0 + 0.5) & 3; }";
// Passe de la grille : applique les retraits et les dépôts du pas. Un pixel
// d'eau déposé prend l'état d'une eau neuve (température `chaleur`, sèche).
const char* const PRINCIPAL_GRILLE = R"(
uniform float chaleur;
out vec4 couleur;
void main() {
    ivec2 p = ivec2(gl_FragCoord.xy);
    vec4 moi = texelFetch(grille, p, 0);
    int e = evenementGrille(p);
    if (e < 0) couleur = vec4(float(int(moi.r * 255.0 + 0.5) & 3) / 255.0, moi.gba);
    else if (e == 1) couleur = vec4(1.0 / 255.0, chaleur, 0.0, 0.0);
    else couleur = vec4(0.0, moi.gba);
}
)";

struct Programmes {
    bool essaye = false, ok = false;
    GLuint aux = 0, grille = 0;
} programmes;

// À appeler dans une Session.
bool preparerProgrammes() {
    auto& p = programmes;
    if (p.essaye) return p.ok;
    p.essaye = true;
    p.aux = compilerPasse(DECLARATIONS, TEXTE, "passeAux");
    p.grille = sbx::gpu::programme((std::string(DECLARATIONS) + "\n" + TEXTE + PRINCIPAL_GRILLE).c_str());
    return p.ok = p.aux && p.grille;
}
} // namespace local

class Monde {
public:
    virtual ~Monde() = default;
    virtual bool initialiser(const SbxScene& s, const int* valeurs) = 0;
    virtual void avancer(int n) = 0;
    virtual void deposer(int cx, int cy, int r, int m) = 0;
    virtual void materiaux(std::uint8_t* sortie) = 0;
    virtual int inspecter(int x, int y, SbxPixel* p) = 0;
    virtual void statistique(char* texte, int taille) = 0;
    virtual int reglage(int indice, int nouveau) = 0;
    virtual std::int64_t masseEau() = 0;
};

template <bool Etat, bool Tuiles>
class Coeur final : public Monde {
public:
    ~Coeur() override {
        if (pressionPrete_) pression_libere(&p_);
        if (cibles_[0].texture) {
            sbx::gpu::Session session;
            for (auto& c : cibles_) sbx::gpu::detruireCible(c);
            for (auto& c : reduites_) sbx::gpu::detruireCible(c);
            sbx::gpu::detruireCible(paquet_);
        }
        if (aux_.cibles[0].texture) {
            sbx::gpu::Session session;
            aux_.detruireGpu();
        }
    }

    bool initialiser(const SbxScene& s, const int* valeurs) override {
        const std::size_t n = std::size_t(TAILLE_GRILLE(s.largeur, s.hauteur));
        mem_.resize(n);
        leve_.assign(n, 0);
        grille_vide(&g_, s.largeur, s.hauteur, mem_.data());
        lignes_.assign(std::size_t(g_.hp), 0);
        if (Etat) etat_.assign(n, 0);
        if (Tuiles) {
            colonnes_ = 1 + s.largeur / TUILE;
            rangees_ = 1 + s.hauteur / TUILE;
            for (auto& a : actives_) a.assign(std::size_t(colonnes_) * rangees_, 0);
            changements_.resize(actives_[0].size());
        }
        for (int y = 0; y < s.hauteur; ++y)
            for (int x = 0; x < s.largeur; ++x) {
                const std::size_t i = std::size_t(y) * s.largeur + x;
                const std::uint8_t m = s.materiaux[i] & 3;
                const int c = indice(x, y);
                g_.c[c] = m;
                if (Etat) etat_[c] = emballer(s.temperature[i], s.humidite[i]);
                if (Tuiles && m != AIR) reveiller(x + 1, y + 1);
            }
        graine_ = s.graine ? s.graine : 1;
        surface_ = valeurs[R_SURFACE] != 0;
        niveau_ = valeurs[R_NIVEAU];
        if (niveau_ == N_UNION && !preparerUnion()) return false;
        if (niveau_ == N_FLUX) preparerFlux();
        if (niveau_ == N_LOCAL) preparerLocal();
        gpuDemande_ = valeurs[R_GPU] != 0;
        gpu_ = gpuDemande_ && activerGpu();
        return true;
    }

    void avancer(int n) override {
        // En mode GPU, les blocs sont calculés par la carte ; le reste du pas
        // est le même code, précédé d'une relecture de la grille quand il la lit.
        sbx::gpu::Session session;
        for (int k = 0; k < n; ++k) {
            const std::uint32_t pas = pas_++;
            const std::uint32_t sel = sel_du_pas(graine_, pas);
            const int phase = int(pas & 1u);
            if (niveau_ == N_FLUX && !fileFlux_.empty()) { versCpu(); fluxLocal(); }
            long cas;
            if (gpu_) cas = blocsGpu(sel, phase);
            else cas = surface_ ? blocs<true>(sel, phase) : blocs<false>(sel, phase);
            if (cas) placerEauSoulevee(pas);
            // Au repos, la passe est suspendue : une passe qui n'a rien déplacé
            // ne déplacera rien non plus tant qu'aucun pixel n'a changé de ligne.
            // Une passe de sûreté reste faite tous les NIVEAU_PERIODE_CALME pas.
            const bool attendre = calme_ && pas - dernierePasse_ < NIVEAU_PERIODE_CALME;
            if (niveau_ == N_UNION) {
                if (pas % UNION_PERIODE == 0 && !attendre) {
                    versCpu();
                    calme_ = passeUnion(pas) == 0;
                    dernierePasse_ = pas;
                }
            } else if (niveau_ == N_FLUX && --compteFlux_ <= 0) {
                if (!attendre) {
                    versCpu();
                    passeFlux();
                    calme_ = derniersTransferts_ == 0;
                    dernierePasse_ = pas;
                }
                compteFlux_ = derniersTransferts_ ? FLUX_PERIODE_ACTIVE : FLUX_PERIODE_REPOS;
            } else if (niveau_ == N_LOCAL) {
                pasLocal(pas);
            }
        }
        // Le temps d'un pas comprend le calcul de la carte, pas seulement son envoi.
        if (gpu_) glFinish();
    }

    void deposer(int cx, int cy, int r, int m) override {
        if (m < SBX_EAU || m > SBX_ROCHE) return;
        relire();
        bool pose = false;
        for (int y = std::max(0, cy - r); y <= std::min(g_.h - 1, cy + r); ++y)
            for (int x = std::max(0, cx - r); x <= std::min(g_.w - 1, cx + r); ++x) {
                if ((x - cx) * (x - cx) + (y - cy) * (y - cy) > r * r) continue;
                const int c = indice(x, y);
                if (g_.c[c] != AIR) continue;
                g_.c[c] = std::uint8_t(m);
                if (Etat) etat_[c] = emballer(m == SBX_SABLE ? 220 : 180, 0);
                if (Tuiles) reveiller(x + 1, y + 1);
                pose = true;
            }
        // Un dépôt peut rompre l'équilibre : la passe de flux repasse bientôt.
        if (pose) { compteFlux_ = std::min<int>(compteFlux_, FLUX_PERIODE_ACTIVE); calme_ = false; gpuAJour_ = false; }
    }

    void materiaux(std::uint8_t* sortie) override {
        relire();
        for (int y = 0; y < g_.h; ++y)
            std::memcpy(sortie + std::size_t(y) * g_.w, g_.c + indice(0, y), std::size_t(g_.w));
    }

    int inspecter(int x, int y, SbxPixel* p) override {
        if (x < 0 || y < 0 || x >= g_.w || y >= g_.h) return 0;
        relire();
        const int c = indice(x, y);
        p->materiau = g_.c[c];
        p->a_etat = Etat;
        p->temperature = Etat ? std::int16_t(etat_[c] & 0xffffu) : std::int16_t(0);
        p->humidite = Etat ? std::uint8_t(etat_[c] >> 16) : std::uint8_t(0);
        return 1;
    }

    void statistique(char* texte, int taille) override {
        std::string t;
        char morceau[64];
        if (niveau_ == N_UNION) { std::snprintf(morceau, sizeof morceau, "PIXELS DEPLACES %ld", deplaces_); t = morceau; }
        if (niveau_ == N_FLUX) { std::snprintf(morceau, sizeof morceau, "FLUX %llu", transferts_); t = morceau; }
        if (niveau_ == N_LOCAL && !auxSurCarte_) { std::snprintf(morceau, sizeof morceau, "EAU EN TRANSIT %ld", transit_); t = morceau; }
        if (Tuiles) {
            std::snprintf(morceau, sizeof morceau, "%sTUILES %.0f%%", t.empty() ? "" : "  ",
                          100.0 * visitees_ / double(colonnes_ * rangees_));
            t += morceau;
        }
        if (gpuDemande_) {
            if (!t.empty()) t += "  ";
            if (gpu_) t += std::string("GPU ") + sbx::gpu::description();
            else t += sbx::gpu::disponible() ? "GPU REFUSE (SHADER OU TAILLE DE TEXTURE)" : sbx::gpu::description();
        }
        std::snprintf(texte, std::size_t(taille), "%s", t.c_str());
    }

    int reglage(int i, int v) override {
        switch (i) {
        case R_GPU:
            if (v == 1 && !gpu_) {
                gpuDemande_ = true;
                gpu_ = activerGpu();
            } else if (v == 0) {
                gpuDemande_ = false;
                if (gpu_) {
                    relire();
                    rapatrierAux();
                    gpu_ = false;
                    // La carte n'a pas tenu les tuiles à jour : tout réveiller.
                    for (auto& a : actives_) std::fill(a.begin(), a.end(), std::uint8_t(1));
                }
            }
            return gpu_;
        case R_ETAT: return Etat;
        case R_TUILES: return Tuiles;
        case R_SURFACE:
            if (v >= 0) surface_ = v != 0;
            return surface_;
        case R_NIVEAU:
            if (v >= 0 && v < NB_NIVEAUX && v != niveau_ && (v != N_UNION || preparerUnion())) {
                if (niveau_ == N_LOCAL) viderJetons();
                if (v == N_FLUX) { preparerFlux(); compteFlux_ = 1; }
                else fileFlux_.clear();
                if (v == N_LOCAL) preparerLocal();
                niveau_ = v;
                calme_ = false;
            }
            return niveau_;
        }
        return -1;
    }

    // Eau visible et eau en transit (jetons du niveau « local »).
    std::int64_t masseEau() override {
        relire();
        rapatrierAux();
        std::int64_t n = 0;
        const std::size_t taille = std::size_t(g_.ligne) * g_.hp;
        for (std::size_t i = 0; i < taille; ++i) n += g_.c[i] == EAU;
        for (const auto& a : aux_.lu) n += a.w != 0;
        return n;
    }

private:
    int indice(int x, int y) const { return (y + 1) * g_.ligne + (x + 1); }

    // ---- niveau « local » (margolus_local.inc) ----
    void preparerLocal() {
        if (aux_.w == 0) aux_.creer(g_.ligne, g_.hp);
    }

    // Nombre de pas pendant lesquels une nappe se souvient d'un creux, et donc
    // plus long chemin d'eau le long duquel deux surfaces se mettent à niveau.
    int porteeLocale() const { return std::clamp((g_.w + g_.h) / 2, 256, 4096); }

    // Ramène le champ et les jetons en mémoire s'ils sont sur la carte.
    void rapatrierAux() {
        if (!auxSurCarte_) return;
        sbx::gpu::Session session;
        aux_.versCpu();
        auxSurCarte_ = false;
        transit_ = 0;
        for (const auto& a : aux_.lu) transit_ += a.w != 0;
    }

    // Un pas de la passe locale, après les blocs.
    void pasLocal(std::uint32_t pas) {
        const int L = g_.ligne, hp = g_.hp;
        const bool evenement = (pas & 1u) == 0;
        const std::uint32_t sel = hash32(sel_du_pas(graine_, pas) ^ 0x6c6f6361u);
        const int decalage = int((pas >> 1) & 1u);
        if (gpu_ && local::preparerProgrammes() && (aux_.cibles[0].texture || aux_.creerGpu())) {
            versGpu();
            if (!auxSurCarte_) { aux_.versGpu(); auxSurCarte_ = true; }
            const GLuint progs[2] = {local::programmes.aux, evenement ? local::programmes.grille : 0u};
            for (int k = 0; k < 2; ++k) {
                const GLuint p = progs[k];
                if (!p) continue;
                glUseProgram(p);
                sbx::gpu::lier(p, "grille", 0, cibles_[courante_].texture);
                sbx::gpu::lier(p, "A", 1, aux_.texture());
                glUniform2i(glGetUniformLocation(p, "taille"), L, hp);
                glUniform1ui(glGetUniformLocation(p, "sel"), sel);
                glUniform1i(glGetUniformLocation(p, "mode"), evenement ? 0 : 1);
                glUniform1i(glGetUniformLocation(p, "decalage"), decalage);
                glUniform1i(glGetUniformLocation(p, "debit"), LOCAL_DEBIT);
                glUniform1i(glGetUniformLocation(p, "portee"), porteeLocale());
                glUniform1i(glGetUniformLocation(p, "sortie"), LOCAL_SORTIE);
                if (k == 1) glUniform1f(glGetUniformLocation(p, "chaleur"), Etat ? 180.0f / 255.0f : 0.0f);
                sbx::gpu::dessiner(k == 0 ? aux_.cibles[1 - aux_.courante] : cibles_[1 - courante_]);
            }
            aux_.echanger(true);
            if (evenement) { courante_ = 1 - courante_; cpuAJour_ = false; }
            return;
        }
        versCpu();
        rapatrierAux();
        local::Noyau k;
        k.c = g_.c; k.ligne = L;
        k.A = aux_.cpu();
        k.taille = local::ivec2(L, hp);
        k.sel = sel; k.mode = evenement ? 0 : 1; k.decalage = decalage;
        k.portee = porteeLocale();
        sbx::noyau::passer(aux_, [&k](local::ivec2 p) { return k.passeAux(p); });
        if (evenement) {
            changementsLocal_.clear();
            const int w = g_.w, h = g_.h;
#ifdef _OPENMP
            #pragma omp parallel
#endif
            {
                std::vector<int> miens;
#ifdef _OPENMP
                #pragma omp for schedule(static) nowait
#endif
                for (int y = 1; y <= h; ++y)
                    for (int x = 1; x <= w; ++x) {
                        const int e = k.evenementGrille(local::ivec2(x, y));
                        if (e >= 0) miens.push_back((y * L + x) * 2 + e);
                    }
#ifdef _OPENMP
                #pragma omp critical
#endif
                changementsLocal_.insert(changementsLocal_.end(), miens.begin(), miens.end());
            }
            for (const int ch : changementsLocal_) {
                const int cell = ch >> 1;
                const bool eau = (ch & 1) != 0;
                g_.c[cell] = eau ? EAU : AIR;
                transit_ += eau ? -1 : 1;
                if (Etat && eau) etat_[cell] = emballer(180, 0);
                if (Tuiles) reveiller(cell % L, cell / L);
            }
            if (!changementsLocal_.empty()) gpuAJour_ = false;
        }
        aux_.echanger(false);
    }

    // En quittant le niveau « local », l'eau en transit redevient visible : chaque
    // jeton est posé dans l'air le plus proche au-dessus de lui, sinon dans le
    // premier air trouvé en remontant la grille.
    void viderJetons() {
        if (aux_.w == 0) return;
        relire();
        rapatrierAux();
        const int L = g_.ligne, w = g_.w, h = g_.h;
        auto poser = [&](int cell) {
            g_.c[cell] = EAU;
            if (Etat) etat_[cell] = emballer(180, 0);
            if (Tuiles) reveiller(cell % L, cell / L);
            gpuAJour_ = false;
            calme_ = false;
        };
        for (int y = 1; y <= h; ++y)
            for (int x = 1; x <= w; ++x) {
                if (aux_.lu[std::size_t(y) * L + x].w == 0) continue;
                int cible = -1;
                for (int r = y; r >= 1 && cible < 0; --r)
                    if (g_.c[r * L + x] == AIR) cible = r * L + x;
                for (int r = h; r >= 1 && cible < 0; --r)
                    for (int i = 1; i <= w && cible < 0; ++i)
                        if (g_.c[r * L + i] == AIR) cible = r * L + i;
                if (cible >= 0) poser(cible);
            }
        std::fill(aux_.lu.begin(), aux_.lu.end(), local::ivec4(0));
        transit_ = 0;
    }

    // ---- GPU ----
    // Deux copies de la grille : celle du CPU (g_, etat_) et celle de la carte.
    // cpuAJour_ / gpuAJour_ disent laquelle porte le dernier état ; versCpu() et
    // versGpu() recopient à la demande. Un aller-retour coûte cher sur un
    // téléphone (plusieurs millisecondes pour la grille entière) : la relecture
    // ne transporte que les matériaux quand il n'y a pas d'état local, et
    // l'envoi ne porte que les lignes que le CPU a modifiées (miroir_).
    bool activerGpu() {
        if (!sbx::gpu::disponible()) return false;
        sbx::gpu::Session session;
        if (!preparerGpuCommun()) return false;
        const int L = g_.ligne, hp = g_.hp;
        if (!cibles_[0].texture) {
            const int l1 = (L + 7) / 8, h1 = (hp + 7) / 8;
            const bool ok = sbx::gpu::creerCible(cibles_[0], L, hp, sbx::gpu::OCTETS4) &&
                            sbx::gpu::creerCible(cibles_[1], L, hp, sbx::gpu::OCTETS4) &&
                            sbx::gpu::creerCible(reduites_[0], l1, h1, sbx::gpu::OCTETS4) &&
                            sbx::gpu::creerCible(reduites_[1], (l1 + 7) / 8, (h1 + 7) / 8, sbx::gpu::OCTETS4) &&
                            sbx::gpu::creerCible(paquet_, L / 4, hp, sbx::gpu::OCTETS4);
            if (!ok) {
                for (auto& c : cibles_) sbx::gpu::detruireCible(c);
                for (auto& c : reduites_) sbx::gpu::detruireCible(c);
                sbx::gpu::detruireCible(paquet_);
                return false;
            }
            const std::size_t n = std::size_t(L) * hp;
            tampon_.resize(n * 4);
            octets_.resize(n);
            miroir_.resize(n);
            if (Etat) miroirEtat_.resize(n);
        }
        cpuAJour_ = true;
        gpuAJour_ = false;
        miroirValide_ = false;
        return true;
    }

    // Envoie les lignes [y0, y1) de la grille du CPU à la carte.
    void envoyerLignes(int y0, int y1) {
        const int L = g_.ligne;
        const std::size_t debut = std::size_t(y0) * L, n = std::size_t(y1 - y0) * L;
        for (std::size_t k = 0; k < n; ++k) {
            const std::uint32_t e = Etat ? etat_[debut + k] : 0u;
            tampon_[4 * k] = g_.c[debut + k];
            tampon_[4 * k + 1] = std::uint8_t(e);
            tampon_[4 * k + 2] = std::uint8_t(e >> 8);
            tampon_[4 * k + 3] = std::uint8_t(e >> 16);
        }
        glTexSubImage2D(GL_TEXTURE_2D, 0, 0, y0, L, y1 - y0, GL_RGBA, GL_UNSIGNED_BYTE, tampon_.data());
        std::memcpy(miroir_.data() + debut, g_.c + debut, n);
        if (Etat) std::memcpy(miroirEtat_.data() + debut, etat_.data() + debut, n * sizeof(std::uint32_t));
    }

    void versGpu() {
        if (!gpu_ || gpuAJour_) return;
        const int L = g_.ligne, hp = g_.hp;
        glBindTexture(GL_TEXTURE_2D, cibles_[courante_].texture);
        if (!miroirValide_) {
            envoyerLignes(0, hp);
            miroirValide_ = true;
        } else {
            // La carte porte encore la grille du miroir : seules les lignes
            // que le CPU a changées depuis partent.
            auto change = [&](int y) {
                const std::size_t d = std::size_t(y) * L;
                return std::memcmp(g_.c + d, miroir_.data() + d, std::size_t(L)) != 0 ||
                       (Etat && std::memcmp(etat_.data() + d, miroirEtat_.data() + d, std::size_t(L) * sizeof(std::uint32_t)) != 0);
            };
            for (int y = 0; y < hp; ++y) {
                if (!change(y)) continue;
                int fin = y + 1;
                while (fin < hp && change(fin)) ++fin;
                envoyerLignes(y, fin);
                y = fin;
            }
        }
        gpuAJour_ = true;
    }

    // Demande une Session ouverte. Rend vrai si la grille vient d'être relue
    // (octets_ porte alors les drapeaux du dernier pas).
    bool versCpu() {
        if (!gpu_ || cpuAJour_) return false;
        const int L = g_.ligne, hp = g_.hp;
        const std::size_t n = std::size_t(L) * hp;
        if (Etat) {
            glBindFramebuffer(GL_FRAMEBUFFER, cibles_[courante_].cadre);
            glReadPixels(0, 0, L, hp, GL_RGBA, GL_UNSIGNED_BYTE, tampon_.data());
            for (std::size_t i = 0; i < n; ++i) {
                octets_[i] = tampon_[4 * i];
                etat_[i] = std::uint32_t(tampon_[4 * i + 1]) | std::uint32_t(tampon_[4 * i + 2]) << 8 |
                           std::uint32_t(tampon_[4 * i + 3]) << 16;
            }
            std::memcpy(miroirEtat_.data(), etat_.data(), n * sizeof(std::uint32_t));
        } else {
            // Quatre pixels par pixel relu : L est un multiple de 4.
            const auto& g = gpuCommun;
            glUseProgram(g.paquet);
            sbx::gpu::lier(g.paquet, "source", 0, cibles_[courante_].texture);
            sbx::gpu::dessiner(paquet_);
            glReadPixels(0, 0, L / 4, hp, GL_RGBA, GL_UNSIGNED_BYTE, octets_.data());
        }
        for (std::size_t i = 0; i < n; ++i) g_.c[i] = octets_[i] & 3u;
        std::memcpy(miroir_.data(), g_.c, n);
        miroirValide_ = true;
        cpuAJour_ = true;
        return true;
    }

    void relire() {
        if (!gpu_ || cpuAJour_) return;
        sbx::gpu::Session session;
        versCpu();
    }

    // Un pas de blocs sur la carte. Rend le nombre de cases où l'eau a pris la
    // place d'un grain, après avoir relu la grille et rempli leve_ et lignes_
    // comme blocs<true> ; 0 sans passe de surface ou si rien n'est soulevé.
    long blocsGpu(std::uint32_t sel, int phase) {
        const auto& g = gpuCommun;
        const int L = g_.ligne, hp = g_.hp;
        versGpu();
        glUseProgram(g.blocs);
        sbx::gpu::lier(g.blocs, "grille", 0, cibles_[courante_].texture);
        sbx::gpu::lier(g.blocs, "table", 1, g.table.texture);
        glUniform1i(g.uPhase, phase);
        glUniform1ui(g.uSel, sel);
        glUniform2i(g.uTaille, L, hp);
        sbx::gpu::dessiner(cibles_[1 - courante_]);
        courante_ = 1 - courante_;
        cpuAJour_ = false;
        // Sans passe du CPU à servir (surface, union, flux), rien n'est relu.
        if (!surface_ && niveau_ != N_UNION && niveau_ != N_FLUX) return 0;

        // Drapeaux du pas : deux réductions, puis quelques centaines de pixels relus.
        glUseProgram(g.reduire);
        sbx::gpu::lier(g.reduire, "source", 0, cibles_[courante_].texture);
        glUniform2i(g.uTailleReduire, L, hp);
        glUniform1i(g.uDecalage, 2);
        sbx::gpu::dessiner(reduites_[0]);
        sbx::gpu::lier(g.reduire, "source", 0, reduites_[0].texture);
        glUniform2i(g.uTailleReduire, reduites_[0].largeur, reduites_[0].hauteur);
        glUniform1i(g.uDecalage, 0);
        sbx::gpu::dessiner(reduites_[1]);
        const std::size_t nr = std::size_t(reduites_[1].largeur) * reduites_[1].hauteur;
        petit_.resize(nr * 4);
        glReadPixels(0, 0, reduites_[1].largeur, reduites_[1].hauteur, GL_RGBA, GL_UNSIGNED_BYTE, petit_.data());
        unsigned bits = 0;
        for (std::size_t i = 0; i < nr; ++i) bits |= petit_[4 * i];
        if (bits & 2u) calme_ = false;
        if (!surface_ || !(bits & 1u)) return 0;

        versCpu();
        long cas = 0;
        for (int y = 1; y < hp - 1; ++y) {
            const std::uint8_t* ligne = octets_.data() + std::size_t(y) * L;
            bool marque = false;
            for (int x = 1; x + 1 < L; ++x)
                if (ligne[x] & 4u) { leve_[std::size_t(y) * L + x] = 1; ++cas; marque = true; }
            if (marque) lignes_[y] = 1;
        }
        return cas;
    }

    // ---- tuiles actives (coordonnées de la grille en mémoire, bord compris) ----
    struct Changement { bool peutBouger, bouge, bordV, bordH, coin, marque; };

    void reveiller(int x, int y) {
        for (int phase = 0; phase < 2; ++phase) {
            const int tx = (x - ((x - phase) & 1)) / TUILE, ty = (y - ((y - phase) & 1)) / TUILE;
            actives_[phase][std::size_t(ty) * colonnes_ + tx] = 1;
        }
    }

    // Un déplacement réveille la même tuile dans l'autre phase, et la tuile
    // voisine si le bloc touche le bord que l'autre phase chevauche.
    void reveillerAutrePhase(int tx, int ty, int phase, const Changement& ch) {
        auto& autre = actives_[1 - phase];
        autre[std::size_t(ty) * colonnes_ + tx] = 1;
        const int d = 2 * phase - 1, vx = tx + d, vy = ty + d;
        const bool okX = ch.bordV && vx >= 0 && vx < colonnes_;
        const bool okY = ch.bordH && vy >= 0 && vy < rangees_;
        if (okX) autre[std::size_t(ty) * colonnes_ + vx] = 1;
        if (okY) autre[std::size_t(vy) * colonnes_ + tx] = 1;
        if (okX && okY && ch.coin) autre[std::size_t(vy) * colonnes_ + vx] = 1;
    }

    // ---- pas de blocs ----
    // Rend le nombre de cases où l'eau a pris la place d'un grain (0 sans marquage).
    template <bool Marquer>
    long blocs(std::uint32_t sel, int phase) {
        const int L = g_.ligne;
        std::uint8_t* const c = g_.c;
        std::uint8_t* const leve = leve_.data();
        std::uint8_t* const lignes = lignes_.data();
        std::uint32_t* const e = etat_.data();
        long cas = 0;
        int vertical = 0;
        // Un bloc : rend 0 (inerte), 1 (aurait pu bouger), 2 (a bougé).
        auto bloc = [=](std::uint8_t* l0, std::uint8_t* l1, int x, int y, long& n, int& marque, int& vert) -> int {
            const std::uint32_t s = l0[x] | l0[x + 1] << 2 | l1[x] << 4 | l1[x + 1] << 6;
            if (INERTE[s]) return 0;
            const std::uint32_t i = s << 4 | alea_bloc(sel, std::uint32_t(y * L + x));
            const std::uint32_t r = TABLE[i];
            if (Tuiles && r == s) return 1;
            l0[x] = r & 3; l0[x + 1] = (r >> 2) & 3;
            l1[x] = (r >> 4) & 3; l1[x + 1] = std::uint8_t(r >> 6);
            if (Etat) {
                const std::uint8_t p = PERMUTATION[i];
                if (p != IDENTITE) {
                    std::uint32_t* e0 = e + y * L + x;
                    const std::uint32_t v[4] = {e0[0], e0[1], e0[L], e0[L + 1]};
                    e0[0] = v[p & 3]; e0[1] = v[(p >> 2) & 3]; e0[L] = v[(p >> 4) & 3]; e0[L + 1] = v[p >> 6];
                }
            }
            const std::uint8_t mouvement = MOUVEMENT[i];
            vert |= mouvement;
            if (Marquer && (mouvement & M_LEVE)) {
                if (mouvement & 1u) { leve[y * L + x] = 1; ++n; }
                if (mouvement & 2u) { leve[y * L + x + 1] = 1; ++n; }
                marque = 1;
            }
            return 2;
        };
        if constexpr (!Tuiles) {
            const int hp = g_.hp;
#ifdef _OPENMP
            #pragma omp parallel for schedule(static) reduction(+:cas) reduction(|:vertical)
#endif
            for (int y = phase; y < hp - 1; y += 2) {
                std::uint8_t *l0 = c + y * L, *l1 = l0 + L;
                int marque = 0;
                for (int x = phase; x + 1 < L; x += 2) bloc(l0, l1, x, y, cas, marque, vertical);
                if (Marquer && marque) lignes[y] = 1;
            }
        } else {
            auto& actives = actives_[phase];
            const int nb = int(actives.size());
            const int w = g_.w, h = g_.h, colonnes = colonnes_;
            Changement* const changements = changements_.data();
            std::uint8_t* const act = actives.data();
#ifdef _OPENMP
            const int nbActives = int(std::count(actives.begin(), actives.end(), std::uint8_t(1)));
#endif
            int visitees = 0;
#ifdef _OPENMP
            #pragma omp parallel for schedule(dynamic, 4) if (nbActives >= 64) reduction(+:cas, visitees) reduction(|:vertical)
#endif
            for (int t = 0; t < nb; ++t) {
                Changement ch{};
                if (act[t]) {
                    const int gauche = (t % colonnes) * TUILE, haut = (t / colonnes) * TUILE;
                    // Au-delà de w ou de h, un bloc ne touche que le bord de roche.
                    const int droite = std::min(gauche + TUILE, w + 1), bas = std::min(haut + TUILE, h + 1);
                    const int bordX = gauche + phase * (TUILE - 1), bordY = haut + phase * (TUILE - 1);
                    int marque = 0;
                    for (int y = haut + phase; y < bas; y += 2) {
                        std::uint8_t *l0 = c + y * L, *l1 = l0 + L;
                        for (int x = gauche + phase; x < droite; x += 2) {
                            const int resultat = bloc(l0, l1, x, y, cas, marque, vertical);
                            if (!resultat) continue;
                            ch.peutBouger = true;
                            if (resultat == 2) {
                                ch.bouge = true;
                                ch.bordV |= x == bordX;
                                ch.bordH |= y == bordY;
                                ch.coin |= x == bordX && y == bordY;
                            }
                        }
                    }
                    ch.marque = marque != 0;
                    // Un bloc qui a bougé, ou aurait pu bouger avec un autre
                    // tirage, garde la tuile éveillée dans cette phase.
                    act[t] = ch.peutBouger;
                    ++visitees;
                }
                changements[t] = ch;
            }
            for (int t = 0; t < nb; ++t) {
                const Changement& ch = changements[t];
                if (ch.bouge) reveillerAutrePhase(t % colonnes, t / colonnes, phase, ch);
                if (ch.marque) {
                    const int haut = (t / colonnes) * TUILE;
                    for (int y = haut + phase; y < std::min(haut + TUILE, h + 1); y += 2) lignes[y] = 1;
                }
            }
            visitees_ = visitees;
        }
        if (vertical & M_VERTICAL) calme_ = false;
        return cas;
    }

    // ---- passe de surface (surface.h) : même ordre que placer_eau_soulevee,
    // avec l'état et le réveil des tuiles en plus ----
    void placerEauSoulevee(std::uint32_t pas) {
        const std::uint32_t sel = sel_surface(graine_, pas);
        const int L = g_.ligne, w = g_.w, h = g_.h;
        std::uint8_t* c0 = cellule(&g_, 0, 0);
        std::uint8_t* leve = leve_.data();
        // Relève les cas à traiter : l'eau soulevée qui n'a pas d'eau au-dessus
        // d'elle. Sous l'eau (grains qui coulent ou volent dans un bassin), il
        // n'y a rien à faire et ces cases ne comptent pas dans la limite.
        candidats_.clear();
        for (int y = 1; y <= h; ++y) {
            if (!lignes_[y]) continue;
            lignes_[y] = 0;
            std::uint8_t* l = leve + y * L;
            for (int x = 1; x <= w; ++x) {
                if (!(x & 7)) {
                    std::uint64_t mot;
                    while (x + 8 <= w && (std::memcpy(&mot, l + x, 8), mot == 0)) x += 8;
                }
                if (!l[x]) continue;
                l[x] = 0;
                if (g_.c[(y - 1) * L + x] != EAU) candidats_.push_back(y * L + x);
            }
        }
        if (long(candidats_.size()) * CAS_PAR_COLONNE > w) return;
        long budget = long(BUDGET_SURFACE) * w;
        for (const int cas : candidats_) {
            const int x = cas % L, y = cas / L;
            int haut;
            const int d = destination_eau_soulevee(c0, L, w, h, x - 1, y - 1, sel, &haut, &budget);
            if (d < 0) continue;
            // Rotation : l'eau va en d, le jet descend d'une case, l'air de d
            // prend la place du haut du jet.
            calme_ = false;
            gpuAJour_ = false;
            c0[d] = EAU;
            for (int r = y - 1; r > haut; --r) c0[r * L + x - 1] = SABLE;
            c0[haut * L + x - 1] = AIR;
            if (Etat) {
                std::uint32_t* e0 = etat_.data() + L + 1;
                const std::uint32_t eau = e0[(y - 1) * L + x - 1], air = e0[d];
                e0[d] = eau;
                for (int r = y - 1; r > haut; --r) e0[r * L + x - 1] = e0[(r - 1) * L + x - 1];
                e0[haut * L + x - 1] = air;
            }
            if (Tuiles) {
                for (int r = haut; r <= y - 1; ++r) reveiller(x, r + 1);
                reveiller(d % L + 1, d / L + 1);
            }
        }
    }

    // Un pixel d'eau et un pixel d'air échangent leur place, avec leur état.
    void echangerEauAir(int eau, int air) {
        gpuAJour_ = false;
        g_.c[eau] = AIR;
        g_.c[air] = EAU;
        if (Etat) std::swap(etat_[eau], etat_[air]);
        if (Tuiles) {
            const int L = g_.ligne;
            reveiller(eau % L, eau / L);
            reveiller(air % L, air / L);
        }
    }

    // ---- niveau « union » : nappes par union-find (pression.h) ----
    bool preparerUnion() {
        if (pressionPrete_) return true;
        if (!pression_init(&p_, &g_, UNION_PERIODE, UNION_DEBIT_DIV, sbx_fils())) {
            pression_libere(&p_);
            return false;
        }
        pressionPrete_ = true;
        if (Etat || Tuiles) {
            journal_.resize(std::size_t(2) * g_.ligne * g_.hp);
            p_.journal = journal_.data();
        }
        return true;
    }

    int passeUnion(std::uint32_t pas) {
        const int n = pas_pression(&p_, &g_, graine_, pas);
        deplaces_ += n;
        if (n) gpuAJour_ = false;
        if (!(Etat || Tuiles)) return n;
        const int L = g_.ligne;
        for (int k = 0; k < n; ++k) {
            const int de = journal_[2 * k], vers = journal_[2 * k + 1];
            if (Etat) std::swap(etat_[de], etat_[vers]);
            if (Tuiles) { reveiller(de % L, de / L); reveiller(vers % L, vers / L); }
        }
        return n;
    }

    // ---- niveau « flux » : flux par segments avec inertie (reprise de
    // implementations/flux-tuile/world.cpp sur la grille commune) ----
    struct Segment { int x0, x1, y; };

    void preparerFlux() {
        if (!visite_.empty()) return;
        const std::size_t n = mem_.size();
        visite_.assign(n, 0);
        vitesse_.assign(n, 0);
        marqueFlux_.assign(n, 0);
        instantane_.resize(n);
    }

    // L'eau déplacée de côté par la passe garde son élan quelques pas.
    void fluxLocal() {
        if (++tamponFlux_ == 0) {
            std::fill(marqueFlux_.begin(), marqueFlux_.end(), 0);
            ++tamponFlux_;
        }
        suivantFlux_.clear();
        const int L = g_.ligne;
        const std::uint8_t* c = g_.c;
        for (const int cell : fileFlux_) {
            const int v = vitesse_[cell];
            if (!v || c[cell] != EAU) continue;
            vitesse_[cell] = 0;
            const int direction = v > 0 ? 1 : -1;
            const int cible = cell + direction;
            const std::uint8_t la = c[cible];
            if (la == AIR) {
                if (c[cible + L] == AIR) continue;
                echangerEauAir(cell, cible);
                calme_ = false;
            } else if (la != EAU) continue;
            const int reste = v - direction;
            if (reste) {
                vitesse_[cible] = std::int8_t(reste);
                if (marqueFlux_[cible] != tamponFlux_) {
                    marqueFlux_[cible] = tamponFlux_;
                    suivantFlux_.push_back(cible);
                }
            }
        }
        fileFlux_.swap(suivantFlux_);
    }

    // Dans chaque nappe d'eau connexe (4 voisins) qui contient un segment d'au
    // moins FLUX_SEGMENT_MIN pixels, déplace l'eau des surfaces hautes vers les
    // surfaces plus basses. Les nappes sont relevées sur la grille telle qu'elle
    // était au début de la passe.
    void passeFlux() {
        const int L = g_.ligne, w = g_.w, h = g_.h;
        std::memcpy(instantane_.data(), g_.c, instantane_.size());
        const std::uint8_t* m = instantane_.data();
        if (++tamponVisite_ == 0) {
            std::fill(visite_.begin(), visite_.end(), 0);
            ++tamponVisite_;
        }
        const std::uint8_t tampon = tamponVisite_;
        std::uint8_t* vu = visite_.data();
        derniersTransferts_ = 0;

        auto ajouter = [&](int x, int y) {
            const int ligne = y * L;
            int gauche = x, droite = x + 1;
            while (m[ligne + gauche - 1] == EAU && vu[ligne + gauche - 1] != tampon) --gauche;
            while (m[ligne + droite] == EAU && vu[ligne + droite] != tampon) ++droite;
            for (int k = gauche; k < droite; ++k) {
                const int cell = ligne + k;
                vu[cell] = tampon;
                if (y == 1 || m[cell - L] == AIR) {
                    sources_.push_back(cell);
                    if (y > 1) destinations_.push_back(cell - L);
                }
            }
            segments_.push_back({gauche, droite, y});
            return droite;
        };

        for (int y = 1; y <= h; ++y) {
            const int ligne = y * L;
            for (int x = 1; x <= w;) {
                if (m[ligne + x] != EAU || vu[ligne + x] == tampon) { ++x; continue; }
                int fin = x + 1;
                while (m[ligne + fin] == EAU && vu[ligne + fin] != tampon) ++fin;
                if (fin - x < FLUX_SEGMENT_MIN) { x = fin; continue; }

                segments_.clear();
                sources_.clear();
                destinations_.clear();
                ajouter(x, y);
                for (std::size_t k = 0; k < segments_.size(); ++k) {
                    const Segment s = segments_[k];
                    for (int d = -1; d <= 1; d += 2) {
                        const int vy = s.y + d;
                        if (vy < 1 || vy > h) continue;
                        const int vl = vy * L;
                        for (int vx = s.x0; vx < s.x1;) {
                            if (m[vl + vx] == EAU && vu[vl + vx] != tampon) vx = ajouter(vx, vy);
                            else ++vx;
                        }
                    }
                }

                std::sort(sources_.begin(), sources_.end());
                std::sort(destinations_.begin(), destinations_.end(), std::greater<int>{});
                int budget = std::max(1, int(sources_.size()) * FLUX_PERIODE_ACTIVE / FLUX_DEBIT_DIV);
                for (std::size_t i = 0, j = 0; i < sources_.size() && j < destinations_.size() && budget > 0;) {
                    const int de = sources_[i++], vers = destinations_[j++];
                    if (vers / L <= de / L) break;
                    if (g_.c[de] != EAU || g_.c[vers] != AIR) continue;
                    echangerEauAir(de, vers);
                    const int horizontal = vers % L - de % L;
                    if (horizontal) {
                        vitesse_[vers] = std::int8_t(horizontal > 0 ? FLUX_INERTIE : -FLUX_INERTIE);
                        fileFlux_.push_back(vers);
                    }
                    --budget;
                    ++derniersTransferts_;
                }
                x = fin;
            }
        }
        transferts_ += static_cast<unsigned long long>(derniersTransferts_);
    }

    bool gpu_ = false, gpuDemande_ = false, cpuAJour_ = true, gpuAJour_ = false;
    int courante_ = 0;
    bool miroirValide_ = false;
    sbx::gpu::Cible cibles_[2], reduites_[2], paquet_;
    std::vector<std::uint8_t> tampon_, petit_, octets_, miroir_;
    std::vector<std::uint32_t> miroirEtat_;

    // Niveau « local » : champ et jetons, en mémoire ou sur la carte.
    sbx::noyau::Champ aux_;
    bool auxSurCarte_ = false;
    long transit_ = 0;
    std::vector<int> changementsLocal_;

    grille g_{};
    std::vector<std::uint8_t> mem_, leve_, lignes_;
    std::vector<std::uint32_t> etat_;
    std::uint32_t graine_ = 1, pas_ = 0;
    bool surface_ = true;
    int niveau_ = N_AUCUN;
    // Vrai tant que la dernière passe de mise à niveau n'a rien déplacé et que,
    // depuis, aucun pixel n'a changé de ligne (règle, passe de surface, élan du
    // flux, pinceau). Des pixels de surface qui filent à plat ne le remettent pas à faux.
    bool calme_ = false;
    std::uint32_t dernierePasse_ = 0;

    int colonnes_ = 0, rangees_ = 0, visitees_ = 0;
    std::array<std::vector<std::uint8_t>, 2> actives_;
    std::vector<Changement> changements_;

    pression p_{};
    bool pressionPrete_ = false;
    std::vector<std::int32_t> journal_;
    long deplaces_ = 0;

    std::vector<Segment> segments_;
    std::vector<int> sources_, destinations_, fileFlux_, suivantFlux_, candidats_;
    std::vector<std::uint8_t> visite_, marqueFlux_, instantane_;
    std::vector<std::int8_t> vitesse_;
    std::uint8_t tamponVisite_ = 0, tamponFlux_ = 0;
    int compteFlux_ = FLUX_PERIODE_ACTIVE, derniersTransferts_ = 0;
    unsigned long long transferts_ = 0;
};

// ---- interface SbxMoteur ----
const char* const NON_OUI[] = {"non", "oui"};
const char* const L_ETAT[] = {"SANS", "AVEC"};
const char* const L_NON_OUI[] = {"NON", "OUI"};
const char* const NIVEAUX[] = {"aucun", "union", "flux", "local"};
const char* const L_NIVEAUX[] = {"AUCUN", "UNION-FIND", "FLUX", "LOCAL"};
const char* const L_GPU[] = {"NON", "OUI"};
const SbxReglage REGLAGES[NB_REGLAGES] = {
    {"gpu", "GPU", 2, NON_OUI, L_GPU, 1},
    {"etat", "ETAT LOCAL", 2, NON_OUI, L_ETAT, 0},
    {"tuiles", "TUILES ACTIVES", 2, NON_OUI, L_NON_OUI, 0},
    {"surface", "PASSE DE SURFACE", 2, NON_OUI, L_NON_OUI, 1},
    {"niveau", "MISE A NIVEAU", NB_NIVEAUX, NIVEAUX, L_NIVEAUX, 1},
};
//                              gpu état tuiles surface niveau
const int V_CLAUDE_MARGOLUS[] = {0, 0, 0, 1, N_UNION};
const int V_CPP_MARGOLUS_ETAT[] = {0, 1, 1, 1, N_UNION};
const int V_CPP_FLUX_TUILE[] = {0, 1, 1, 1, N_FLUX};
const int V_CLAUDE_PRESSION[] = {0, 0, 0, 0, N_UNION};
const SbxPrereglage PREREGLAGES[] = {
    {"cpp-margolus-etat", "C++ MARGOLUS ETAT", V_CPP_MARGOLUS_ETAT},
    {"cpp-flux-tuile", "C++ FLUX TUILE", V_CPP_FLUX_TUILE},
    {"claude-margolus", "CLAUDE MARGOLUS", V_CLAUDE_MARGOLUS},
    {"claude-pression", "CLAUDE PRESSION", V_CLAUDE_PRESSION},
};

void* creer(const SbxScene* s, const int* valeurs) {
    construireTables();
    if (!tablesValides) return nullptr;
    if (!valeurs) valeurs = PREREGLAGES[0].valeurs;
    for (int i = 0; i < NB_REGLAGES; ++i)
        if (valeurs[i] < 0 || valeurs[i] >= REGLAGES[i].nb_valeurs) return nullptr;
    Monde* m = nullptr;
    try {
        if (valeurs[R_ETAT]) m = valeurs[R_TUILES] ? static_cast<Monde*>(new Coeur<true, true>) : new Coeur<true, false>;
        else m = valeurs[R_TUILES] ? static_cast<Monde*>(new Coeur<false, true>) : new Coeur<false, false>;
        if (m->initialiser(*s, valeurs)) return m;
    } catch (const std::bad_alloc&) {
    }
    delete m;
    return nullptr;
}
void detruire(void* p) { delete static_cast<Monde*>(p); }
void avancer(void* p, int n) { static_cast<Monde*>(p)->avancer(n); }
void deposer(void* p, int x, int y, int r, int m) { static_cast<Monde*>(p)->deposer(x, y, r, m); }
void materiaux(void* p, std::uint8_t* o) { static_cast<Monde*>(p)->materiaux(o); }
int inspecter(void* p, int x, int y, SbxPixel* px) { return static_cast<Monde*>(p)->inspecter(x, y, px); }
void statistique(void* p, char* t, int n) { static_cast<Monde*>(p)->statistique(t, n); }
int reglage(void* p, int i, int v) { return static_cast<Monde*>(p)->reglage(i, v); }
std::int64_t masseEau(void* p) { return static_cast<Monde*>(p)->masseEau(); }

} // namespace

extern "C" const SbxMoteur sbx_moteur_margolus = {
    "margolus", "MARGOLUS", SBX_ETAT_LOCAL | SBX_DETERMINISTE, SBX_TOUS_MATERIAUX,
    SBX_BIT(SBX_EAU) | SBX_BIT(SBX_SABLE),
    NB_REGLAGES, REGLAGES, int(sizeof PREREGLAGES / sizeof PREREGLAGES[0]), PREREGLAGES,
    "union : periode 4, debit 1/8 ; flux : periode 8 (32 sans transfert), debit 1/8, segment 16, inertie 3 ; passes suspendues au repos (surete : 64 pas) ; local : retrait 2/16 par ligne d'ecart, un pas sur deux",
    creer, detruire, avancer, deposer, materiaux, inspecter, statistique, reglage, masseEau
};
