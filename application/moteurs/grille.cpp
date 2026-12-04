// Moteur « grille » : eau calculée sur une grille (vitesses et pression), sable en blocs de Margolus.
//
// L'eau est un fluide incompressible à surface libre, à la manière de « Stable
// Fluids » (Stam, 1999) : les vitesses sont portées par les faces des mailles
// (grille MAC), transportées par le courant (semi-lagrangien), puis corrigées
// par une pression calculée par itérations (sur-relaxation rouge-noir, la
// variante de Jacobi qui converge assez vite) pour que l'eau ne se comprime pas. Chaque maille porte une quantité d'eau, déplacée de maille en
// maille par un schéma donneur-accepteur : ce qui sort d'une maille entre dans
// sa voisine. C'est la pression qui met l'eau à niveau. Le sable reste un
// automate par blocs de 2 × 2 ; la roche et le sable sont des parois pour l'eau.
//
// Toutes les passes sont écrites une seule fois (grille.inc) pour le CPU et la
// carte graphique, en entiers : même grille des deux côtés, eau conservée à
// l'unité près (1 024 unités par maille pleine).
//
// Réglages :
//   gpu          non / oui       à chaud   passes calculées par la carte graphique
//   pression     10 / 20 / 40    à chaud   itérations de pression par pas
#include "noyau.hpp"

#include <cstdio>
#include <cstring>
#include <new>

namespace {

using namespace sbx::noyau;

enum { R_GPU, R_PRESSION, NB_REGLAGES };
const int ITERATIONS[] = {10, 20, 40};
const int GRAVITE = 24;  // 1/1024 de maille par pas², appliquée aux faces sous de l'eau
const int AMORTI = 6;   // les vitesses perdent 1/64 par pas
const int OMEGA = 470;  // sur-relaxation de la pression : 470/256 = 1,84
const int UNITE = 1024;  // eau d'une maille pleine

struct Noyau {
    isampler2D M, V, P;
    ivec2 taille, centre;
    int gravite = GRAVITE, amorti = AMORTI, omega = OMEGA, damier = 0, axe = 0, phase = 0, rayon = 0, depot = 0;
    uint sel = 0;
#define SBX_NOYAU(...) __VA_ARGS__
#include "grille.inc"
#undef SBX_NOYAU
};

const char* const TEXTE =
#define SBX_NOYAU(...) #__VA_ARGS__
#include "grille.inc"
#undef SBX_NOYAU
    ;
const char* const DECLARATIONS =
    "uniform isampler2D M; uniform isampler2D V; uniform isampler2D P; uniform ivec2 taille; uniform ivec2 centre;"
    "uniform int gravite; uniform int amorti; uniform int omega; uniform int damier; uniform int axe; uniform int phase; uniform int rayon; uniform int depot; uniform uint sel;";

enum { P_VITESSES, P_SECOND, P_JACOBI, P_PROJECTION, P_TRANSPORT, P_SABLE, P_DEPOT, P_IMAGE, NB_PASSES };
const char* const FONCTIONS[NB_PASSES] = {"passeVitesses", "passeSecondMembre", "passePression", "passeProjection",
                                          "passeTransport", "passeSable", "passeDepot", "passeImage"};
struct Programmes {
    bool essaye = false, ok = false;
    GLuint p[NB_PASSES] = {};
} programmes;

bool preparerProgrammes() {
    auto& g = programmes;
    if (g.essaye) return g.ok;
    g.essaye = true;
    g.ok = true;
    for (int i = 0; i < NB_PASSES; ++i) g.ok &= (g.p[i] = compilerPasse(DECLARATIONS, TEXTE, FONCTIONS[i], i == P_IMAGE ? OCTETS : ENTIERS)) != 0;
    return g.ok;
}

std::uint32_t hacher(std::uint32_t x) {
    x ^= x >> 16; x *= 0x7feb352du;
    x ^= x >> 15; x *= 0x846ca68bu;
    x ^= x >> 16;
    return x;
}

class Monde {
public:
    ~Monde() { couperGpu(false); }

    bool initialiser(const SbxScene& s, const int* v) {
        static const int defaut[NB_REGLAGES] = {0, 1};
        if (!v) v = defaut;
        if (v[R_GPU] < 0 || v[R_GPU] > 1 || v[R_PRESSION] < 0 || v[R_PRESSION] > 2) return false;
        w_ = s.largeur; h_ = s.hauteur;
        graine_ = s.graine;
        m_.creer(w_, h_);
        v_.creer(w_, h_);
        p_.creer(w_, h_);
        for (std::size_t i = 0; i < m_.lu.size(); ++i) {
            const int m = s.materiaux[i] & 3;
            m_.lu[i] = ivec4(m >= SBX_SABLE ? m : 0, m == SBX_EAU ? UNITE : 0, 0, 0);
        }
        omega_ = OMEGA;
        // Pression de départ : celle de l'eau au repos (poids de l'eau au-dessus),
        // pour qu'un bassin calme le reste dès le premier pas.
        for (int x = 0; x < w_; ++x) {
            int dessus = 0;
            for (int y = 0; y < h_; ++y) {
                const std::size_t i = std::size_t(y) * w_ + x;
                if ((s.materiaux[i] & 3) != SBX_EAU) { dessus = 0; continue; }
                p_.lu[i] = ivec4(dessus * GRAVITE * 16, 0, 1, 0);
                ++dessus;
            }
        }
        image_.resize(m_.lu.size() * 4);
        pression_ = v[R_PRESSION];
        demande_ = v[R_GPU] != 0;
        if (demande_) activerGpu();
        return true;
    }

    void avancer(int n) {
        sbx::gpu::Session session;
        for (int i = 0; i < n; ++i, ++pas_) {
            passe(P_VITESSES, v_);
            passe(P_SECOND, p_);
            for (int k = 0; k < 2 * ITERATIONS[pression_]; ++k) { couleur_ = k & 1; passe(P_JACOBI, p_); }
            passe(P_PROJECTION, v_);
            axe_ = int(pas_ & 1);
            passe(P_TRANSPORT, m_);
            axe_ = 1 - axe_;
            passe(P_TRANSPORT, m_);
            phase_ = (pas_ & 1) ? 3 : 0;
            sel_ = hacher(std::uint32_t(pas_) * 2654435761u ^ graine_);
            passe(P_SABLE, m_);
        }
        if (gpu_) glFinish();
        imageAJour_ = false;
    }

    void deposer(int x, int y, int r, int m) {
        if (m != SBX_EAU && m != SBX_SABLE) return;
        centre_ = ivec2(x, y);
        rayon_ = r;
        depot_ = m;
        sbx::gpu::Session session;
        passe(P_DEPOT, m_);
        imageAJour_ = false;
    }

    void materiaux(std::uint8_t* sortie) {
        const std::size_t n = m_.lu.size();
        if (gpu_) {
            if (!imageAJour_) {
                sbx::gpu::Session session;
                glUseProgram(programmes.p[P_IMAGE]);
                uniformes(programmes.p[P_IMAGE]);
                sbx::gpu::dessiner(image8_);
                sbx::gpu::relire(image8_, image_.data());
                imageAJour_ = true;
            }
            for (std::size_t i = 0; i < n; ++i) sortie[i] = image_[4 * i];
            return;
        }
        for (std::size_t i = 0; i < n; ++i) {
            const ivec4& c = m_.lu[i];
            sortie[i] = std::uint8_t(c.x ? c.x : c.y >= UNITE / 2 ? SBX_EAU : SBX_AIR);
        }
    }

    int inspecter(int x, int y, SbxPixel* px) {
        if (x < 0 || y < 0 || x >= w_ || y >= h_) return 0;
        relire();
        const ivec4 c = m_.lu[std::size_t(y) * w_ + x];
        px->materiau = std::uint8_t(c.x ? c.x : c.y >= UNITE / 2 ? SBX_EAU : SBX_AIR);
        px->a_etat = 0; px->temperature = 0; px->humidite = 0;
        return 1;
    }

    std::int64_t eau() {
        relire();
        std::int64_t e = 0;
        for (const ivec4& c : m_.lu) e += c.y;
        return e;
    }

    void statistique(char* t, int n) {
        if (demande_) std::snprintf(t, std::size_t(n), "%s", gpu_ ? sbx::gpu::description() : sbx::gpu::disponible() ? "GPU REFUSE" : sbx::gpu::description());
        else std::snprintf(t, std::size_t(n), "EAU %lld", static_cast<long long>(eau() / UNITE));
    }

    int reglage(int i, int v) {
        switch (i) {
        case R_GPU:
            if (v == 1 && !gpu_) { demande_ = true; activerGpu(); }
            else if (v == 0) { demande_ = false; couperGpu(true); }
            return gpu_;
        case R_PRESSION: if (v >= 0 && v <= 2) pression_ = v; return pression_;
        }
        return -1;
    }

private:
    Noyau noyau() const {
        Noyau k;
        k.M = m_.cpu(); k.V = v_.cpu(); k.P = p_.cpu();
        k.taille = ivec2(w_, h_);
        k.centre = centre_; k.rayon = rayon_; k.depot = depot_;
        k.axe = axe_; k.phase = phase_; k.sel = sel_; k.omega = omega_; k.damier = couleur_; k.amorti = AMORTI;
        return k;
    }
    void uniformes(GLuint p) {
        sbx::gpu::lier(p, "M", 0, m_.texture());
        sbx::gpu::lier(p, "V", 1, v_.texture());
        sbx::gpu::lier(p, "P", 2, p_.texture());
        glUniform2i(glGetUniformLocation(p, "taille"), w_, h_);
        glUniform2i(glGetUniformLocation(p, "centre"), centre_.x, centre_.y);
        glUniform1i(glGetUniformLocation(p, "gravite"), GRAVITE);
        glUniform1i(glGetUniformLocation(p, "amorti"), AMORTI);
        glUniform1i(glGetUniformLocation(p, "omega"), omega_);
        glUniform1i(glGetUniformLocation(p, "damier"), couleur_);
        glUniform1i(glGetUniformLocation(p, "axe"), axe_);
        glUniform1i(glGetUniformLocation(p, "phase"), phase_);
        glUniform1i(glGetUniformLocation(p, "rayon"), rayon_);
        glUniform1i(glGetUniformLocation(p, "depot"), depot_);
        glUniform1ui(glGetUniformLocation(p, "sel"), sel_);
    }
    // Une passe, écrite dans `sortie`, sur la carte ou sur le CPU.
    void passe(int laquelle, Champ& sortie) {
        if (gpu_) {
            const GLuint p = programmes.p[laquelle];
            glUseProgram(p);
            uniformes(p);
            sbx::gpu::dessiner(sortie.cibles[1 - sortie.courante]);
            sortie.echanger(true);
            cpuAJour_ = false;
            return;
        }
        Noyau k = noyau();
        switch (laquelle) {
        case P_VITESSES: passer(sortie, [&](ivec2 p) { return k.passeVitesses(p); }); break;
        case P_SECOND: passer(sortie, [&](ivec2 p) { return k.passeSecondMembre(p); }); break;
        case P_JACOBI: passer(sortie, [&](ivec2 p) { return k.passePression(p); }); break;
        case P_PROJECTION: passer(sortie, [&](ivec2 p) { return k.passeProjection(p); }); break;
        case P_TRANSPORT: passer(sortie, [&](ivec2 p) { return k.passeTransport(p); }); break;
        case P_SABLE: passer(sortie, [&](ivec2 p) { return k.passeSable(p); }); break;
        case P_DEPOT: passer(sortie, [&](ivec2 p) { return k.passeDepot(p); }); break;
        }
        sortie.echanger(false);
    }
    void activerGpu() {
        if (gpu_ || !sbx::gpu::disponible()) return;
        sbx::gpu::Session session;
        if (!preparerProgrammes()) return;
        if (!m_.creerGpu() || !v_.creerGpu() || !p_.creerGpu() || !sbx::gpu::creerCible(image8_, w_, h_, sbx::gpu::OCTETS4)) {
            m_.detruireGpu(); v_.detruireGpu(); p_.detruireGpu(); sbx::gpu::detruireCible(image8_);
            return;
        }
        m_.versGpu(); v_.versGpu(); p_.versGpu();
        gpu_ = true;
        cpuAJour_ = true;
        imageAJour_ = false;
    }
    void couperGpu(bool garder) {
        if (!gpu_) return;
        sbx::gpu::Session session;
        if (garder) { m_.versCpu(); v_.versCpu(); p_.versCpu(); }
        m_.detruireGpu(); v_.detruireGpu(); p_.detruireGpu(); sbx::gpu::detruireCible(image8_);
        gpu_ = false;
    }
    void relire() {
        if (!gpu_ || cpuAJour_) return;
        sbx::gpu::Session session;
        m_.versCpu();
        cpuAJour_ = true;
    }

    int w_ = 0, h_ = 0, omega_ = 256, couleur_ = 0, pression_ = 1, rayon_ = 0, depot_ = 0, axe_ = 0, phase_ = 0;
    std::uint32_t graine_ = 1, sel_ = 0;
    long pas_ = 0;
    ivec2 centre_;
    Champ m_, v_, p_;
    bool gpu_ = false, demande_ = false, cpuAJour_ = true, imageAJour_ = false;
    sbx::gpu::Cible image8_;
    std::vector<std::uint8_t> image_;
};

Monde* monde(void* p) { return static_cast<Monde*>(p); }
void* creer(const SbxScene* s, const int* v) {
    Monde* m = nullptr;
    try {
        m = new Monde;
        if (!m->initialiser(*s, v)) { delete m; return nullptr; }
    } catch (const std::bad_alloc&) { delete m; return nullptr; }
    return m;
}
void detruire(void* p) { delete monde(p); }
void avancer(void* p, int n) { monde(p)->avancer(n); }
void deposer(void* p, int x, int y, int r, int m) { monde(p)->deposer(x, y, r, m); }
void materiaux(void* p, std::uint8_t* s) { monde(p)->materiaux(s); }
int inspecter(void* p, int x, int y, SbxPixel* px) { return monde(p)->inspecter(x, y, px); }
void statistique(void* p, char* t, int n) { monde(p)->statistique(t, n); }
int reglage(void* p, int i, int v) { return monde(p)->reglage(i, v); }
std::int64_t masseEau(void* p) { return monde(p)->eau(); }

const char* const NON_OUI[] = {"non", "oui"};
const char* const L_NON_OUI[] = {"NON", "OUI"};
const char* const V_PRESSION[] = {"10", "20", "40"};
const SbxReglage REGLAGES[] = {
    {"gpu", "GPU", 2, NON_OUI, L_NON_OUI, 1},
    {"pression", "ITERATIONS DE PRESSION", 3, V_PRESSION, V_PRESSION, 1},
};
const int V_DEFAUT[] = {0, 1};
const SbxPrereglage PREREGLAGES[] = {{"grille-fluide", "FLUIDE SUR GRILLE", V_DEFAUT}};

} // namespace

extern "C" const SbxMoteur sbx_moteur_grille = {
    "grille", "GRILLE", SBX_DETERMINISTE, SBX_TOUS_MATERIAUX,
    SBX_BIT(SBX_EAU) | SBX_BIT(SBX_SABLE), NB_REGLAGES, REGLAGES, 1, PREREGLAGES,
    "grille MAC ; 1024 unites d eau par maille ; gravite 24/1024 ; vitesse max 960/1024 ; pression : 10, 20 ou 40 iterations rouge-noir, omega 470/256 ; amorti 1/64",
    creer, detruire, avancer, deposer, materiaux, inspecter, statistique, reglage, masseEau
};
