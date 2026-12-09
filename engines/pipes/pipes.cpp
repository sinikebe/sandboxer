// Moteur « tuyaux » : eau peu profonde par tuyaux virtuels, vue de dessus.
//
// Chaque pixel est une colonne vue d'en haut : une hauteur de sable et une
// profondeur d'eau. Quatre tuyaux relient chaque colonne à ses voisines ; le
// débit d'un tuyau garde son élan et accélère selon l'écart des surfaces
// (modèle de Mei, Decaudin et Hu, 2007). Le sable s'éboule quand sa pente
// dépasse le talus. Une scène se lit comme une carte : sable = terrain
// surélevé, eau = lac, roche = mur infranchissable, air = sol nu.
//
// Tout le calcul tient en deux passes par pas, écrites une seule fois
// (tuyaux.inc) pour le CPU et la carte graphique, en entiers : les deux
// donnent la même grille, et l'eau comme le sable sont conservés à l'unité près.
//
// Réglages :
//   gpu          non / oui               à chaud   passes calculées par la carte graphique
//   frottement   faible / moyen / fort   à chaud   perte d'élan des tuyaux (vagues plus ou moins longues)
#include "chaleur_pores.hpp"
#include "appuis.hpp"
#include "sol_charge.hpp"
#include <unordered_map>
#include <string>

#include <cstdio>
#include <cstring>
#include <new>

namespace {

using namespace sbx::noyau;

enum { R_GPU, R_FROTTEMENT, NB_REGLAGES };
const int NIVEAU = 256;               // unités par niveau de hauteur
const int EAU_SCENE = 16 * NIVEAU;    // profondeur d'un pixel d'eau de la scène
const int SABLE_SCENE = 24 * NIVEAU;  // hauteur d'un pixel de sable de la scène
const int DEPOT = 2 * NIVEAU;         // ajout du pinceau par dépôt
const int TALUS = 160;                // pente du sable au repos : 0,625 niveau par pixel
const int SEUIL = NIVEAU / 4;         // profondeur à partir de laquelle l'eau se voit
const int FROTTEMENTS[] = {7, 6, 4};  // le débit perd 1/128, 1/64 ou 1/16 par pas

struct Noyau {
    isampler2D T, F, N;
    ivec2 taille, centre;
    int absorption = 0, phasePores = 0;
    int frottement = 6, talus = TALUS, seuil = SEUIL, rayon = 0, mince = NIVEAU / 8;
    ivec4 quantite;
#define SBX_NOYAU(...) __VA_ARGS__
#include "../gpu/pores.inc"
#include "tuyaux.inc"
#undef SBX_NOYAU
};

const char* const TEXTE =
#define SBX_NOYAU(...) #__VA_ARGS__
#include "../gpu/pores.inc"
#include "tuyaux.inc"
#undef SBX_NOYAU
    ;
const char* const DECLARATIONS =
    "uniform isampler2D E; uniform isampler2D N; uniform isampler2D T; uniform isampler2D F; uniform ivec2 taille; uniform ivec2 centre;"
    "uniform int absorption; uniform int phasePores; uniform int frottement; uniform int talus; uniform int seuil; uniform int rayon; uniform int mince; uniform ivec4 quantite;";

struct Programmes {
    bool essaye = false, ok = false;
    GLuint debits = 0, hauteurs = 0, pores = 0, chaleur = 0, transport = 0, freiner = 0, depot = 0, image = 0;
} programmes;

bool preparerProgrammes() {
    auto& p = programmes;
    if (p.essaye) return p.ok;
    p.essaye = true;
    p.debits = compilerPasse(DECLARATIONS, TEXTE, "passeDebits");
    p.hauteurs = compilerPasse(DECLARATIONS, TEXTE, "passeHauteurs");
    const std::string thermique = std::string(TEXTE) + REDUIRE_CHALEUR;
    const std::string vol=std::string(TEXTE) + "\n#define energieAuPixel energieVol\n" + REDUIRE_CHALEUR;
    p.transport=compilerPasse(DECLARATIONS,vol.c_str(),"passeChaleur");
    p.freiner = compilerPasse(DECLARATIONS, TEXTE, "passeFreinPores");
    p.chaleur = compilerPasse(DECLARATIONS, thermique.c_str(), "passeChaleur");
    p.pores = compilerPasse(DECLARATIONS, TEXTE, "passePores");
    p.depot = compilerPasse(DECLARATIONS, TEXTE, "passeDepot");
    p.image = compilerPasse(DECLARATIONS, TEXTE, "passeImage", OCTETS);
    return p.ok = p.debits && p.hauteurs && p.pores && p.chaleur && p.transport && p.freiner && p.depot && p.image;
}

class Monde {
public:
    ~Monde() { couperGpu(false); }

    bool initialiser(const SbxScene& s, const int* v) {
        static const int defaut[NB_REGLAGES] = {0, 0};
        if (!v) v = defaut;
        if (v[R_GPU] < 0 || v[R_GPU] > 1 || v[R_FROTTEMENT] < 0 || v[R_FROTTEMENT] > 2) return false;
        w_ = s.largeur; h_ = s.hauteur;
        empreintes_ = (s.interactions & SBX_EMPREINTES) != 0;
        absorption_ = (s.interactions & SBX_ABSORPTION) != 0;
        if (absorption_) { chaleur_.creer(w_, h_); transport_.creer(w_, h_); }
        t_.creer(w_, h_);
        f_.creer(w_, h_);
        zone_.creer(w_, h_, false);
        change_.creer(w_, h_, true);  // tout est à calculer au premier pas
        honore_.assign(t_.lu.size(), 0);
        for (std::size_t i = 0; i < t_.lu.size(); ++i) {
            const int m = s.materiaux[i] & 3;
            avecSable_ |= m == SBX_SABLE; avecEau_ |= m == SBX_EAU;
            t_.lu[i] = ivec4(m == SBX_SABLE ? SABLE_SCENE : 0, m == SBX_EAU ? EAU_SCENE : 0, m == SBX_ROCHE ? 1 : 0, 0);
        }
        image_.resize(t_.lu.size() * 4);
        frottement_ = v[R_FROTTEMENT];
        demande_ = v[R_GPU] != 0;
        if (demande_) activerGpu();
        return true;
    }

    void avancer(int n) {
        sbx::gpu::Session session;
        for (int i = 0; i < n; ++i) {
            if (gpu_) {
                lancer(programmes.debits, f_);
                lancer(programmes.hauteurs, t_);
                if (absorption_ && avecSable_ && avecEau_) {
                    lancer(programmes.pores, t_);
                    lancer(programmes.chaleur, chaleur_.totaux);
                    lancer(programmes.transport, transport_.totaux);
                    lancer(programmes.freiner, f_);
                }
            } else {
                pasCpu();
                if (absorption_ && avecSable_ && avecEau_) poresCpu();
            }
            phasePores_ = (phasePores_ + 1) & 3;
            ++pasAppuis_;
        }
        if (gpu_) glFinish();
        imageAJour_ = false;
    }

    void deposer(int x, int y, int r, int m) {
        if (m != SBX_EAU && m != SBX_SABLE) return;
        avecSable_ |= m == SBX_SABLE; avecEau_ |= m == SBX_EAU;
        if (m==SBX_SABLE && empreintes_) {
            // Le matériau ajouté sous une semelle peut la soulever ; il ne
            // réinitialise pas les appuis des colonnes restées à distance.
            for (auto& entree:solsCharges_) {
                const auto dx=std::int64_t(entree.first % w_)-x, dy=std::int64_t(entree.first / w_)-y;
                if (dx*dx+dy*dy<=std::int64_t(r)*r) entree.second.depot();
            }
        }
        centre_ = ivec2(x, y);
        rayon_ = r;
        quantite_ = m == SBX_EAU ? ivec4(0, DEPOT, 0, 0) : ivec4(DEPOT, 0, 0, 0);
        imageAJour_ = false;
        if (gpu_) {
            sbx::gpu::Session session;
            lancer(programmes.depot, t_);
        } else {
            // Sur place : la passe ne lit que la maille qu'elle écrit.
            Noyau k = noyau();
            for (int j = std::max(y - r, 0); j <= std::min(y + r, h_ - 1); ++j)
                for (int i = std::max(x - r, 0); i <= std::min(x + r, w_ - 1); ++i) {
                    const std::size_t c = std::size_t(j) * w_ + i;
                    t_.lu[c] = t_.ecrit[c] = k.passeDepot(ivec2(i, j));
                    change_.actives[std::size_t(j / Tuiles::COTE) * change_.tw + i / Tuiles::COTE] = 1;
                }
        }
    }

    // Matériau visible (et nuance, si demandée) de chaque pixel. L'image est
    // gardée tant que le monde ne change pas : la coquille demande les deux.
    void image(std::uint8_t* materiaux, std::uint8_t* nuances, std::uint8_t* saturations = nullptr) {
        const std::size_t n = t_.lu.size();
        if (!imageAJour_) {
            if (gpu_) {
                sbx::gpu::Session session;
                glUseProgram(programmes.image);
                uniformes(programmes.image);
                sbx::gpu::dessiner(image8_);
                sbx::gpu::relire(image8_, image_.data());
            } else {
                Noyau k = noyau();
#pragma omp parallel for schedule(static)
                for (int y = 0; y < h_; ++y)
                    for (int x = 0; x < w_; ++x) {
                        const ivec4 v = k.passeImage(ivec2(x, y));
                        const std::size_t i = std::size_t(y) * w_ + x;
                        image_[4 * i] = std::uint8_t(v.x);
                        image_[4 * i + 1] = std::uint8_t(v.y);
                        image_[4 * i + 2] = std::uint8_t(v.z);
                    }
            }
            imageAJour_ = true;
        }
        for (std::size_t i = 0; i < n; ++i) {
            if (materiaux) materiaux[i] = image_[4 * i];
            if (nuances) nuances[i] = image_[4 * i + 1];
            if (saturations) saturations[i] = image_[4 * i + 2];
        }
    }

    int inspecter(int x, int y, SbxPixel* px) {
        if (x < 0 || y < 0 || x >= w_ || y >= h_) return 0;
        relire();
        const ivec4 v = t_.lu[std::size_t(y) * w_ + x];
        px->materiau = std::uint8_t(v.z == 1 ? SBX_ROCHE : v.y >= SEUIL ? SBX_EAU : v.x > 0 ? SBX_SABLE : SBX_AIR);
        px->a_etat = 0; px->temperature = 0; px->humidite = 0;
        px->saturation = px->materiau == SBX_SABLE ? std::uint8_t(Noyau{}.saturationPores(v.w, v.x / 4)) : 0;
        return 1;
    }

    void sommes(std::int64_t& sable, std::int64_t& eau) {
        relire();
        sable = eau = 0;
        for (const ivec4& v : t_.lu) { sable += v.x; eau += std::int64_t(v.y) + v.w; }
    }

    int appuyer(const SbxAppuiSable* appuis, int n) {
        if (!empreintes_ || !appuis || n<=0) return 0;
        sbx::gpu::Session session;
        relire();
        if (gpu_) f_.versCpu();
        int acceptes=0;
        const double avant=travail_.external_work;
        for (int i=0;i<n;++i) {
            const auto& a=appuis[i];
            if (!appuiValide(a,w_,h_)) continue;
            bool porte=false;
            for (int x=a.x0;x<a.x1;++x) {
                const int src=a.y*w_+x;
                const ivec4 sol=t_.lu[src];
                if (sol.z==1 || sol.x==0) continue;
                porte=true;
                auto& support=solsCharges_[src];
                support.eroder(std::min(sol.x,std::max(0,f_.lu[src].w-1)));
                support.prendreAppui(pasAppuis_,sol.x);
                const int durete=support.durete(sol.x);
                if (durete>=5) continue;
                // En plan, la semelle occupe la bande horizontale x0..x1.
                // Le sable refoule sur l'une des quatre faces qui en sort.
                const int cote=a.sens ? a.sens : x-a.x0 < a.x1-1-x ? -1 : 1;
                const ivec2 voisins[4]={{x+cote,a.y},{x-cote,a.y},{x,a.y-1},{x,a.y+1}};
                int dest=-1;
                for (auto v:voisins) {
                    if (v.x<0||v.x>=w_||v.y<0||v.y>=h_||(v.y==a.y&&v.x>=a.x0&&v.x<a.x1)) continue;
                    const int j=v.y*w_+v.x;
                    if (t_.lu[j].z!=1 && (dest<0 || t_.lu[j].x<t_.lu[dest].x)) dest=j;
                }
                if (dest<0) continue;
                const ivec4 voisin=t_.lu[dest];
                const double saturation=sol.x>=4 ? 4.*sol.w/sol.x : 0.;
                const double force=double(a.pression)*h_*(2.5*NIVEAU);
                // Huit hauteurs de sable forment un paquet de deux pores,
                // fort et faible. Les stocks de liaison sont transportés.
                int q=int(std::min({double(sol.x),1024.,double(a.pression)*h_*72/
                                      (1.+.45*durete+saturation)}))/8*8;
                if (voisin.x>2147483647-q) continue;
                auto calcul=noyau();
                for (;q>=8;q=(q/16)*8) {
                    const ivec2 pores=calcul.poresEmportes(sol,0,q);
                    const int liee=pores.x+pores.y;
                    const ivec4 depart(sol.x-q,sol.y,sol.z-2*pores.y,sol.w-liee);
                    const ivec4 arrive(voisin.x+q,voisin.y,voisin.z+2*pores.y,voisin.w+liee);
                    // Variation du moment du sable sec, de la réserve liée
                    // et de l'eau libre au-dessus des deux substrats.
                    const double dpEau=double(q)*(arrive.w-depart.w)+double(liee)*(voisin.x-sol.x)
                                      +2.*q*(voisin.y-sol.y);
                    const double dp=5.*q*(voisin.x-sol.x+q)+dpEau;
                    const int course=support.enfoncement(sol.x,depart.x);
                    if (course==0) break;
                    const double work=2.*course*force;
                    const double seuil=double(q)*NIVEAU*(.2+.22*durete+saturation);
                    if (work<dp+seuil) continue;
                    t_.lu[src]=depart; t_.lu[dest]=arrive;
                    t_.ecrit[src]=depart; t_.ecrit[dest]=arrive;
                    support.abaisser(depart.x);
                    support.eroder(depart.x);
                    support.tasser(depart.x,durete+1);
                    support.chaleur+=work-dp;
                    f_.lu[src].w=f_.ecrit[src].w=depart.x+1;
                    for (int j:{src,dest}) change_.actives[std::size_t((j/w_)/Tuiles::COTE)*change_.tw+(j%w_)/Tuiles::COTE]=1;
                    travail_.external_work+=work; travail_.potential+=dp;
                    // Perspective de l'eau seule : part du travail total de la
                    // semelle qui change l'altitude des deux couches d'eau.
                    if (absorption_) travailExterneEau_+=dpEau;
                    break;
                }
            }
            acceptes+=porte;
        }
        if (travail_.external_work!=avant) {
            if (gpu_) { t_.versGpu(); f_.versGpu(); }
            imageAJour_=false;
        }
        return acceptes;
    }
    SbxEnergieAppui travail() const {
        auto b=travail_;
        for (const auto& entree:solsCharges_) b.thermal+=entree.second.chaleur;
        return b;
    }
    SbxEnergieTransport transport() {
        const auto v = transport_.bilan(gpu_);
        SbxEnergieTransport b{};
        const double unite = 1.;
        b.potential = unite*v.potential + travailExterneEau_;
        b.kinetic = unite*v.kinetic; b.thermal = unite*v.surface;
        b.carrier_work = unite*v.thermal; b.external_work = travailExterneEau_;
        return b;
    }
    SbxEnergieMouillage energie() { return chaleur_.bilan(gpu_); }

    SbxEauSable bilan() {
        relire();
        SbxEauSable b{};
        for (const ivec4& v : t_.lu) { b.libre += v.y; b.retenue += v.w; }
        return b;
    }

    // Écart entre la plus haute et la plus basse surface d'eau, en niveaux
    // (arrondi au-dessus), sur les colonnes qui portent au moins un niveau d'eau.
    int relief() {
        relire();
        int bas = 0, haut = -1;
        for (const ivec4& v : t_.lu) {
            if (v.z == 1 || v.y < NIVEAU) continue;
            const int s = v.x + v.y;
            if (haut < 0) bas = haut = s;
            bas = std::min(bas, s); haut = std::max(haut, s);
        }
        return haut < 0 ? -1 : (haut - bas + NIVEAU - 1) / NIVEAU;
    }

    void statistique(char* t, int n) {
        if (demande_) std::snprintf(t, std::size_t(n), "%s", gpu_ ? sbx::gpu::description() : sbx::gpu::disponible() ? "GPU REFUSE" : sbx::gpu::description());
        else if (n > 0) t[0] = 0;
    }

    int reglage(int i, int v) {
        switch (i) {
        case R_GPU:
            if (v == 1 && !gpu_) { demande_ = true; activerGpu(); }
            else if (v == 0) { demande_ = false; couperGpu(true); }
            return gpu_;
        case R_FROTTEMENT:
            if (v >= 0 && v <= 2 && v != frottement_) { frottement_ = v; change_.remplir(true); }
            return frottement_;
        }
        return -1;
    }

private:
    // ---- Pas sur CPU ----
    // Même calcul que les deux passes de la carte, maille pour maille, mais :
    //   - seules les tuiles où quelque chose a changé au pas précédent, et
    //     leurs voisines, sont recalculées : ailleurs, les mêmes entrées
    //     redonneraient les mêmes valeurs ;
    //   - la fraction « honore » de chaque maille est calculée une fois et
    //     gardée dans le z des tuyaux le temps de la passe des hauteurs.
    void pasCpu() {
        zone_.dilater(change_);
        change_.remplir(false);
        Noyau k = noyau();
        const int tw = zone_.tw;
        unsigned char* change = change_.actives.data();
        {
            const ivec4* avant = f_.lu.data();
            ivec4* apres = f_.ecrit.data();
            parTuiles(zone_, [&](int x0, int x1, int y) {
                for (int x = x0; x < x1; ++x) {
                    const std::size_t c = std::size_t(y) * w_ + x;
                    const ivec4 n = k.passeDebits(ivec2(x, y));
                    if (!(n == avant[c])) change[std::size_t(y / Tuiles::COTE) * tw + x / Tuiles::COTE] = 1;
                    apres[c] = n;
                }
            });
            f_.echanger(false);
        }
        k.F = f_.cpu();
        {
            ivec4* f = f_.lu.data();
            int* garde = honore_.data();
            parTuiles(zone_, [&](int x0, int x1, int y) {
                for (int x = x0; x < x1; ++x) garde[std::size_t(y) * w_ + x] = k.honore(ivec2(x, y)) + 1;
            });
            parTuiles(zone_, [&](int x0, int x1, int y) {
                for (int x = x0; x < x1; ++x) f[std::size_t(y) * w_ + x].z = garde[std::size_t(y) * w_ + x];
            });
            const ivec4* avant = t_.lu.data();
            ivec4* apres = t_.ecrit.data();
            parTuiles(zone_, [&](int x0, int x1, int y) {
                for (int x = x0; x < x1; ++x) {
                    const std::size_t c = std::size_t(y) * w_ + x;
                    const ivec4 n = k.passeHauteurs(ivec2(x, y));
                    if (!(n == avant[c])) change[std::size_t(y / Tuiles::COTE) * tw + x / Tuiles::COTE] = 1;
                    apres[c] = n;
                }
            });
            t_.echanger(false);
            parTuiles(zone_, [&](int x0, int x1, int y) {
                for (int x = x0; x < x1; ++x) f[std::size_t(y) * w_ + x].z = 0;
            });
        }
    }

    void poresCpu() {
        Noyau k = noyau();
        // Chaque tuile appartient à un seul fil, y compris pour le réveil.
#pragma omp parallel for schedule(static)
        for (int ty = 0; ty < change_.th; ++ty) {
            for (int y = ty * Tuiles::COTE; y < std::min(h_, (ty + 1) * Tuiles::COTE); ++y)
                for (int x = 0; x < w_; ++x) {
                    const std::size_t i = std::size_t(y) * w_ + x;
                    const auto r = k.effetPores(ivec2(x, y));
                    chaleur_.ajouter(x, y, r.energie);
                    transport_.ajouter(x,y,r.transport);
                    const ivec4 v = r.matiere;
                    if (!(v == t_.lu[i])) change_.actives[std::size_t(ty) * change_.tw + x / Tuiles::COTE] = 1;
                    t_.ecrit[i] = v;
                }
        }
        k.N = {t_.ecrit.data(), w_};
#pragma omp parallel for schedule(static)
        for (int by = 0; by < h_; by += ChaleurPores::cote)
            for (int y = by; y < std::min(h_, by + ChaleurPores::cote); ++y)
                for (int x = 0; x < w_; ++x) {
                    const ivec2 p(x, y);
                    const ivec4 f = k.passeFreinPores(p);
                    const int perte = k.chaleurConduites(p, f);
                    chaleur_.ajouter(x, y, ivec4(0, -perte, 0, perte));
                    f_.ecrit[std::size_t(y) * w_ + x] = f;
                }
        t_.echanger(false);
        f_.echanger(false);
    }

    Noyau noyau() const {
        Noyau k;
        k.T = t_.cpu(); k.F = f_.cpu();
        k.absorption = absorption_; k.phasePores = phasePores_;
        k.taille = ivec2(w_, h_);
        k.centre = centre_; k.rayon = rayon_; k.quantite = quantite_;
        k.frottement = FROTTEMENTS[frottement_];
        return k;
    }
    void uniformes(GLuint p) {
        const bool apresMouillage = p == programmes.chaleur || p == programmes.transport || p == programmes.freiner;
        sbx::gpu::lier(p, "T", 0, apresMouillage ? t_.cibles[1 - t_.courante].texture : t_.texture());
        sbx::gpu::lier(p, "N", 3, t_.texture());
        sbx::gpu::lier(p, "F", 1, f_.texture());
        sbx::gpu::lier(p,"E",2,p==programmes.transport ? transport_.totaux.texture() : chaleur_.totaux.texture());
        glUniform2i(glGetUniformLocation(p, "taille"), w_, h_);
        glUniform2i(glGetUniformLocation(p, "centre"), centre_.x, centre_.y);
        glUniform1i(glGetUniformLocation(p, "absorption"), absorption_);
        glUniform1i(glGetUniformLocation(p, "phasePores"), phasePores_);
        glUniform1i(glGetUniformLocation(p, "frottement"), FROTTEMENTS[frottement_]);
        glUniform1i(glGetUniformLocation(p, "talus"), TALUS);
        glUniform1i(glGetUniformLocation(p, "seuil"), SEUIL);
        glUniform1i(glGetUniformLocation(p, "rayon"), rayon_);
        glUniform1i(glGetUniformLocation(p, "mince"), NIVEAU / 8);
        glUniform4i(glGetUniformLocation(p, "quantite"), quantite_.x, quantite_.y, quantite_.z, quantite_.w);
    }
    void lancer(GLuint p, Champ& sortie) {
        glUseProgram(p);
        uniformes(p);
        sbx::gpu::dessiner(sortie.cibles[1 - sortie.courante]);
        sortie.echanger(true);
        cpuAJour_ = false;
    }
    void activerGpu() {
        if (gpu_ || !sbx::gpu::disponible()) return;
        sbx::gpu::Session session;
        if (!preparerProgrammes()) return;
        if ((absorption_ && !(chaleur_.totaux.creerGpu() && transport_.totaux.creerGpu())) || !t_.creerGpu() || !f_.creerGpu() || !sbx::gpu::creerCible(image8_, w_, h_, sbx::gpu::OCTETS4)) {
            chaleur_.totaux.detruireGpu(); transport_.totaux.detruireGpu(); t_.detruireGpu(); f_.detruireGpu(); sbx::gpu::detruireCible(image8_);
            return;
        }
        t_.versGpu(); f_.versGpu(); if (absorption_) { chaleur_.totaux.versGpu(); transport_.totaux.versGpu(); }
        gpu_ = true;
        cpuAJour_ = true;
    }
    void couperGpu(bool garder) {
        if (!gpu_) return;
        sbx::gpu::Session session;
        if (garder) { t_.versCpu(); f_.versCpu(); if (absorption_) { chaleur_.totaux.versCpu(); transport_.totaux.versCpu(); } }
        change_.remplir(true);  // les exemplaires « écrits » du CPU ne sont plus à jour
        chaleur_.totaux.detruireGpu(); transport_.totaux.detruireGpu(); t_.detruireGpu(); f_.detruireGpu(); sbx::gpu::detruireCible(image8_);
        gpu_ = false;
    }
    // Ramène le terrain en mémoire pour le lire (mesures, inspection).
    void relire() {
        if (!gpu_ || cpuAJour_) return;
        sbx::gpu::Session session;
        t_.versCpu();
        cpuAJour_ = true;
    }

    ChaleurPores chaleur_, transport_;
    double travailExterneEau_ = 0;
    bool empreintes_ = false;
    std::uint64_t pasAppuis_ = 0;
    std::unordered_map<int,SolCharge> solsCharges_;
    SbxEnergieAppui travail_{};
    bool avecSable_ = false, avecEau_ = false;
    bool absorption_ = false;
    int phasePores_ = 0;
    int w_ = 0, h_ = 0, frottement_ = 0, rayon_ = 0;
    ivec2 centre_;
    ivec4 quantite_;
    Champ t_, f_;
    Tuiles zone_, change_;
    std::vector<int> honore_;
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
void materiaux(void* p, std::uint8_t* s) { monde(p)->image(s, nullptr); }
void nuances(void* p, std::uint8_t* s) { monde(p)->image(nullptr, s); }
int inspecter(void* p, int x, int y, SbxPixel* px) { return monde(p)->inspecter(x, y, px); }
void statistique(void* p, char* t, int n) { monde(p)->statistique(t, n); }
int reglage(void* p, int i, int v) { return monde(p)->reglage(i, v); }
std::int64_t masseEau(void* p) { std::int64_t s, e; monde(p)->sommes(s, e); return e; }
std::int64_t masseSable(void* p) { std::int64_t s, e; monde(p)->sommes(s, e); return s; }
int appuyer(void* p, const SbxAppuiSable* a, int n) { return monde(p)->appuyer(a,n); }
int travail(void* p, SbxEnergieAppui* e) { if (!e) return 0; *e = monde(p)->travail(); return 1; }
int transport(void* p, SbxEnergieTransport* b) { if (!b) return 0; *b=monde(p)->transport(); return 1; }
int energie(void* p, SbxEnergieMouillage* b) { if (!b) return 0; *b = monde(p)->energie(); return 1; }
int bilan(void* p, SbxEauSable* b) { if (!b) return 0; *b = monde(p)->bilan(); return 1; }
void saturations(void* p, std::uint8_t* o) { monde(p)->image(nullptr, nullptr, o); }
int reliefEau(void* p) { return monde(p)->relief(); }

const char* const NON_OUI[] = {"non", "oui"};
const char* const L_NON_OUI[] = {"NON", "OUI"};
const char* const V_FROTTEMENT[] = {"faible", "moyen", "fort"};
const char* const L_FROTTEMENT[] = {"FAIBLE", "MOYEN", "FORT"};
const SbxReglage REGLAGES[] = {
    {"gpu", "GPU", 2, NON_OUI, L_NON_OUI, 1},
    {"frottement", "FROTTEMENT", 3, V_FROTTEMENT, L_FROTTEMENT, 1},
};
const int V_DEFAUT[] = {0, 0};
const SbxPrereglage PREREGLAGES[] = {{"tuyaux", "TUYAUX VUE DE DESSUS", V_DEFAUT}};

} // namespace

extern "C" const SbxMoteur sbx_moteur_tuyaux = {
    "tuyaux", "TUYAUX", SBX_DETERMINISTE | SBX_VUE_DESSUS, SBX_TOUS_MATERIAUX,
    SBX_BIT(SBX_EAU) | SBX_BIT(SBX_SABLE), NB_REGLAGES, REGLAGES, 1, PREREGLAGES,
    "vue de dessus ; 256 unites par niveau ; eau 16 niveaux, sable 24 niveaux par pixel de scene ; talus 0.625 ; gain des tuyaux 5/16",
    creer, detruire, avancer, deposer, materiaux, inspecter, statistique, reglage, masseEau, nullptr, masseSable,
    nullptr, nullptr, reliefEau, nuances, bilan, saturations, energie, appuyer, travail, transport
};
