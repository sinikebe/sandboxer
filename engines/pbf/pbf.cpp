// Moteur « pbf » : eau en particules (Position Based Fluids), sable en blocs de Margolus.
//
// L'eau de la scène devient des particules (une par pixel, ou par carré de
// quelques pixels dans un grand monde). À chaque pas, les
// particules avancent sous la gravité, puis quelques itérations les écartent
// les unes des autres jusqu'à retrouver la densité de l'eau au repos (Macklin
// et Müller, 2013). L'eau garde son élan : elle éclabousse, déferle et se met
// à niveau. Le sable et la roche sont des parois ; le sable suit la règle par
// blocs du moteur « grille » et chasse les particules du pixel où il arrive.
//
// Pour la carte graphique, tout est fait de passes qui lisent des textures :
// les particules sont rangées dans une texture, et une grille de recherche
// (une case par pixel, deux particules connues par case) dit quelle particule se trouve où ; elle est remplie
// en dessinant un point par particule. Le même texte (pbf.inc) sert au CPU.
// Le calcul est en entiers (positions en 65 536es de particule) : le CPU et la
// carte donnent le même résultat au bit près, quel que soit le nombre de fils.
// La pression de chaque particule est gardée d'un pas au suivant ; sans cela
// quatre itérations ne portent pas une colonne d'eau, qui se tasse.
// Le nombre de particules, lui, ne change jamais sans le pinceau.
//
// Réglages :
//   gpu          non / oui     à chaud   passes calculées par la carte graphique
//   particule    grosse / fine   à la création   environ 320 ou 640 particules dans la largeur du
//                                              monde (jamais plus d'une par pixel)
#include "chaleur_pores.hpp"
#include "appuis.hpp"
#include <string>
#include "volumes_cellules.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <new>
#include <vector>

namespace {

using namespace sbx::noyau;

enum { R_GPU, R_TAILLE, NB_REGLAGES };
constexpr int MASSE_GRAIN_SEC = 640;  // masse dans les unités du stock d’eau
const int FINESSES[] = {320, 640};  // particules dans la largeur du monde (au plus une par pixel)
const int ITERATIONS = 4;          // corrections de densité par pas
const int RANGEE = 512;            // particules par ligne de texture
const int UN = 65536;              // une particule, en unités de position
const int GRAVITE = 1311;          // 0,02 pixel par pas² (divisée par la taille des particules)

struct NoyauP {
    isampler2D X, Q;
    isampler2D2 G;
    isampler2D S;
    isampler2D W;
    ivec2 taille, cases;
    int absorption = 0, rangee = RANGEE, echelle = 1, fins = 2, gravite = GRAVITE;
#define SBX_NOYAU(...) __VA_ARGS__
#include "pbf.inc"
#undef SBX_NOYAU
};
struct NoyauG {
    isampler2D X;
    isampler2D2 G;
    isampler2D S;
    isampler2D W;
    ivec2 taille, cases, centre;
    int absorption = 0, phasePores = 0, phase = 0, rayon = 0, echelle = 1, rangee = RANGEE;
    uint sel = 0;
#define SBX_NOYAU(...) __VA_ARGS__
#include "../gpu/pores.inc"
#include "pbf_grille.inc"
#undef SBX_NOYAU
};

const char* const TEXTE_P =
#define SBX_NOYAU(...) #__VA_ARGS__
#include "pbf.inc"
#undef SBX_NOYAU
    ;
const char* const TEXTE_G =
#define SBX_NOYAU(...) #__VA_ARGS__
#include "../gpu/pores.inc"
#include "pbf_grille.inc"
#undef SBX_NOYAU
    ;
const char* const DECLARATIONS =
    "uniform isampler2D E; uniform isampler2D X; uniform isampler2D Q; uniform isampler2D G; uniform isampler2D S; uniform isampler2D W; uniform int absorption; uniform int phasePores; uniform ivec2 taille; uniform ivec2 cases; uniform ivec2 centre; uniform int echelle; uniform int fins;"
    "uniform int rangee; uniform int phase; uniform int rayon; uniform uint sel; uniform int gravite;";
// Grille de recherche : un point par particule, au pixel où elle se trouve.
// Quand plusieurs particules partagent un pixel, la dernière dessinée y reste.
// La grille est dessinée deux fois, dans l'ordre des numéros (le premier
// canal garde la plus grande) puis dans l'ordre inverse (le second garde la
// plus petite) : on connaît ainsi jusqu'à deux particules par case, comme sur le CPU.
const char* const SOMMET_GRILLE =
    "uniform isampler2D Q; uniform ivec2 cases; uniform int rangee; uniform int dernier;\n"
    "flat out int numero;\n"
    "void main() {\n"
    "    int i = dernier < 0 ? gl_VertexID : dernier - gl_VertexID;\n"
    "    ivec4 q = texelFetch(Q, ivec2(i % rangee, i / rangee), 0);\n"
    "    numero = i + 1;\n"
    "    gl_PointSize = 1.0;\n"
    "    if (q.x < 0) { gl_Position = vec4(2.0, 2.0, 0.0, 1.0); return; }\n"
    "    vec2 c = vec2(q.xy >> 16) + 0.5;\n"
    "    gl_Position = vec4(c / vec2(cases) * 2.0 - 1.0, 0.0, 1.0);\n"
    "}\n";
const char* const FRAGMENT_GRILLE = "flat in int numero;\nout ivec4 couleur;\nvoid main() { couleur = ivec4(numero, numero, 0, 0); }\n";

enum { P_PREDICTION, P_LAMBDA, P_CORRECTION, P_VITESSE, P_SABLE, P_DEPOT, P_VIDE, P_IMAGE, P_POINTS, P_PORES, P_POIDS, P_CHALEUR, P_CHALEUR_APPUIS, P_VOL, P_ENERGIE_VOL, NB_PASSES };
struct Programmes {
    bool essaye = false, ok = false;
    GLuint p[NB_PASSES] = {};
} programmes;

bool preparerProgrammes() {
    auto& g = programmes;
    if (g.essaye) return g.ok;
    g.essaye = true;
    g.p[P_PREDICTION] = compilerPasse(DECLARATIONS, TEXTE_P, "passePrediction");
    g.p[P_LAMBDA] = compilerPasse(DECLARATIONS, TEXTE_P, "passeLambda");
    g.p[P_CORRECTION] = compilerPasse(DECLARATIONS, TEXTE_P, "passeCorrection");
    g.p[P_VITESSE] = compilerPasse(DECLARATIONS, TEXTE_P, "passeVitesse");
    g.p[P_SABLE] = compilerPasse(DECLARATIONS, TEXTE_G, "passeSable");
    g.p[P_DEPOT] = compilerPasse(DECLARATIONS, TEXTE_G, "passeDepot");
    g.p[P_VIDE] = compilerPasse(DECLARATIONS, TEXTE_G, "passeVide");
    g.p[P_IMAGE] = compilerPasse(DECLARATIONS, TEXTE_G, "passeImage", OCTETS);
    const std::string thermique = std::string(TEXTE_G) + REDUIRE_CHALEUR;
    const std::string appuis = std::string(TEXTE_G) + TRANSPORT_CHALEUR_APPUIS;
    g.p[P_CHALEUR_APPUIS] = compilerPasse(DECLARATIONS, appuis.c_str(), "passeChaleurAppuis");
    const std::string vol = std::string(TEXTE_G) + "\n#define energieAuPixel energieVol\n" + REDUIRE_CHALEUR;
    g.p[P_ENERGIE_VOL]=compilerPasse(DECLARATIONS,vol.c_str(),"passeChaleur");
    g.p[P_VOL]=compilerPasse(DECLARATIONS,TEXTE_G,"passeVol");
    g.p[P_CHALEUR] = compilerPasse(DECLARATIONS, thermique.c_str(), "passeChaleur");
    g.p[P_PORES] = compilerPasse(DECLARATIONS, TEXTE_G, "passePores");
    g.p[P_POIDS] = compilerPasse(DECLARATIONS, TEXTE_G, "passePoids");
    g.p[P_POINTS] = sbx::gpu::programmePoints(SOMMET_GRILLE, FRAGMENT_GRILLE);
    g.ok = true;
    for (GLuint p : g.p) g.ok &= p != 0;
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

    bool initialiser(const SbxScene& sc, const int* v) {
        static const int defaut[NB_REGLAGES] = {0, 0};
        if (!v) v = defaut;
        if (v[R_GPU] < 0 || v[R_GPU] > 1 || v[R_TAILLE] < 0 || v[R_TAILLE] > 1) return false;
        w_ = sc.largeur; h_ = sc.hauteur;
        empreintes_ = (sc.interactions & SBX_EMPREINTES) != 0;
        if (empreintes_) chaleurAppuis_.creer(sc, MASSE_GRAIN_SEC);
        absorption_ = (sc.interactions & SBX_ABSORPTION) != 0;
        if (absorption_) { chaleur_.creer(w_, h_); transport_.creer(w_, h_); }
        graine_ = sc.graine;
        const std::size_t n = std::size_t(w_) * h_;
        taille_ = v[R_TAILLE];
        e_ = std::max(1, (w_ + FINESSES[taille_] - 1) / FINESSES[taille_]);
        gw_ = (w_ + e_ - 1) / e_; gh_ = (h_ + e_ - 1) / e_;
        // Une particule par case dont le pixel central est de l'eau.
        auto centre = [&](int cx, int cy) { return std::size_t(std::min(h_ - 1, cy * e_ + e_ / 2)) * w_ + std::min(w_ - 1, cx * e_ + e_ / 2); };
        std::size_t eau = 0;
        for (int cy = 0; cy < gh_; ++cy)
            for (int cx = 0; cx < gw_; ++cx) eau += (sc.materiaux[centre(cx, cy)] & 3) == SBX_EAU;
        // Place pour l'eau de la scène et pour celle du pinceau.
        capacite_ = int(eau + std::max<std::size_t>(16384, std::size_t(gw_) * gh_ / 8));
        const int lignes = (capacite_ + RANGEE - 1) / RANGEE;
        capacite_ = lignes * RANGEE;
        x_.creer(RANGEE, lignes);
        q_.creer(RANGEE, lignes);
        if (absorption_) poids_.creer(RANGEE, lignes);
        g_.creer(gw_, gh_);
        s_.creer(w_, h_);
        // Places libres dans les deux exemplaires : sur CPU, les passes ne
        // parcourent que les lignes qui portent des particules.
        for (auto* t : {&x_.lu, &x_.ecrit, &q_.lu, &q_.ecrit})
            for (auto& p : *t) p = ivec4(-1, -1, 0, 0);
        nombre_ = 0;
        for (std::size_t i = 0; i < n; ++i) {
            const int m = sc.materiaux[i] & 3;
            avecSable_ |= m == SBX_SABLE; avecEau_ |= m == SBX_EAU;
            s_.lu[i] = ivec4(m >= SBX_SABLE ? m : 0, 0, 0, 0);
        }
        for (int cy = 0; cy < gh_; ++cy)
            for (int cx = 0; cx < gw_; ++cx)
                if ((sc.materiaux[centre(cx, cy)] & 3) == SBX_EAU)
                    x_.lu[std::size_t(nombre_++)] = ivec4(cx * UN + UN / 2, cy * UN + UN / 2, 0, 0);
        if (absorption_) std::fill_n(poids_.lu.begin(), nombre_, ivec4(256 * e_ * e_, 0, 0, 0));
        image_.resize(n * 4);
        demande_ = v[R_GPU] != 0;
        if (demande_) activerGpu();
        return true;
    }

    void avancer(int n) {
        sbx::gpu::Session session;
        for (int i = 0; i < n; ++i, ++pas_) {
            if (absorption_ && avecSable_ && avecEau_) {
                phasePores_ = int(pas_ & 3);
                ranger(x_);
                echangerPores();
            }
            passeP(P_PREDICTION, q_);
            ranger(q_);
            passeP(P_CORRECTION, q_);  // pression reprise du pas précédent
            for (int k = 0; k < ITERATIONS; ++k) {
                passeP(P_LAMBDA, q_);
                passeP(P_CORRECTION, q_);
            }
            passeP(P_VITESSE, x_);
            phase_ = int(pas_ & 1);
            sel_ = hacher(std::uint32_t(pas_) * 2654435761u ^ graine_);
            if (gpu_ && chaleurAppuis_.aTransporter()) {
                const GLuint p = programmes.p[P_CHALEUR_APPUIS];
                glUseProgram(p);
                uniformes(p, q_.texture());
                chaleurAppuis_.permuterGpu(p, 7);
            }
            passeG(P_SABLE, s_);
            if (absorption_ && avecSable_ && avecEau_) {
                if (gpu_) {
                    passeG(P_ENERGIE_VOL,transport_.totaux);
                    passeG(P_VOL,s_);
                } else {
                    NoyauG k; k.S=s_.cpu(); k.taille=ivec2(w_,h_);
                    transport_.appliquer(s_,[&](ivec2 p) { return k.effetVol(p); });
                }
            }
        }
        if (gpu_) glFinish();
        grilleAJour_ = imageAJour_ = false;
        cpuAJour_ = solidesCpuAJour_ = !gpu_;
    }

    void deposer(int cx, int cy, int r, int m) {
        if (m != SBX_EAU && m != SBX_SABLE) return;
        avecSable_ |= m == SBX_SABLE; avecEau_ |= m == SBX_EAU;
        sbx::gpu::Session session;
        if (m == SBX_SABLE) {
            grilleFinale();
            centre_ = ivec2(cx, cy);
            rayon_ = r;
            passeG(P_DEPOT, s_);
            cpuAJour_ = solidesCpuAJour_ = !gpu_;
        } else {
            // Une particule au centre de chaque case dont le pixel central est de l'air du disque.
            image();
            if (gpu_) { x_.versCpu(); if (absorption_) poids_.versCpu(); }
            int libre = 0;
            for (int gy = std::max(0, (cy - r) / e_); gy <= std::min(gh_ - 1, (cy + r) / e_); ++gy)
                for (int gx = std::max(0, (cx - r) / e_); gx <= std::min(gw_ - 1, (cx + r) / e_); ++gx) {
                    const int x = std::min(w_ - 1, gx * e_ + e_ / 2), y = std::min(h_ - 1, gy * e_ + e_ / 2);
                    if ((x - cx) * (x - cx) + (y - cy) * (y - cy) > r * r + e_ * e_ || image_[4 * (std::size_t(y) * w_ + x)] != SBX_AIR) continue;
                    if (absorption_) {
                        while (libre < nombre_ && x_.lu[std::size_t(libre)].x >= 0) ++libre;
                    } else libre = nombre_;
                    if (libre >= capacite_) break;
                    x_.lu[std::size_t(libre)] = ivec4(gx * UN + UN / 2, gy * UN + UN / 2, 0, 0);
                    if (absorption_) poids_.lu[std::size_t(libre)].x = 256 * e_ * e_;
                    nombre_ = std::max(nombre_, ++libre);
                }
            if (gpu_) { x_.versGpu(); if (absorption_) poids_.versGpu(); }
        }
        grilleAJour_ = imageAJour_ = false;
    }

    void champImage(std::uint8_t* sortie, int canal) {
        image();
        const std::size_t n = std::size_t(w_) * h_;
        for (std::size_t i = 0; i < n; ++i) sortie[i] = image_[4 * i + canal];
    }

    int inspecter(int x, int y, SbxPixel* px) {
        if (x < 0 || y < 0 || x >= w_ || y >= h_) return 0;
        image();
        px->materiau = image_[4 * (std::size_t(y) * w_ + x)];
        px->a_etat = empreintes_ && px->materiau == SBX_SABLE;
        if (px->a_etat) chaleurAppuis_.versCpu();
        px->temperature = px->a_etat ? chaleurAppuis_.temperature(y * w_ + x) : 0;
        px->humidite = 0;
        px->saturation = image_[4 * (std::size_t(y) * w_ + x) + 1];
        return 1;
    }

    // Le bilan distingue les fractions de particule, en 1/256 de pixel d'eau.
    // La masse historique reste en pixels et inclut le liquide dans les pores.
    SbxEnergieAppui travail() const { return travail_; }
    int appuyer(const SbxAppuiSable* a, int n) {
        if (!empreintes_ || !a || n<=0) return 0;
        sbx::gpu::Session session;
        if (gpu_ && !solidesCpuAJour_) { s_.versCpu(); solidesCpuAJour_ = true; }
        chaleurAppuis_.versCpu();
        ZoneAppui zone(w_, h_);
        const int accepte=appuisLateraux(s_.lu,w_,h_,MASSE_GRAIN_SEC,64,a,n,travail_,
            [](ivec4 v) { return v.y; }, [](ivec4 v) { return (v.w>>4)&7; },
            [](ivec4& v,int c) { v.w=(v.w&~112)+16*c; }, [&](ivec4& v,ivec4& u) {
                const auto yV=(&v-s_.lu.data())/w_, yU=(&u-s_.lu.data())/w_;
                travailExterneEau_+=256.*(yV-yU)*(v.y-u.y);
                std::swap(v,u);
            },
            [&](int i) { return s_.lu[std::size_t(i)].x==SBX_CORPS; }, chaleurAppuis_, zone);
        if (!zone.vide()) {
            if (gpu_) { zone.envoyer(s_.cibles[s_.courante], s_.lu); chaleurAppuis_.renvoyer(&zone); }
            grilleAJour_=imageAJour_=false;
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
        if (gpu_ && !cpuAJour_) versCpu();
        SbxEauSable b{};
        b.unites_par_masse = 256;
        if (!absorption_) {
            for (const ivec4& x : x_.lu) b.libre += x.x >= 0;
            b.libre *= 256 * e_ * e_;
        } else {
            for (int i = 0; i < nombre_; ++i) b.libre += poids_.lu[std::size_t(i)].x;
            for (const ivec4& sol : s_.lu) b.retenue += sol.y;
        }
        return b;
    }
    std::int64_t eau() { const auto b = bilan(); return (b.libre + b.retenue) / 256; }

    SbxGrille grille() const { return {gw_, gh_}; }

    // Corps des personnages et des objets : leurs pixels deviennent des parois
    // (valeur SBX_CORPS dans la texture des solides). Le sable recouvert est
    // reposé à côté par le code commun aux moteurs à mailles ; les particules
    // recouvertes sont reposées dans les cases libres les plus proches, en
    // passant par l'eau : derrière un corps qui avance, sinon à la surface. Le
    // niveau monte donc du volume du corps. S'il n'y a pas assez de cases
    // libres dans le bassin, le placement est refusé et rien ne change.
    int occuper(const SbxBande* b, int n) {
        if (n < 0 || (n > 0 && !b)) return 0;
        if (!volumes_ && n == 0) return 1;
        sbx::gpu::Session session;
        versCpu();
        const std::size_t pixels = std::size_t(w_) * h_;
        prevu_.assign(pixels, 0);
        bool change = false;
        for (int k = 0; k < n; ++k) {
            if (b[k].y < 0 || b[k].y >= h_) continue;
            for (int x = std::max(0, b[k].x0); x < std::min(w_, b[k].x1); ++x) {
                const std::size_t i = std::size_t(b[k].y) * w_ + x;
                const bool deja = sbx_case_occupee(volumes_, int(i)) != 0;
                if (!deja && s_.lu[i].x == SBX_ROCHE) continue;
                prevu_[i] = 1;
                change |= !deja;
            }
        }
        // Particules recouvertes par les pixels qui entrent dans un corps.
        chassees_.clear();
        if (change) {
            for (int i = 0; i < nombre_; ++i) {
                const ivec4& p = x_.lu[std::size_t(i)];
                if (p.x < 0) continue;
                const int px = std::min(w_ - 1, (p.x * e_) >> 16), py = std::min(h_ - 1, (p.y * e_) >> 16);
                const std::size_t c = std::size_t(py) * w_ + px;
                if (prevu_[c] && !sbx_case_occupee(volumes_, int(c))) chassees_.push_back(i);
            }
        }
        if (!chassees_.empty() && !trouverPlaces()) return 0;
        static const SbxAccesCellules acces{
            [](void* p, int i) { const int m = static_cast<Monde*>(p)->s_.lu[std::size_t(i)].x; return m == SBX_SABLE || m == SBX_ROCHE ? m : int(SBX_AIR); },
            [](void* p, int de, int vers) { auto* monde = static_cast<Monde*>(p); auto& t = monde->s_.lu; monde->travailExterneEau_+=256.*(de/monde->w_-vers/monde->w_)*(t[de].y-t[vers].y); std::swap(t[std::size_t(de)], t[std::size_t(vers)]); monde->chaleurAppuis_.echanger(de, vers); },
            [](void* p, int i, int bloque) { static_cast<Monde*>(p)->s_.lu[std::size_t(i)] = ivec4(bloque ? int(SBX_CORPS) : 0, 0, 0, 0); }};
        if (!sbx_volumes_cellules(&volumes_, w_, h_, b, n, &acces, this)) return 0;
        for (std::size_t k = 0; k < chassees_.size(); ++k) {
            const int c = places_[k];
            x_.lu[std::size_t(chassees_[k])] = ivec4((c % gw_) * UN + UN / 2, (c / gw_) * UN + UN / 2, 0, 0);
        }
        versGpu();
        return 1;
    }

    // Sillage : les particules proches du point de contact reçoivent un peu
    // de la vitesse du personnage, vers l'avant et vers le haut.
    void remuer(const SbxContactEau* contacts, int n) {
        if (n <= 0) return;
        sbx::gpu::Session session;
        versCpu();
        bool touche = false;
        for (int k = 0; k < n; ++k) {
            const SbxContactEau& c = contacts[k];
            const std::int64_t cx = (std::int64_t(c.x) * UN + UN / 2) / e_, cy = (std::int64_t(c.y) * UN + UN / 2) / e_;
            const std::int64_t r = std::max<std::int64_t>(UN + UN / 2, std::int64_t(c.rayon) * UN / e_);
            for (int i = 0; i < nombre_; ++i) {
                ivec4& p = x_.lu[std::size_t(i)];
                if (p.x < 0) continue;
                const std::int64_t dx = p.x - cx, dy = p.y - cy;
                if (dx * dx + dy * dy > r * r) continue;
                p.z += UN / 4 * c.sens;
                p.w -= 9830;
                touche = true;
            }
        }
        if (touche) versGpu();
    }

    void statistique(char* t, int n) {
        if (demande_) std::snprintf(t, std::size_t(n), "PARTICULES %d  %s", nombre_, gpu_ ? sbx::gpu::description() : sbx::gpu::disponible() ? "GPU REFUSE" : sbx::gpu::description());
        else std::snprintf(t, std::size_t(n), "PARTICULES %d", nombre_);
    }

    int reglage(int i, int v) {
        switch (i) {
        case R_GPU:
            if (v == 1 && !gpu_) { demande_ = true; activerGpu(); }
            else if (v == 0) { demande_ = false; couperGpu(true); }
            return gpu_;
        case R_TAILLE: return taille_;
        }
        return -1;
    }

private:
    // Copies du CPU à jour avant de toucher aux particules ou aux solides.
    void versCpu() {
        chaleurAppuis_.versCpu();
        if (!gpu_) return;
        sbx::gpu::Session session;
        x_.versCpu();
        s_.versCpu();
        if (absorption_) poids_.versCpu();
        cpuAJour_ = solidesCpuAJour_ = true;
    }
    void versGpu() {
        if (gpu_) { x_.versGpu(); s_.versGpu(); chaleurAppuis_.renvoyer(); }
        grilleAJour_ = imageAJour_ = false;
    }
    // Une case libre par particule chassée : parcours en largeur depuis les
    // cases des particules chassées, à travers l'eau, sans traverser une paroi
    // ni le corps prévu. Faux s'il n'y en a pas assez.
    bool trouverPlaces() {
        const std::size_t cases = std::size_t(gw_) * gh_;
        occupees_.assign(cases, 0);
        for (int i = 0; i < nombre_; ++i) {
            const ivec4& p = x_.lu[std::size_t(i)];
            if (p.x < 0) continue;
            occupees_[std::size_t(std::min(gh_ - 1, p.y >> 16)) * gw_ + std::min(gw_ - 1, p.x >> 16)] = 1;
        }
        auto bouchee = [&](int c) {
            const std::size_t i = std::size_t(std::min(h_ - 1, (c / gw_) * e_ + e_ / 2)) * w_ + std::min(w_ - 1, (c % gw_) * e_ + e_ / 2);
            // 2 : paroi, sable ou corps déjà en place ; 1 : pixel qui entre dans le corps ; 0 : libre.
            if (s_.lu[i].x == SBX_ROCHE || s_.lu[i].x == SBX_SABLE) return 2;
            if (!prevu_[i]) return 0;
            return sbx_case_occupee(volumes_, int(i)) ? 2 : 1;
        };
        vues_.assign(cases, 0);
        file_.clear();
        places_.clear();
        for (int i : chassees_) {
            const ivec4& p = x_.lu[std::size_t(i)];
            const int c = std::min(gh_ - 1, p.y >> 16) * gw_ + std::min(gw_ - 1, p.x >> 16);
            if (!vues_[std::size_t(c)]) { vues_[std::size_t(c)] = 1; file_.push_back(c); }
        }
        for (std::size_t j = 0; j < file_.size() && places_.size() < chassees_.size(); ++j) {
            const int c = file_[j], cx = c % gw_, cy = c / gw_;
            const int voisines[4] = {cy > 0 ? c - gw_ : -1, cx > 0 ? c - 1 : -1, cx + 1 < gw_ ? c + 1 : -1, cy + 1 < gh_ ? c + gw_ : -1};
            // Vers le bas d'abord : une place sous la surface plutôt qu'au-dessus.
            for (int k = 3; k >= 0; --k) {
                const int v = voisines[k];
                if (v < 0 || vues_[std::size_t(v)]) continue;
                const int etat = bouchee(v);
                if (etat == 2) continue;
                vues_[std::size_t(v)] = 1;
                // À travers l'eau et à travers les pixels qui entrent dans le corps.
                // Le corps qui entre ne se traverse que sous l'eau : sinon l'eau chassée
                // remonterait par l'intérieur du corps et finirait posée sur lui.
                if (etat == 1 && !occupees_[std::size_t(v)]) continue;
                // L'air se traverse aussi : les places se prennent de proche en proche au-dessus de la surface.
                file_.push_back(v);
                if (etat == 0 && !occupees_[std::size_t(v)] && places_.size() < chassees_.size()) places_.push_back(v);
            }
        }
        return places_.size() >= chassees_.size();
    }

    void uniformes(GLuint p, GLuint q) {
        sbx::gpu::lier(p, "X", 0, x_.texture());
        sbx::gpu::lier(p, "Q", 1, q);
        sbx::gpu::lier(p, "G", 2, g_.texture());
        sbx::gpu::lier(p, "S", 3, s_.texture());
        sbx::gpu::lier(p,"E",5,p==programmes.p[P_ENERGIE_VOL] ? transport_.totaux.texture() : chaleur_.totaux.texture());
        sbx::gpu::lier(p, "W", 4, absorption_ ? poids_.texture() : x_.texture());
        glUniform1i(glGetUniformLocation(p, "absorption"), absorption_);
        glUniform1i(glGetUniformLocation(p, "phasePores"), phasePores_);
        glUniform2i(glGetUniformLocation(p, "taille"), w_, h_);
        glUniform2i(glGetUniformLocation(p, "centre"), centre_.x, centre_.y);
        glUniform2i(glGetUniformLocation(p, "cases"), gw_, gh_);
        glUniform1i(glGetUniformLocation(p, "echelle"), e_);
        glUniform1i(glGetUniformLocation(p, "fins"), 2 * e_);
        glUniform1i(glGetUniformLocation(p, "rangee"), RANGEE);
        glUniform1i(glGetUniformLocation(p, "phase"), phase_);
        glUniform1i(glGetUniformLocation(p, "rayon"), rayon_);
        glUniform1ui(glGetUniformLocation(p, "sel"), sel_);
        glUniform1i(glGetUniformLocation(p, "gravite"), GRAVITE / e_);
    }
    // Passe sur les particules.
    void passeP(int laquelle, Champ& sortie) {
        if (gpu_) {
            const GLuint p = programmes.p[laquelle];
            glUseProgram(p);
            uniformes(p, q_.texture());
            sbx::gpu::dessiner(sortie.cibles[1 - sortie.courante]);
            sortie.echanger(true);
            return;
        }
        NoyauP k;
        k.X = x_.cpu(); k.Q = q_.cpu(); k.G = g_.cpu(); k.S = s_.cpu();
        k.absorption = absorption_; k.W = poids_.cpu();
        k.taille = ivec2(w_, h_); k.cases = ivec2(gw_, gh_);
        k.echelle = e_; k.fins = 2 * e_; k.gravite = GRAVITE / e_;
        const int lignes = (nombre_ + RANGEE - 1) / RANGEE;
        switch (laquelle) {
        case P_PREDICTION: passerLignes(sortie, lignes, [&](ivec2 p) { return k.passePrediction(p); }); break;
        case P_LAMBDA: passerLignes(sortie, lignes, [&](ivec2 p) { return k.passeLambda(p); }); break;
        case P_CORRECTION: passerLignes(sortie, lignes, [&](ivec2 p) { return k.passeCorrection(p); }); break;
        case P_VITESSE: passerLignes(sortie, lignes, [&](ivec2 p) { return k.passeVitesse(p); }); break;
        }
        sortie.echanger(false);
    }
    void echangerPores() {
        if (gpu_) {
            const GLuint chaleur = programmes.p[P_CHALEUR];
            glUseProgram(chaleur);
            uniformes(chaleur, q_.texture());
            sbx::gpu::dessiner(chaleur_.totaux.cibles[1 - chaleur_.totaux.courante]);
            chaleur_.totaux.echanger(true);
            const GLuint grain = programmes.p[P_PORES];
            glUseProgram(grain);
            uniformes(grain, q_.texture());
            sbx::gpu::dessiner(s_.cibles[1 - s_.courante]);
            s_.echanger(true);
            const GLuint eau = programmes.p[P_POIDS];
            glUseProgram(eau);
            uniformes(eau, q_.texture());
            sbx::gpu::dessiner(poids_.cibles[1 - poids_.courante]);
            poids_.echanger(true);
            return;
        }
        NoyauG k;
        k.X = x_.cpu(); k.S = s_.cpu(); k.W = poids_.cpu(); k.G = g_.cpu();
        k.taille = ivec2(w_, h_); k.echelle = e_; k.phasePores = phasePores_;
        chaleur_.appliquer(s_, [&](ivec2 p) { return k.effetPores(p); });
        k.S = s_.cpu();
        passerLignes(poids_, (nombre_ + RANGEE - 1) / RANGEE, [&](ivec2 p) { return k.passePoids(p); });
        poids_.echanger(false);
    }
    // Passe sur une grille (entiers).
    void passeG(int laquelle, Champ& sortie) {
        if (gpu_) {
            const GLuint p = programmes.p[laquelle];
            glUseProgram(p);
            uniformes(p, q_.texture());
            sbx::gpu::dessiner(sortie.cibles[1 - sortie.courante]);
            sortie.echanger(true);
            return;
        }
        NoyauG k;
        k.G = g_.cpu(); k.S = s_.cpu();
        k.taille = ivec2(w_, h_); k.cases = ivec2(gw_, gh_); k.echelle = e_;
        k.centre = centre_; k.rayon = rayon_; k.phase = phase_; k.sel = sel_;
        ivec4* a = s_.lu.data();
        if (laquelle == P_DEPOT) {
            // Sur place : la passe ne lit que la maille qu'elle écrit (et la grille de recherche).
            for (int y = std::max(centre_.y - rayon_, 0); y <= std::min(centre_.y + rayon_, h_ - 1); ++y)
                for (int x = std::max(centre_.x - rayon_, 0); x <= std::min(centre_.x + rayon_, w_ - 1); ++x)
                    a[std::size_t(y) * w_ + x] = k.passeDepot(ivec2(x, y));
            return;
        }
        // Sable sur place, bloc par bloc : les blocs sont disjoints, et rien ne
        // bouge sans un grain en haut du bloc et une place libre.
#pragma omp parallel for schedule(static)
        for (int y = phase_; y < h_ - 1; y += 2)
            for (int x = phase_; x < w_ - 1; x += 2) {
                const std::size_t c = std::size_t(y) * w_ + x;
                if (a[c].x != 2 && a[c + 1].x != 2) continue;
                if (a[c].x != 0 && a[c + 1].x != 0 && a[c + w_].x != 0 && a[c + w_ + 1].x != 0) continue;
                if (chaleurAppuis_.aTransporter())
                    chaleurAppuis_.permuterBloc(x, y, [&](ivec2 p) { return k.origineSable(p); });
                const ivec4 hg = k.passeSable(ivec2(x, y)), hd = k.passeSable(ivec2(x + 1, y));
                const ivec4 bg = k.passeSable(ivec2(x, y + 1)), bd = k.passeSable(ivec2(x + 1, y + 1));
                a[c] = hg; a[c + 1] = hd; a[c + w_] = bg; a[c + w_ + 1] = bd;
            }
        (void)sortie;
    }
    // Remplit la grille de recherche d'après les positions de `positions`.
    void ranger(Champ& positions) {
        if (gpu_) {
            glUseProgram(programmes.p[P_VIDE]);
            uniformes(programmes.p[P_VIDE], q_.texture());
            sbx::gpu::dessiner(g_.cibles[g_.courante]);
            const GLuint p = programmes.p[P_POINTS];
            glUseProgram(p);
            sbx::gpu::lier(p, "Q", 1, positions.texture());
            glUniform2i(glGetUniformLocation(p, "cases"), gw_, gh_);
            glUniform1i(glGetUniformLocation(p, "rangee"), RANGEE);
            for (int sens = 0; sens < 2; ++sens) {
                // Chaque sens n'écrit que son canal.
                glColorMask(sens == 0, sens == 1, 0, 0);
                glUniform1i(glGetUniformLocation(p, "dernier"), sens ? nombre_ - 1 : -1);
                sbx::gpu::dessinerPoints(g_.cibles[g_.courante], nombre_);
            }
            glColorMask(1, 1, 1, 1);
            return;
        }
        NoyauG k;
        k.S = s_.cpu(); k.taille = ivec2(w_, h_); k.echelle = e_;
#pragma omp parallel for schedule(static)
        for (int y = 0; y < gh_; ++y)
            for (int x = 0; x < gw_; ++x)
                g_.lu[std::size_t(y) * gw_ + x] = ivec2(k.passeVide(ivec2(x, y)).x);
        for (int i = 0; i < nombre_; ++i) {
            const ivec4& q = positions.lu[std::size_t(i)];
            if (q.x < 0) continue;
            const int cx = q.x >> 16, cy = q.y >> 16;
            if (cx < 0 || cy < 0 || cx >= gw_ || cy >= gh_) continue;
            const std::size_t c = std::size_t(cy) * gw_ + cx;
            g_.lu[c].x = i + 1;
            if (g_.lu[c].y <= 0) g_.lu[c].y = i + 1;
        }
    }
    void grilleFinale() {
        if (grilleAJour_) return;
        ranger(x_);
        grilleAJour_ = true;
    }
    void image() {
        if (imageAJour_) return;
        sbx::gpu::Session session;
        grilleFinale();
        if (gpu_) {
            const GLuint p = programmes.p[P_IMAGE];
            glUseProgram(p);
            uniformes(p, q_.texture());
            sbx::gpu::dessiner(image8_);
            sbx::gpu::relire(image8_, image_.data());
        } else {
            NoyauG k;
            k.X = x_.cpu(); k.G = g_.cpu(); k.S = s_.cpu(); k.W = poids_.cpu(); k.absorption = absorption_;
            k.taille = ivec2(w_, h_); k.cases = ivec2(gw_, gh_); k.echelle = e_;
#pragma omp parallel for schedule(static)
            for (int y = 0; y < h_; ++y)
                for (int x = 0; x < w_; ++x) {
                    const ivec4 v = k.passeImage(ivec2(x, y));
                    const std::size_t i = 4 * (std::size_t(y) * w_ + x);
                    image_[i] = std::uint8_t(v.x); image_[i + 1] = std::uint8_t(v.y);
                }
        }
        imageAJour_ = true;
    }
    void activerGpu() {
        if (gpu_ || !sbx::gpu::disponible()) return;
        sbx::gpu::Session session;
        if (!preparerProgrammes()) return;
        if ((empreintes_ && !chaleurAppuis_.grains.creerGpu()) || !x_.creerGpu() || !q_.creerGpu() || !g_.creerGpu() || !s_.creerGpu() || (absorption_ && (!poids_.creerGpu() || !(chaleur_.totaux.creerGpu() && transport_.totaux.creerGpu()))) || !sbx::gpu::creerCible(image8_, w_, h_, sbx::gpu::OCTETS4)) {
            chaleurAppuis_.grains.detruireGpu(); x_.detruireGpu(); q_.detruireGpu(); g_.detruireGpu(); s_.detruireGpu(); poids_.detruireGpu(); chaleur_.totaux.detruireGpu(); transport_.totaux.detruireGpu(); sbx::gpu::detruireCible(image8_);
            return;
        }
        x_.versGpu(); q_.versGpu(); s_.versGpu(); if (empreintes_) chaleurAppuis_.grains.versGpu(); if (absorption_) { poids_.versGpu(); chaleur_.totaux.versGpu(); transport_.totaux.versGpu(); }
        gpu_ = true;
        grilleAJour_ = imageAJour_ = false;
    }
    void couperGpu(bool garder) {
        if (!gpu_) return;
        sbx::gpu::Session session;
        if (garder) { chaleurAppuis_.versCpu(); x_.versCpu(); q_.versCpu(); s_.versCpu(); if (absorption_) { poids_.versCpu(); chaleur_.totaux.versCpu(); transport_.totaux.versCpu(); } }
        chaleurAppuis_.grains.detruireGpu(); x_.detruireGpu(); q_.detruireGpu(); g_.detruireGpu(); s_.detruireGpu(); poids_.detruireGpu(); chaleur_.totaux.detruireGpu(); transport_.totaux.detruireGpu(); sbx::gpu::detruireCible(image8_);
        gpu_ = false;
        cpuAJour_ = solidesCpuAJour_ = true;
        grilleAJour_ = imageAJour_ = false;
    }

    int w_ = 0, h_ = 0, e_ = 1, gw_ = 0, gh_ = 0, taille_ = 0, capacite_ = 0, nombre_ = 0, rayon_ = 0, phase_ = 0;
    std::uint32_t graine_ = 1, sel_ = 0;
    long pas_ = 0;
    ivec2 centre_;
    bool absorption_ = false;
    int phasePores_ = 0;
    ChaleurPores chaleur_, transport_;
    double travailExterneEau_ = 0;
    bool empreintes_ = false, solidesCpuAJour_ = true;
    SbxEnergieAppui travail_{};
    ChaleurAppuis chaleurAppuis_;
    bool avecSable_ = false, avecEau_ = false;
    Champ poids_;
    Champ x_, q_;
    Champ2 g_;
    Champ s_;
    bool gpu_ = false, demande_ = false, cpuAJour_ = true, grilleAJour_ = false, imageAJour_ = false;
    sbx::gpu::Cible image8_;
    std::vector<std::uint8_t> image_;
    SbxVolumesCellules* volumes_ = nullptr;
    std::vector<std::uint8_t> prevu_, occupees_, vues_;
    std::vector<int> chassees_, places_, file_;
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
void materiaux(void* p, std::uint8_t* s) { monde(p)->champImage(s, 0); }
int inspecter(void* p, int x, int y, SbxPixel* px) { return monde(p)->inspecter(x, y, px); }
void statistique(void* p, char* t, int n) { monde(p)->statistique(t, n); }
int reglage(void* p, int i, int v) { return monde(p)->reglage(i, v); }
std::int64_t masseEau(void* p) { return monde(p)->eau(); }
SbxGrille grillePhysique(void* p) { return monde(p)->grille(); }
void remuer(void* p, const SbxContactEau* c, int n) { monde(p)->remuer(c, n); }
int occuper(void* p, const SbxBande* b, int n) { return monde(p)->occuper(b, n); }

int appuyer(void* p, const SbxAppuiSable* a, int n) { return monde(p)->appuyer(a,n); }
int travail(void* p, SbxEnergieAppui* e) { if (!e) return 0; *e = monde(p)->travail(); return 1; }
int transport(void* p, SbxEnergieTransport* b) { if (!b) return 0; *b=monde(p)->transport(); return 1; }
int energie(void* p, SbxEnergieMouillage* b) { if (!b) return 0; *b = monde(p)->energie(); return 1; }
int bilan(void* p, SbxEauSable* b) { if (!b) return 0; *b = monde(p)->bilan(); return 1; }
void saturations(void* p, std::uint8_t* o) { monde(p)->champImage(o, 1); }

const char* const NON_OUI[] = {"non", "oui"};
const char* const L_NON_OUI[] = {"NON", "OUI"};
const char* const V_TAILLE[] = {"grosse", "fine"};
const char* const L_TAILLE[] = {"GROSSES", "FINES"};
const SbxReglage REGLAGES[] = {
    {"gpu", "GPU", 2, NON_OUI, L_NON_OUI, 1},
    {"particule", "PARTICULES", 2, V_TAILLE, L_TAILLE, 0},
};
const int V_DEFAUT[] = {0, 0};
const SbxPrereglage PREREGLAGES[] = {{"pbf-particules", "PARTICULES PBF", V_DEFAUT}};

} // namespace

extern "C" const SbxMoteur sbx_moteur_pbf = {
    "pbf", "PBF", SBX_DETERMINISTE | SBX_ETAT_LOCAL, SBX_TOUS_MATERIAUX,
    SBX_BIT(SBX_EAU) | SBX_BIT(SBX_SABLE), NB_REGLAGES, REGLAGES, 1, PREREGLAGES,
    "calcul entier ; noyau de rayon 2 particules ; gravite 0.02 px ; vitesse max 0.8 particule par pas ; 4 iterations de densite, pression gardee d'un pas au suivant ; 320 ou 640 particules dans la largeur",
    creer, detruire, avancer, deposer, materiaux, inspecter, statistique, reglage, masseEau, grillePhysique, nullptr,
    remuer, occuper, nullptr, nullptr, bilan, saturations, energie, appuyer, travail, transport
};
