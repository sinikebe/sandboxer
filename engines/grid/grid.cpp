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
// Réglage :
//   gpu          non / oui       à chaud   passes calculées par la carte graphique
#include "chaleur_pores.hpp"
#include "appuis.hpp"
#include <string>
#include "sillage_pixels.hpp"
#include "volumes_cellules.h"

#include <cstdio>
#include <cstring>
#include <new>

namespace {

using namespace sbx::noyau;

constexpr int MASSE_GRAIN_SEC = 2560;  // masse dans les unités du stock d’eau
enum { R_GPU, NB_REGLAGES };
// Pression : CYCLES fois par pas, une itération fine, une correction sur NIVEAUX
// grilles de plus en plus grossières (cycle en V), une itération fine. Avec un
// seul cycle la pression suit l'eau avec un pas de retard : une eau remuée
// rebondit sans fin et reste détendue (niveau trop haut d'un pixel et plus
// autour d'un corps immergé). Itérations de chaque
// niveau : LISSAGE_DESCENTE avant de passer au suivant, LISSAGE_FOND sur le
// plus grossier, LISSAGE_MONTEE après avoir reçu sa correction.
const int NIVEAUX = 4;
const int CYCLES = 2;
const int LISSAGE_FIN = 1, LISSAGE_DESCENTE = 1, LISSAGE_FOND = 8, LISSAGE_MONTEE = 2;
const int GRAVITE = 24;  // 1/1024 de maille par pas², appliquée aux faces sous de l'eau
const int AMORTI = 6;   // les vitesses perdent 1/64 par pas
static_assert(LISSAGE_MONTEE >= 1, "la passe de la carte qui prolonge fait aussi une iteration");
static_assert(LISSAGE_DESCENTE >= 1 && LISSAGE_FOND >= 1, "la premiere iteration d un niveau met sa correction a zero sur la carte");
const int OMEGA = 256;  // relaxation de la pression sur la grille fine : 256/256, Gauss-Seidel simple
const int UNITE = 1024;  // eau d'une maille pleine

struct Noyau {
    isampler2D M, V, P, CX, CS, GX;
    ivec2 taille, centre, tailleC;
    int gravite = GRAVITE, amorti = AMORTI, omega = OMEGA, damier = 0, axe = 0, phase = 0, rayon = 0, depot = 0, prolonge = 0, neuf = 0;
    uint sel = 0;
#define SBX_NOYAU(...) __VA_ARGS__
#include "../gpu/pores.inc"
#include "grille.inc"
#undef SBX_NOYAU
};

const char* const TEXTE =
#define SBX_NOYAU(...) #__VA_ARGS__
#include "../gpu/pores.inc"
#include "grille.inc"
#undef SBX_NOYAU
    ;
const char* const DECLARATIONS =
    "uniform isampler2D E; uniform isampler2D M; uniform isampler2D V; uniform isampler2D P; uniform isampler2D CX; uniform isampler2D CS; uniform isampler2D GX;"
    "uniform ivec2 taille; uniform ivec2 centre; uniform ivec2 tailleC;"
    "uniform int gravite; uniform int amorti; uniform int omega; uniform int damier; uniform int axe; uniform int phase; uniform int rayon; uniform int depot; uniform int prolonge; uniform int neuf; uniform uint sel;";

enum { P_VITESSES, P_SECOND, P_JACOBI, P_PROJECTION, P_TRANSPORT, P_SABLE, P_DEPOT, P_IMAGE,
       P_RESTREINDRE_FIN, P_RESTREINDRE, P_LISSER_DEUX, P_PROLONGER_FIN_DAMIER0, P_PORES, P_CHALEUR, P_CHALEUR_APPUIS, P_VOL, P_ENERGIE_VOL, NB_PASSES };
const char* const FONCTIONS[NB_PASSES] = {"passeVitesses", "passeSecondMembre", "passePression", "passeProjection",
                                          "passeTransport", "passeSable", "passeDepot", "passeImage",
                                          "passeRestreindreFin", "passeRestreindre", "passeLisserDeux", "passeProlongerFinDamier0", "passePores", "passeChaleur", "passeChaleurAppuis", "passeVol", "passeChaleur"};
// Emplacements des uniformes, demandés une fois par programme (les redemander
// à chaque passe coûte sur les pilotes de téléphone).
enum { U_TAILLE_C, U_TAILLE, U_CENTRE, U_GRAVITE, U_AMORTI, U_OMEGA, U_DAMIER, U_AXE, U_PHASE, U_RAYON, U_DEPOT, U_PROLONGE, U_NEUF, U_SEL, NB_UNIFORMES };
const char* const UNIFORMES[NB_UNIFORMES] = {"tailleC", "taille", "centre", "gravite", "amorti", "omega", "damier", "axe", "phase", "rayon", "depot", "prolonge", "neuf", "sel"};
const int NB_TEXTURES = 7;
const char* const TEXTURES[NB_TEXTURES] = {"M", "V", "P", "CX", "CS", "GX", "E"};
struct Programmes {
    bool essaye = false, ok = false;
    GLuint p[NB_PASSES] = {};
    GLint u[NB_PASSES][NB_UNIFORMES] = {};
} programmes;

bool preparerProgrammes() {
    auto& g = programmes;
    if (g.essaye) return g.ok;
    g.essaye = true;
    g.ok = true;
    const std::string thermique = std::string(TEXTE) + REDUIRE_CHALEUR;
    const std::string vol = std::string(TEXTE) + "\n#define energieAuPixel energieVol\n" + REDUIRE_CHALEUR;
    const std::string appuis = std::string(TEXTE) + TRANSPORT_CHALEUR_APPUIS;
    for (int i = 0; i < NB_PASSES; ++i) {
        g.ok &= (g.p[i] = compilerPasse(DECLARATIONS, i == P_CHALEUR ? thermique.c_str() : i == P_ENERGIE_VOL ? vol.c_str() : i == P_CHALEUR_APPUIS ? appuis.c_str() : TEXTE, FONCTIONS[i], i == P_IMAGE ? OCTETS : ENTIERS)) != 0;
        if (!g.p[i]) continue;
        glUseProgram(g.p[i]);
        for (int k = 0; k < NB_UNIFORMES; ++k) g.u[i][k] = glGetUniformLocation(g.p[i], UNIFORMES[k]);
        // Chaque texture garde la même unité dans toutes les passes.
        for (int k = 0; k < NB_TEXTURES; ++k) glUniform1i(glGetUniformLocation(g.p[i], TEXTURES[k]), k);
    }
    return g.ok;
}

std::uint32_t hacher(std::uint32_t x) {
    x ^= x >> 16; x *= 0x7feb352du;
    x ^= x >> 15; x *= ~0x7b935974u;
    x ^= x >> 16;
    return x;
}

class Monde {
public:
    ~Monde() { couperGpu(false); sbx_liberer_volumes(volumes_); }

    bool initialiser(const SbxScene& s, const int* v) {
        static const int defaut[NB_REGLAGES] = {0};
        if (!v) v = defaut;
        if (v[R_GPU] < 0 || v[R_GPU] > 1) return false;
        w_ = s.largeur; h_ = s.hauteur;
        empreintes_ = (s.interactions & SBX_EMPREINTES) != 0;
        if (empreintes_) chaleurAppuis_.creer(s, MASSE_GRAIN_SEC);
        absorption_ = (s.interactions & SBX_ABSORPTION) != 0;
        if (absorption_) { chaleur_.creer(w_, h_); transport_.creer(w_, h_); }
        graine_ = s.graine;
        m_.creer(w_, h_);
        v_.creer(w_, h_);
        p_.creer(w_, h_);
        for (int l = 0, lw = w_, lh = h_; l < NIVEAUX; ++l) {
            lw = (lw + 1) / 2; lh = (lh + 1) / 2;
            nx_[l].creer(lw, lh);
            ns_[l].creer(lw, lh);
        }
        brut_.creer(w_, h_, false); zone_.creer(w_, h_, false); calcul_.creer(w_, h_, false);
        precedente_.creer(w_, h_, true);
        for (std::size_t i = 0; i < m_.lu.size(); ++i) {
            const int m = s.materiaux[i] & 3;
            avecSable_ |= m == SBX_SABLE; avecEau_ |= m == SBX_EAU;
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
                const int pr = dessus * GRAVITE * 16;
                p_.lu[i] = ivec4(pr & 32767, 0, 1, pr >> 15);  // comme enPression du noyau
                ++dessus;
            }
        }
        image_.resize(m_.lu.size() * 4);
        demande_ = v[R_GPU] != 0;
        if (demande_) activerGpu();
        return true;
    }

    void avancer(int n) {
        sbx::gpu::Session session;
        for (int i = 0; i < n; ++i, ++pas_) {
            if (absorption_ && avecSable_ && avecEau_) {
                phase_ = int(pas_ & 3);
                if (gpu_) {
                    passe(P_CHALEUR, chaleur_.totaux);
                    passe(P_PORES, m_);
                } else {
                    Noyau k = noyau();
                    chaleur_.appliquer(m_, [&](ivec2 p) { return k.effetPores(p); });
                }
            }
            if (!gpu_) {
                pasCpu();
                if (absorption_ && avecSable_ && avecEau_) {
                    auto k=noyau();
                    transport_.appliquer(m_,[&](ivec2 p) { return k.effetVol(p); });
                }
                continue;
            }
            passe(P_VITESSES, v_);
            passe(P_SECOND, p_);
            for (int cycle = 0; cycle < CYCLES; ++cycle) {
            for (int k = 0; k < 2 * LISSAGE_FIN; ++k) { couleur_ = k & 1; passe(P_JACOBI, p_); }
            passeNiveau(P_RESTREINDRE_FIN, ns_[0], 0, 0);
            for (int l = 0; l < NIVEAUX; ++l) {
                if (l > 0) passeNiveau(P_RESTREINDRE, ns_[l], l - 1, l - 1);
                // La correction d'un niveau qui vient d'être créé vaut zéro :
                // sa première itération ne lit pas l'ancienne texture.
                neuf_ = 1;
                for (int k = 0; k < (l + 1 < NIVEAUX ? LISSAGE_DESCENTE : LISSAGE_FOND); ++k) { passeNiveau(P_LISSER_DEUX, nx_[l], l, l); neuf_ = 0; }
            }
            for (int l = NIVEAUX - 2; l >= 0; --l) {
                // La première itération de la remontée reçoit en même temps la
                // correction du niveau plus grossier.
                prolonge_ = 1;
                passeNiveau(P_LISSER_DEUX, nx_[l], l, l + 1);
                prolonge_ = 0;
                for (int k = 1; k < LISSAGE_MONTEE; ++k) passeNiveau(P_LISSER_DEUX, nx_[l], l, l);
            }
            // La correction du premier niveau arrive avec la première demi-itération fine.
            passeNiveau(P_PROLONGER_FIN_DAMIER0, p_, 0, 0);
            for (int k = 1; k < 2 * LISSAGE_FIN; ++k) { couleur_ = k & 1; passe(P_JACOBI, p_); }
            }
            passe(P_PROJECTION, v_);
            sel_ = hacher(std::uint32_t(pas_) * 2654435761u ^ graine_);
            axe_ = int(pas_ & 1);
            passe(P_TRANSPORT, m_);
            axe_ = 1 - axe_;
            passe(P_TRANSPORT, m_);
            phase_ = (pas_ & 1) ? 3 : 0;
            if (chaleurAppuis_.aTransporter()) {
                const GLuint p = programmes.p[P_CHALEUR_APPUIS];
                glUseProgram(p);
                uniformes(P_CHALEUR_APPUIS, 0, 0);
                chaleurAppuis_.permuterGpu(p, NB_TEXTURES);
            }
            passe(P_SABLE, m_);
            if (absorption_ && avecSable_ && avecEau_) {
                passe(P_ENERGIE_VOL,transport_.totaux); passe(P_VOL,m_);
            }
        }
        if (gpu_) glFinish();
        imageAJour_ = false;
    }

    void deposer(int x, int y, int r, int m) {
        if (m != SBX_EAU && m != SBX_SABLE) return;
        avecSable_ |= m == SBX_SABLE; avecEau_ |= m == SBX_EAU;
        centre_ = ivec2(x, y);
        rayon_ = r;
        depot_ = m;
        imageAJour_ = false;
        if (!gpu_) {
            // Sur place : la passe ne lit que la maille qu'elle écrit.
            Noyau k = noyau();
            for (int j = std::max(y - r, 0); j <= std::min(y + r, h_ - 1); ++j)
                for (int i = std::max(x - r, 0); i <= std::min(x + r, w_ - 1); ++i) {
                    const std::size_t c = std::size_t(j) * w_ + i;
                    m_.lu[c] = m_.ecrit[c] = k.passeDepot(ivec2(i, j));
                }
            return;
        }
        sbx::gpu::Session session;
        passe(P_DEPOT, m_);
    }

    void image(std::uint8_t* sortie, bool saturation) {
        const std::size_t n = m_.lu.size();
        if (gpu_) {
            if (!imageAJour_) {
                sbx::gpu::Session session;
                glUseProgram(programmes.p[P_IMAGE]);
                uniformes(P_IMAGE, 0, 0);
                sbx::gpu::dessiner(image8_);
                sbx::gpu::relire(image8_, image_.data());
                imageAJour_ = true;
            }
            for (std::size_t i = 0; i < n; ++i) sortie[i] = image_[4 * i + (saturation ? 1 : 0)];
            if (!saturation) sbx_marquer_corps(volumes_, sortie);
            return;
        }
        for (std::size_t i = 0; i < n; ++i) {
            const ivec4& c = m_.lu[i];
            sortie[i] = saturation ? std::uint8_t(c.z * 255 / (UNITE / 4)) : std::uint8_t(c.x ? c.x : c.y >= UNITE / 2 ? SBX_EAU : SBX_AIR);
        }
        if (!saturation) sbx_marquer_corps(volumes_, sortie);
    }

    // ---- Personnages ----
    // Les corps occupent des mailles entières, fermées comme de la roche. Le
    // déplacement de ce qu'ils chassent est fait sur le CPU, maille par maille
    // (une maille part avec toute son eau) ; sur la carte, les matières sont
    // relues avant et renvoyées après. Pour ce calcul, une maille libre qui
    // porte de l'eau, même un film, est de l'eau : rien ne se perd sous un corps.
    // Ce que les volumes voient d'une maille : l'eau à partir d'une demi-maille,
    // comme à l'écran. Un film plus mince compte pour de l'air ; il reste dans
    // sa maille, même recouverte par un corps, et s'échange avec ce qui arrive.
    int matiereEntiere(int i) const { const ivec4& c = m_.lu[std::size_t(i)]; return c.x ? c.x : c.y >= UNITE / 2 ? SBX_EAU : SBX_AIR; }
    void poser(int i, ivec4 v) { m_.lu[std::size_t(i)] = v; if (!gpu_) m_.ecrit[std::size_t(i)] = v; }
    void deplacer(int de, int vers) {
        const ivec4 arrive = m_.lu[std::size_t(de)];
        travailExterneEau_ += 256.*(de/w_-vers/w_)*(arrive.z-m_.lu[std::size_t(vers)].z);
        poser(de, m_.lu[std::size_t(vers)]);
        poser(vers, arrive);
        chaleurAppuis_.echanger(de, vers);
        poses_.push_back(vers);
    }
    // Les volumes se déplacent par mailles entières, alors qu'une maille de
    // surface n'est souvent qu'en partie pleine. Posée au fond pour boucher un
    // trou, elle y laisserait une poche que l'eau voisine, presque pleine, ne
    // sait pas combler : chaque maille posée se complète sur celle du dessus,
    // de proche en proche, et le manque remonte jusqu'à la surface.
    void tasser() {
        std::sort(poses_.begin(), poses_.end(), std::greater<int>());
        for (int i : poses_) {
            for (int k = i; k >= w_; k -= w_) {
                const ivec4 moi = m_.lu[std::size_t(k)];
                const ivec4 haut = m_.lu[std::size_t(k - w_)];
                if (moi.x != 0 || moi.y <= 0 || moi.y >= UNITE || haut.x != 0 || haut.y <= 0) break;
                const int appoint = std::min(UNITE - moi.y, haut.y);
                poser(k, ivec4(0, moi.y + appoint, 0, 0));
                poser(k - w_, ivec4(0, haut.y - appoint, 0, 0));
            }
        }
        poses_.clear();
    }
    void renvoyer() {
        imageAJour_ = false;
        if (!gpu_) return;
        sbx::gpu::Session session;
        m_.versGpu();
        chaleurAppuis_.renvoyer();
        cpuAJour_ = true;
    }
    int occuper(const SbxBande* b, int n) {
        relire();
        static const SbxAccesCellules acces{
            [](void* p, int i) { return static_cast<Monde*>(p)->matiereEntiere(i); },
            [](void* p, int de, int vers) { static_cast<Monde*>(p)->deplacer(de, vers); },
            [](void* p, int i, int bloque) { auto* m = static_cast<Monde*>(p); m->poser(i, ivec4(bloque ? SBX_ROCHE : 0, m->m_.lu[std::size_t(i)].y, 0, 0)); }};
        poses_.clear();
        const int accepte = sbx_volumes_cellules(&volumes_, w_, h_, b, n, &acces, this);
        tasser();
        if (accepte) renvoyer();
        return accepte;
    }
    void remuer(const SbxContactEau* contacts, int n) {
        if (n <= 0) return;
        relire();
        for (int k = 0; k < n; ++k)
            sbx::sillagePixels(w_, h_, contacts[k],
                [&](int x, int y) { return matiereEntiere(y * w_ + x); },
                [&](int x, int y, int nx, int ny) { deplacer(y * w_ + x, ny * w_ + nx); });
        poses_.clear();
        renvoyer();
    }

    int inspecter(int x, int y, SbxPixel* px) {
        if (x < 0 || y < 0 || x >= w_ || y >= h_) return 0;
        relire();
        const ivec4 c = m_.lu[std::size_t(y) * w_ + x];
        px->materiau = std::uint8_t(sbx_case_occupee(volumes_, y * w_ + x) ? SBX_CORPS : c.x ? c.x : c.y >= UNITE / 2 ? SBX_EAU : SBX_AIR);
        px->a_etat = empreintes_ && px->materiau == SBX_SABLE;
        px->temperature = px->a_etat ? chaleurAppuis_.temperature(y * w_ + x) : 0;
        px->humidite = 0;
        px->saturation = std::uint8_t(c.z * 255 / (UNITE / 4));
        return 1;
    }

    SbxEnergieAppui travail() const { return travail_; }
    int appuyer(const SbxAppuiSable* a, int n) {
        if (!empreintes_ || !a || n<=0) return 0;
        sbx::gpu::Session session;
        relire();
        ZoneAppui zone(w_, h_);
        const int accepte=appuisLateraux(m_.lu,w_,h_,MASSE_GRAIN_SEC,256,a,n,travail_,
            [](ivec4 v) { return v.z; }, [](ivec4 v) { return v.w & 7; },
            [](ivec4& v,int c) { v.w=(v.w&~7)+c; }, [&](ivec4& v,ivec4& u) {
                const auto yV=(&v-m_.lu.data())/w_, yU=(&u-m_.lu.data())/w_;
                travailExterneEau_+=256.*(yV-yU)*(v.z-u.z);
                std::swap(v.x,u.x); std::swap(v.z,u.z); std::swap(v.w,u.w);
            }, [&](int i) { return sbx_case_occupee(volumes_,i)!=0; }, chaleurAppuis_, zone);
        if (!zone.vide()) {
            if (gpu_) { zone.envoyer(m_.cibles[m_.courante], m_.lu); chaleurAppuis_.renvoyer(&zone); }
            else {
                for (int y=zone.y0; y<zone.y1; ++y) {
                    const auto i = std::size_t(y)*w_ + zone.x0;
                    std::copy_n(m_.lu.begin()+i, zone.x1-zone.x0, m_.ecrit.begin()+i);
                    for (int tx=zone.x0/Tuiles::COTE; tx<=(zone.x1-1)/Tuiles::COTE; ++tx)
                        precedente_.actives[std::size_t(y/Tuiles::COTE)*precedente_.tw+tx] = 1;
                }
            }
            imageAJour_=false;
        }
        return accepte;
    }
    SbxEnergieTransport transport() {
        const auto v = transport_.bilan(gpu_);
        SbxEnergieTransport b{};
        const double unite = 256.;
        b.potential = unite*v.potential + travailExterneEau_;
        b.kinetic = unite*v.kinetic; b.thermal = unite*v.surface;
        b.carrier_work = unite*v.thermal; b.external_work = travailExterneEau_;
        return b;
    }
    SbxEnergieMouillage energie() { return chaleur_.bilan(gpu_); }

    SbxEauSable bilan() {
        relire();
        SbxEauSable b{};
        for (const ivec4& c : m_.lu) { b.libre += c.y; b.retenue += c.z; }
        return b;
    }
    std::int64_t eau() { const auto b = bilan(); return b.libre + b.retenue; }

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
        k.CX = nx_[0].cpu(); k.CS = ns_[0].cpu(); k.GX = nx_[0].cpu(); k.tailleC = ivec2(nx_[0].w, nx_[0].h);
        return k;
    }
    // Textures et uniformes d'une passe : `l` est le niveau lu (textures CX et
    // CS), `g` le niveau plus grossier dont la correction est lue (texture GX).
    void uniformes(int laquelle, int l, int g) {
        const GLuint textures[NB_TEXTURES] = {m_.texture(), v_.texture(), p_.texture(), nx_[l].texture(), ns_[l].texture(), nx_[g].texture(), laquelle == P_ENERGIE_VOL ? transport_.totaux.texture() : chaleur_.totaux.texture()};
        for (int k = 0; k < NB_TEXTURES; ++k) {
            glActiveTexture(GLenum(GL_TEXTURE0 + k));
            glBindTexture(GL_TEXTURE_2D, textures[k]);
        }
        const GLint* u = programmes.u[laquelle];
        glUniform2i(u[U_TAILLE_C], nx_[l].w, nx_[l].h);
        glUniform2i(u[U_TAILLE], w_, h_);
        glUniform2i(u[U_CENTRE], centre_.x, centre_.y);
        glUniform1i(u[U_GRAVITE], GRAVITE);
        glUniform1i(u[U_AMORTI], AMORTI);
        glUniform1i(u[U_OMEGA], omega_);
        glUniform1i(u[U_DAMIER], couleur_);
        glUniform1i(u[U_AXE], axe_);
        glUniform1i(u[U_PHASE], phase_);
        glUniform1i(u[U_RAYON], rayon_);
        glUniform1i(u[U_DEPOT], depot_);
        glUniform1i(u[U_PROLONGE], prolonge_);
        glUniform1i(u[U_NEUF], neuf_);
        glUniform1ui(u[U_SEL], sel_);
    }
    // Une passe de la correction multigrille sur la carte.
    void passeNiveau(int laquelle, ChampCourt& sortie, int l, int g) {
        glUseProgram(programmes.p[laquelle]);
        uniformes(laquelle, l, g);
        sbx::gpu::dessiner(sortie.cibles[1 - sortie.courante]);
        sortie.echanger(true);
        cpuAJour_ = false;
    }

    // ---- Pas sur CPU ----
    // Même calcul que les passes de la carte, maille pour maille, mais limité
    // à ce qui peut changer :
    //   - les passes de l'eau ne parcourent que les tuiles proches de l'eau ou
    //     d'une vitesse non nulle (ailleurs elles rendent la valeur présente) ;
    //   - la pression est relaxée sur place : une maille d'un damier ne lit que
    //     des mailles de l'autre, le résultat est celui des deux textures ;
    //   - le sable est déplacé sur place, bloc par bloc (les blocs sont disjoints).
    void pasCpu() {
        // Tuiles où il y a de l'eau ou du mouvement, élargies d'une tuile.
        const ivec4* m = m_.lu.data();
        const ivec4* v = v_.lu.data();
        brut_.remplir(false);
#pragma omp parallel for schedule(dynamic, 1)
        for (int ty = 0; ty < brut_.th; ++ty)
            for (int tx = 0; tx < brut_.tw; ++tx) {
                const int x1 = std::min((tx + 1) * Tuiles::COTE, w_), y1 = std::min((ty + 1) * Tuiles::COTE, h_);
                bool trouve = false;
                for (int y = ty * Tuiles::COTE; y < y1 && !trouve; ++y) {
                    int acc = 0;
                    for (int x = tx * Tuiles::COTE; x < x1; ++x) {
                        const std::size_t c = std::size_t(y) * w_ + x;
                        acc |= m[c].y | m[c].z | v[c].x | v[c].y;
                    }
                    trouve = acc != 0;
                }
                brut_.actives[std::size_t(ty) * brut_.tw + tx] = trouve;
            }
        zone_.dilater(brut_);
        // Les deux exemplaires d'un champ ne diffèrent que dans la zone du pas
        // précédent : la recalculer aussi les remet d'accord.
        calcul_ = zone_;
        calcul_.unir(precedente_);
        precedente_ = zone_;

        { Noyau k = noyau(); passer(v_, calcul_, [&](ivec2 p) { return k.passeVitesses(p); }); v_.echanger(false); }
        {
            Noyau k = noyau();
            ivec4* pr = p_.lu.data();
            parTuiles(calcul_, [&](int x0, int x1, int y) {
                for (int x = x0; x < x1; ++x) pr[std::size_t(y) * w_ + x] = k.passeSecondMembre(ivec2(x, y));
            });
            auto lisserFin = [&]() {
                for (int it = 0; it < 2 * LISSAGE_FIN; ++it) {
                    k.damier = it & 1;
                    parTuiles(calcul_, [&](int x0, int x1, int y) {
                        for (int x = x0 + ((x0 + y + k.damier) & 1); x < x1; x += 2) {
                            ivec4& c = pr[std::size_t(y) * w_ + x];
                            if (c.z == 1) c = k.passePression(ivec2(x, y));
                        }
                    });
                }
            };
            // Niveaux grossiers : mêmes tuiles (de 16, 8, 4 puis 2 mailles), calcul
            // sur place. Hors de ces tuiles un niveau ne contient que des zéros.
            auto lisser = [&](int l, int iterations) {
                ivec4* cx = nx_[l].lu.data();
                const ivec4* cs = ns_[l].lu.data();
                const int lw = nx_[l].w;
                for (int it = 0; it < 2 * iterations; ++it) {
                    k.damier = it & 1;
                    parTuiles(calcul_, l + 1, lw, nx_[l].h, [&](int x0, int x1, int y) {
                        for (int x = x0 + ((x0 + y + k.damier) & 1); x < x1; x += 2) {
                            const std::size_t c = std::size_t(y) * lw + x;
                            if ((cs[c].z & 2047) != 0) cx[c] = k.passeLisser(ivec2(x, y));
                        }
                    });
                }
            };
            auto lire = [&](int l) { k.CX = nx_[l].cpu(); k.CS = ns_[l].cpu(); k.tailleC = ivec2(nx_[l].w, nx_[l].h); };
            for (int cycle = 0; cycle < CYCLES; ++cycle) {
            lisserFin();
            for (int l = 0; l < NIVEAUX; ++l) {
                ivec4* cx = nx_[l].lu.data();
                ivec4* cs = ns_[l].lu.data();
                const int lw = nx_[l].w;
                if (l > 0) lire(l - 1);
                parTuiles(calcul_, l + 1, lw, nx_[l].h, [&](int x0, int x1, int y) {
                    for (int x = x0; x < x1; ++x) {
                        const std::size_t c = std::size_t(y) * lw + x;
                        cs[c] = l > 0 ? k.passeRestreindre(ivec2(x, y)) : k.passeRestreindreFin(ivec2(x, y));
                        cx[c] = ivec4();
                    }
                });
                lire(l);
                lisser(l, l + 1 < NIVEAUX ? LISSAGE_DESCENTE : LISSAGE_FOND);
            }
            for (int l = NIVEAUX - 2; l >= 0; --l) {
                ivec4* cx = nx_[l].lu.data();
                const int lw = nx_[l].w;
                lire(l);
                k.GX = nx_[l + 1].cpu();
                parTuiles(calcul_, l + 1, lw, nx_[l].h, [&](int x0, int x1, int y) {
                    for (int x = x0; x < x1; ++x) cx[std::size_t(y) * lw + x] = k.passeProlonger(ivec2(x, y));
                });
                lisser(l, LISSAGE_MONTEE);
            }
            k.GX = nx_[0].cpu();
            parTuiles(calcul_, [&](int x0, int x1, int y) {
                for (int x = x0; x < x1; ++x) pr[std::size_t(y) * w_ + x] = k.passeProlongerFin(ivec2(x, y));
            });
            lisserFin();
            }
        }
        { Noyau k = noyau(); passer(v_, calcul_, [&](ivec2 p) { return k.passeProjection(p); }); v_.echanger(false); }
        sel_ = hacher(std::uint32_t(pas_) * 2654435761u ^ graine_);
        axe_ = int(pas_ & 1);
        { Noyau k = noyau(); passer(m_, calcul_, [&](ivec2 p) { return k.passeTransport(p); }); m_.echanger(false); }
        axe_ = 1 - axe_;
        { Noyau k = noyau(); passer(m_, calcul_, [&](ivec2 p) { return k.passeTransport(p); }); m_.echanger(false); }
        phase_ = (pas_ & 1) ? 3 : 0;
        {
            Noyau k = noyau();
            ivec4* a = m_.lu.data();
            ivec4* b = m_.ecrit.data();
            const int ox = phase_ & 1, oy = phase_ >> 1;
#pragma omp parallel for schedule(static)
            for (int y = oy; y < h_ - 1; y += 2)
                for (int x = ox; x < w_ - 1; x += 2) {
                    const std::size_t c = std::size_t(y) * w_ + x;
                    // Rien ne bouge sans un grain en haut du bloc et une place libre.
                    if (a[c].x != 2 && a[c + 1].x != 2) continue;
                    if (a[c].x != 0 && a[c + 1].x != 0 && a[c + w_].x != 0 && a[c + w_ + 1].x != 0) continue;
                    if (chaleurAppuis_.aTransporter())
                        chaleurAppuis_.permuterBloc(x, y, [&](ivec2 p) { return k.origineSable(p); });
                    const ivec4 hg = k.passeSable(ivec2(x, y)), hd = k.passeSable(ivec2(x + 1, y));
                    const ivec4 bg = k.passeSable(ivec2(x, y + 1)), bd = k.passeSable(ivec2(x + 1, y + 1));
                    a[c] = b[c] = hg; a[c + 1] = b[c + 1] = hd;
                    a[c + w_] = b[c + w_] = bg; a[c + w_ + 1] = b[c + w_ + 1] = bd;
                }
        }
    }

    // Une passe, écrite dans `sortie`, sur la carte ou sur le CPU.
    template<class C>
    void passe(int laquelle, C& sortie) {
        if (gpu_) {
            glUseProgram(programmes.p[laquelle]);
            uniformes(laquelle, 0, 0);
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
        case P_PORES: passer(sortie, [&](ivec2 p) { return k.passePores(p); }); break;
        case P_TRANSPORT: passer(sortie, [&](ivec2 p) { return k.passeTransport(p); }); break;
        case P_SABLE: passer(sortie, [&](ivec2 p) { return k.passeSable(p); }); break;
        case P_DEPOT: passer(sortie, [&](ivec2 p) { return k.passeDepot(p); }); break;
        }
        sortie.echanger(false);
    }
    bool creerMatiereGpu() {
        // La hauteur de chute et le tassement tiennent en 16 bits jusqu'à
        // 4096 lignes. Les mondes plus hauts gardent la réserve entière.
        if (!absorption_ || h_<=4096) return m_.creerGpu();
        return sbx::gpu::creerCible(m_.cibles[0],w_,h_,sbx::gpu::ENTIERS4) &&
               sbx::gpu::creerCible(m_.cibles[1],w_,h_,sbx::gpu::ENTIERS4);
    }
    void activerGpu() {
        if (gpu_ || !sbx::gpu::disponible()) return;
        sbx::gpu::Session session;
        if (!preparerProgrammes()) return;
        bool cree = (!empreintes_ || chaleurAppuis_.grains.creerGpu()) && (!absorption_ || (chaleur_.totaux.creerGpu() && transport_.totaux.creerGpu())) && creerMatiereGpu() && v_.creerGpu() && p_.creerGpu() && sbx::gpu::creerCible(image8_, w_, h_, sbx::gpu::OCTETS4);
        for (int l = 0; l < NIVEAUX; ++l) cree = cree && nx_[l].creerGpu() && ns_[l].creerGpu();
        if (!cree) {
            chaleurAppuis_.grains.detruireGpu(); chaleur_.totaux.detruireGpu(); transport_.totaux.detruireGpu(); m_.detruireGpu(); v_.detruireGpu(); p_.detruireGpu(); sbx::gpu::detruireCible(image8_);
            for (int l = 0; l < NIVEAUX; ++l) { nx_[l].detruireGpu(); ns_[l].detruireGpu(); }
            return;
        }
        m_.versGpu(); v_.versGpu(); p_.versGpu(); if (empreintes_) chaleurAppuis_.grains.versGpu(); if (absorption_) { chaleur_.totaux.versGpu(); transport_.totaux.versGpu(); }
        gpu_ = true;
        cpuAJour_ = true;
        imageAJour_ = false;
    }
    void couperGpu(bool garder) {
        if (!gpu_) return;
        sbx::gpu::Session session;
        if (garder) { chaleurAppuis_.versCpu(); m_.versCpu(); v_.versCpu(); p_.versCpu(); if (absorption_) { chaleur_.totaux.versCpu(); transport_.totaux.versCpu(); } }
        precedente_.remplir(true);  // les exemplaires « écrits » du CPU ne sont plus à jour
        chaleurAppuis_.grains.detruireGpu(); chaleur_.totaux.detruireGpu(); transport_.totaux.detruireGpu(); m_.detruireGpu(); v_.detruireGpu(); p_.detruireGpu(); sbx::gpu::detruireCible(image8_);
        for (int l = 0; l < NIVEAUX; ++l) {
            nx_[l].detruireGpu(); ns_[l].detruireGpu();
            std::fill(nx_[l].lu.begin(), nx_[l].lu.end(), ivec4());
            std::fill(ns_[l].lu.begin(), ns_[l].lu.end(), ivec4());
        }
        gpu_ = false;
    }
    void relire() {
        chaleurAppuis_.versCpu();
        if (!gpu_ || cpuAJour_) return;
        sbx::gpu::Session session;
        m_.versCpu();
        cpuAJour_ = true;
    }

    int w_ = 0, h_ = 0, omega_ = 256, couleur_ = 0, prolonge_ = 0, neuf_ = 0, rayon_ = 0, depot_ = 0, axe_ = 0, phase_ = 0;
    std::uint32_t graine_ = 1, sel_ = 0;
    long pas_ = 0;
    ivec2 centre_;
    // Tout tient en entiers de 16 bits sur la carte : matières (0 à 3, eau de
    // quelques milliers d'unités au plus), vitesses (bornées par VMAX), et la
    // pression, rangée en deux parts (voir enPression et enDeux dans grille.inc).
    ChampCourt m_, v_, p_;
    // Niveaux grossiers : la correction (deux parts) et, à part, ce que la
    // relaxation ne change pas (second membre, diagonale, liens).
    ChampCourt nx_[NIVEAUX], ns_[NIVEAUX];
    Tuiles brut_, zone_, calcul_, precedente_;
    ChaleurPores chaleur_, transport_;
    double travailExterneEau_ = 0;
    bool empreintes_ = false;
    SbxEnergieAppui travail_{};
    ChaleurAppuis chaleurAppuis_;
    bool avecSable_ = false, avecEau_ = false;
    bool absorption_ = false;
    bool gpu_ = false, demande_ = false, cpuAJour_ = true, imageAJour_ = false;
    sbx::gpu::Cible image8_;
    SbxVolumesCellules* volumes_ = nullptr;
    std::vector<int> poses_;  // mailles où un volume vient de poser de l'eau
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
void materiaux(void* p, std::uint8_t* s) { monde(p)->image(s, false); }
int inspecter(void* p, int x, int y, SbxPixel* px) { return monde(p)->inspecter(x, y, px); }
void statistique(void* p, char* t, int n) { monde(p)->statistique(t, n); }
int reglage(void* p, int i, int v) { return monde(p)->reglage(i, v); }
std::int64_t masseEau(void* p) { return monde(p)->eau(); }
void remuer(void* p, const SbxContactEau* c, int n) { monde(p)->remuer(c, n); }
int occuper(void* p, const SbxBande* b, int n) { return monde(p)->occuper(b, n); }

int appuyer(void* p, const SbxAppuiSable* a, int n) { return monde(p)->appuyer(a,n); }
int travail(void* p, SbxEnergieAppui* e) { if (!e) return 0; *e = monde(p)->travail(); return 1; }
int transport(void* p, SbxEnergieTransport* b) { if (!b) return 0; *b=monde(p)->transport(); return 1; }
int energie(void* p, SbxEnergieMouillage* b) { if (!b) return 0; *b = monde(p)->energie(); return 1; }
int bilan(void* p, SbxEauSable* b) { if (!b) return 0; *b = monde(p)->bilan(); return 1; }
void saturations(void* p, std::uint8_t* o) { monde(p)->image(o, true); }

const char* const NON_OUI[] = {"non", "oui"};
const char* const L_NON_OUI[] = {"NON", "OUI"};
const SbxReglage REGLAGES[] = {
    {"gpu", "GPU", 2, NON_OUI, L_NON_OUI, 1},
};
const int V_DEFAUT[] = {0};
const SbxPrereglage PREREGLAGES[] = {{"grille-fluide", "FLUIDE SUR GRILLE", V_DEFAUT}};

} // namespace

extern "C" const SbxMoteur sbx_moteur_grille = {
    "grille", "GRILLE", SBX_DETERMINISTE | SBX_ETAT_LOCAL, SBX_TOUS_MATERIAUX,
    SBX_BIT(SBX_EAU) | SBX_BIT(SBX_SABLE), NB_REGLAGES, REGLAGES, 1, PREREGLAGES,
    "grille MAC ; 1024 unites d eau par maille ; gravite 24/1024 ; vitesse max 960/1024 ; pression : multigrille, 2 cycles de 4 niveaux grossiers et 2 iterations fines par pas ; amorti 1/64",
    creer, detruire, avancer, deposer, materiaux, inspecter, statistique, reglage, masseEau, nullptr, nullptr,
    remuer, occuper, nullptr, nullptr, bilan, saturations, energie, appuyer, travail, transport
};
