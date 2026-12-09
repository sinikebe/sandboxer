// Moteur Margolus : un seul cœur de blocs 2 × 2 et quatre réglages (issue #33).
//
//   état local   non / oui      à la création   température et humidité suivent chaque pixel
//   tuiles       non / oui      à la création   tuiles actives de 32 × 32 : ne change que le coût
//   surface      non / oui      à chaud         l'eau qu'un jet de sable soulève va à la surface (issue #14)
//   niveau       aucun / union / flux   à chaud  mise à niveau de l'eau (issue #24)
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
#include "sbx_interne.h"
#include "pression.h"
#include "blocks/sand_loads.hpp"
#include "sillage_pixels.hpp"
#include "volumes_cellules.h"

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

enum { R_ETAT, R_TUILES, R_SURFACE, R_NIVEAU, NB_REGLAGES };
enum { N_AUCUN, N_UNION, N_FLUX, NB_NIVEAUX };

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
// La permutation conserve chaque matériau. La passe optionnelle de mouillage
// transfère séparément le volume d’eau entre ses pixels libres et les pores.
std::uint8_t permutationBloc(unsigned s, unsigned alea, unsigned liens = 0) {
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
        if (!(liens & (1u << src[0])) && coule(0, 3) && coule(0, 1)) { std::swap(src[0], src[3]); bouge = true; }
        else if (!(liens & (1u << src[1])) && coule(1, 2) && coule(1, 0)) { std::swap(src[1], src[2]); bouge = true; }
    }
    const bool sur = !bouge;
    if ((sur || (alea & 3u)) && eau_et_air(mat(0), mat(1))) std::swap(src[0], src[1]);
    if ((sur || ((alea >> 2) & 3u)) && eau_et_air(mat(2), mat(3))) std::swap(src[2], src[3]);
    return std::uint8_t(src[0] | src[1] << 2 | src[2] << 4 | src[3] << 6);
}

void remplirTables() {
    bool ok = true;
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
        }
        INERTE[s] = inerte;
    }
    construire_surface();
    tablesValides = ok;
}

// Une seule fois par processus, même si deux fils créent un monde en même temps.
void construireTables() {
    static const bool fait = (remplirTables(), true);
    (void)fait;
}

inline std::uint32_t emballer(std::int16_t temperature, std::uint8_t humidite) {
    return std::uint32_t(std::uint16_t(temperature)) | std::uint32_t(humidite) << 16;
}

class Monde {
public:
    virtual ~Monde() { sbx_liberer_volumes(volumes_); }
    virtual bool initialiser(const SbxScene& s, const int* valeurs) = 0;
    virtual void avancer(int n) = 0;
    virtual void deposer(int cx, int cy, int r, int m) = 0;
    SbxVolumesCellules* volumes_ = nullptr;
    virtual int occuper(const SbxBande*, int) = 0;
    virtual void sillage(SbxContactEau c) = 0;
    virtual void materiaux(std::uint8_t* sortie) = 0;
    virtual int inspecter(int x, int y, SbxPixel* p) = 0;
    virtual SbxEauSable bilanEau() const = 0;
    virtual SbxEnergieMouillage energieMouillage() const = 0;
    virtual SbxEnergieTransport energieTransport() const = 0;
    virtual int appuyer(const SbxAppuiSable*, int n) = 0;
    virtual SbxEnergieAppui energieAppuis() const = 0;
    virtual void saturations(std::uint8_t* sortie) const = 0;
    virtual void statistique(char* texte, int taille) = 0;
    virtual int reglage(int indice, int nouveau) = 0;
};

template <bool Etat, bool Tuiles>
class Coeur final : public Monde {
public:
    ~Coeur() override { if (pressionPrete_) pression_libere(&p_); }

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
        eauPoreuse_.initialize(g_, s, Tuiles ? changements_.size() : std::size_t(g_.hp));
        appuis_.initialize(g_, s);
        graine_ = s.graine ? s.graine : 1;
        surface_ = valeurs[R_SURFACE] != 0;
        niveau_ = valeurs[R_NIVEAU];
        if (niveau_ == N_UNION && !preparerUnion()) return false;
        if (niveau_ == N_FLUX) preparerFlux();
        return true;
    }

    void avancer(int n) override {
        for (int k = 0; k < n; ++k) {
            const std::uint32_t pas = pas_++;
            const std::uint32_t sel = sel_du_pas(graine_, pas);
            const int phase = int(pas & 1u);
            if (niveau_ == N_FLUX && !fileFlux_.empty()) fluxLocal();
            const long cas = (eauPoreuse_.active() || appuis_.active())
                ? (surface_ ? blocs<true, true>(sel, phase) : blocs<false, true>(sel, phase))
                : (surface_ ? blocs<true, false>(sel, phase) : blocs<false, false>(sel, phase));
            if (cas) placerEauSoulevee(pas);
            if (eauPoreuse_.active()) eauPoreuse_.resolveImpacts(g_);
            // Au repos, la passe est suspendue : une passe qui n'a rien déplacé
            // ne déplacera rien non plus tant qu'aucun pixel n'a changé de ligne.
            // Une passe de sûreté reste faite tous les NIVEAU_PERIODE_CALME pas.
            const bool attendre = calme_ && pas - dernierePasse_ < NIVEAU_PERIODE_CALME;
            if (niveau_ == N_UNION) {
                if (pas % UNION_PERIODE == 0 && !attendre) {
                    calme_ = passeUnion(pas) == 0;
                    dernierePasse_ = pas;
                }
            } else if (niveau_ == N_FLUX && --compteFlux_ <= 0) {
                if (!attendre) {
                    passeFlux();
                    calme_ = derniersTransferts_ == 0;
                    dernierePasse_ = pas;
                }
                compteFlux_ = derniersTransferts_ ? FLUX_PERIODE_ACTIVE : FLUX_PERIODE_REPOS;
            }
        }
    }

    void deposer(int cx, int cy, int r, int m) override {
        if (m < SBX_EAU || m > SBX_ROCHE) return;
        bool pose = false;
        for (int y = std::max(0, cy - r); y <= std::min(g_.h - 1, cy + r); ++y)
            for (int x = std::max(0, cx - r); x <= std::min(g_.w - 1, cx + r); ++x) {
                if ((x - cx) * (x - cx) + (y - cy) * (y - cy) > r * r) continue;
                const int c = indice(x, y);
                if (g_.c[c] != AIR) continue;
                g_.c[c] = std::uint8_t(m);
                if (m == EAU && eauPoreuse_.active()) eauPoreuse_.depositWater(c, 180);
                if (Etat) etat_[c] = emballer(m == SBX_SABLE ? 220 : 180, 0);
                if (Tuiles) reveiller(x + 1, y + 1);
                pose = true;
            }
        // Un dépôt peut rompre l'équilibre : la passe de flux repasse bientôt.
        if (pose) { compteFlux_ = std::min<int>(compteFlux_, FLUX_PERIODE_ACTIVE); calme_ = false; }
    }

    int occuper(const SbxBande* b, int n) override {
        static const SbxAccesCellules acces{
            [](void* p, int i) { auto& w = *static_cast<Coeur*>(p); return int(w.g_.c[w.caseMonde(i)]); },
            [](void* p, int i, int j) {
                auto& w = *static_cast<Coeur*>(p);
                const int a = w.caseMonde(i), b = w.caseMonde(j);
                std::swap(w.g_.c[a], w.g_.c[b]);
                if (Etat) std::swap(w.etat_[a], w.etat_[b]);
                w.eauPoreuse_.imposedSwap(a, b, w.g_.c[b], w.g_.c[a], w.g_.ligne);
                w.appuis_.swap(a, b);
                w.edition(i); w.edition(j);
            },
            [](void* p, int i, int bloque) {
                auto& w = *static_cast<Coeur*>(p);
                w.g_.c[w.caseMonde(i)] = bloque ? ROCHE : AIR;
                w.edition(i);
            }
        };
        return sbx_volumes_cellules(&volumes_, g_.w, g_.h, b, n, &acces, this);
    }
    void sillage(SbxContactEau c) override {
        sbx::sillagePixels(g_.w, g_.h, c,
            [&](int x, int y) {
                SbxPixel p{};
                inspecter(x, y, &p);
                return p.materiau;
            },
            [&](int x, int y, int nx, int ny) {
                echangerEauAir(indice(x, y), indice(nx, ny));
                calme_ = false;
                compteFlux_ = std::min<int>(compteFlux_, FLUX_PERIODE_ACTIVE);
            });
    }
    void materiaux(std::uint8_t* sortie) override {
        for (int y = 0; y < g_.h; ++y)
            std::memcpy(sortie + std::size_t(y) * g_.w, g_.c + indice(0, y), std::size_t(g_.w));
        sbx_marquer_corps(volumes_, sortie);
    }

    int appuyer(const SbxAppuiSable* charges, int n) override {
        return appuis_.apply(g_, Etat ? etat_.data() : nullptr, eauPoreuse_, charges, n,
            [&](int x, int y) { return sbx_case_occupee(volumes_, y * g_.w + x); },
            [&](int k) { edition((k / g_.ligne - 1) * g_.w + k % g_.ligne - 1); });
    }
    SbxEnergieAppui energieAppuis() const override { return appuis_.energy(); }
    SbxEauSable bilanEau() const override { return eauPoreuse_.water(g_); }
    SbxEnergieTransport energieTransport() const override { return eauPoreuse_.transportEnergy(); }
    SbxEnergieMouillage energieMouillage() const override { return eauPoreuse_.energy(); }
    void saturations(std::uint8_t* sortie) const override { eauPoreuse_.readSaturation(g_, sortie); }

    int inspecter(int x, int y, SbxPixel* p) override {
        if (x < 0 || y < 0 || x >= g_.w || y >= g_.h) return 0;
        const int c = indice(x, y);
        if (sbx_case_occupee(volumes_, y * g_.w + x)) { *p = {SBX_CORPS, 0, 0, 0}; return 1; }
        p->materiau = g_.c[c];
        p->a_etat = Etat;
        p->temperature = Etat ? eauPoreuse_.temperature(g_.c[c], c, std::int16_t(etat_[c] & 0xffffu), appuis_.grainHeat(c)) : 0;
        p->saturation = eauPoreuse_.saturation(g_.c[c], c);
        p->humidite = Etat ? std::uint8_t(etat_[c] >> 16) : std::uint8_t(0);
        return 1;
    }

    void statistique(char* texte, int taille) override {
        std::string t;
        char morceau[64];
        if (niveau_ == N_UNION) { std::snprintf(morceau, sizeof morceau, "PIXELS DEPLACES %ld", deplaces_); t = morceau; }
        if (niveau_ == N_FLUX) { std::snprintf(morceau, sizeof morceau, "FLUX %llu", transferts_); t = morceau; }
        if (Tuiles) {
            std::snprintf(morceau, sizeof morceau, "%sTUILES %.0f%%", t.empty() ? "" : "  ",
                          100.0 * visitees_ / double(colonnes_ * rangees_));
            t += morceau;
        }
        std::snprintf(texte, std::size_t(taille), "%s", t.c_str());
    }

    int reglage(int i, int v) override {
        switch (i) {
        case R_ETAT: return Etat;
        case R_TUILES: return Tuiles;
        case R_SURFACE:
            if (v >= 0) surface_ = v != 0;
            return surface_;
        case R_NIVEAU:
            if (v >= 0 && v < NB_NIVEAUX && v != niveau_ && (v != N_UNION || preparerUnion())) {
                if (v == N_FLUX) { preparerFlux(); compteFlux_ = 1; }
                else fileFlux_.clear();
                niveau_ = v;
                calme_ = false;
            }
            return niveau_;
        }
        return -1;
    }

private:
    int caseMonde(int i) const { return indice(i % g_.w, i / g_.w); }
    void edition(int p) {
        if (Tuiles) reveiller(p % g_.w + 1, p / g_.w + 1);
        calme_ = false;
        compteFlux_ = std::min<int>(compteFlux_, FLUX_PERIODE_ACTIVE);
    }
    int indice(int x, int y) const { return (y + 1) * g_.ligne + (x + 1); }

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
    template <bool Marquer, bool Interactions>
    long blocs(std::uint32_t sel, int phase) {
        const int L = g_.ligne;
        std::uint8_t* const c = g_.c;
        std::uint8_t* const leve = leve_.data();
        std::uint8_t* const lignes = lignes_.data();
        std::uint32_t* const e = etat_.data();
        long cas = 0;
        int vertical = 0;
        // Un bloc : rend 0 (inerte), 1 (aurait pu bouger), 2 (a bougé).
        auto bloc = [=](std::uint8_t* l0, std::uint8_t* l1, int x, int y, long& n, int& marque, int& vert, int zone) -> int {
            const int k = y * L + x;
            unsigned echange = 0;
            if constexpr (Interactions) {
                if (eauPoreuse_.active()) echange = eauPoreuse_.exchange(c, Etat ? e : nullptr, k, L, zone);
                if (echange & sbx::blocks::WetSand::Vacated) vert |= M_VERTICAL;
            }
            const std::uint32_t s = l0[x] | l0[x + 1] << 2 | l1[x] << 4 | l1[x + 1] << 6;
            if (INERTE[s]) return echange ? 2 : 0;
            const unsigned alea = alea_bloc(sel, std::uint32_t(k));
            const std::uint32_t i = s << 4 | alea;
            std::uint8_t r = TABLE[i], p = PERMUTATION[i], mouvement = MOUVEMENT[i];
            if constexpr (Interactions) {
                if (eauPoreuse_.active()) eauPoreuse_.applyBonds(k, L, s, alea, permutationBloc, r, p, mouvement);
                if (p != IDENTITE) {
                    eauPoreuse_.permute(k, L, p, s, zone);
                    appuis_.permute(k, L, p);
                }
            }
            if (Tuiles && r == s) return echange ? 2 : 1;
            l0[x] = r & 3; l0[x + 1] = (r >> 2) & 3;
            l1[x] = (r >> 4) & 3; l1[x + 1] = std::uint8_t(r >> 6);
            if (Etat) {
                if (p != IDENTITE) {
                    std::uint32_t* e0 = e + y * L + x;
                    const std::uint32_t v[4] = {e0[0], e0[1], e0[L], e0[L + 1]};
                    e0[0] = v[p & 3]; e0[1] = v[(p >> 2) & 3]; e0[L] = v[(p >> 4) & 3]; e0[L + 1] = v[p >> 6];
                }
            }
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
                for (int x = phase; x + 1 < L; x += 2) bloc(l0, l1, x, y, cas, marque, vertical, y);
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
                            const int resultat = bloc(l0, l1, x, y, cas, marque, vertical, t);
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
            appuis_.lowerJet(cas, d + L + 1, (haut + 1) * L + x, L);
            eauPoreuse_.lowerJet(cas, d + L + 1, (haut + 1) * L + x, L);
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
        g_.c[eau] = AIR;
        g_.c[air] = EAU;
        if (Etat) std::swap(etat_[eau], etat_[air]);
        eauPoreuse_.swap(eau, air);
        appuis_.swap(eau, air);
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
        if (Etat || Tuiles || eauPoreuse_.active()) {
            journal_.resize(std::size_t(2) * g_.ligne * g_.hp);
            p_.journal = journal_.data();
        }
        return true;
    }

    int passeUnion(std::uint32_t pas) {
        const int n = pas_pression(&p_, &g_, graine_, pas);
        deplaces_ += n;
        if (!(Etat || Tuiles || eauPoreuse_.active())) return n;
        const int L = g_.ligne;
        for (int k = 0; k < n; ++k) {
            const int de = journal_[2 * k], vers = journal_[2 * k + 1];
            if (Etat) std::swap(etat_[de], etat_[vers]);
            eauPoreuse_.swap(de, vers);
            appuis_.swap(de, vers);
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

    grille g_{};
    sbx::blocks::WetSand eauPoreuse_;
    sbx::blocks::SandLoads appuis_;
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
const char* const NIVEAUX[] = {"aucun", "union", "flux"};
const char* const L_NIVEAUX[] = {"AUCUN", "UNION-FIND", "FLUX"};
const SbxReglage REGLAGES[NB_REGLAGES] = {
    {"etat", "ETAT LOCAL", 2, NON_OUI, L_ETAT, 0},
    {"tuiles", "TUILES ACTIVES", 2, NON_OUI, L_NON_OUI, 0},
    {"surface", "PASSE DE SURFACE", 2, NON_OUI, L_NON_OUI, 1},
    {"niveau", "MISE A NIVEAU", NB_NIVEAUX, NIVEAUX, L_NIVEAUX, 1},
};
//                                     état tuiles surface niveau
const int V_CLAUDE_MARGOLUS[] = {0, 0, 1, N_UNION};
const int V_CPP_MARGOLUS_ETAT[] = {1, 1, 1, N_UNION};
const int V_CPP_FLUX_TUILE[] = {1, 1, 1, N_FLUX};
const int V_CLAUDE_PRESSION[] = {0, 0, 0, N_UNION};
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
int occuper(void* p, const SbxBande* b, int n) { return static_cast<Monde*>(p)->occuper(b,n); }
void remuer(void* p, const SbxContactEau* contacts, int n) {
    for (int i = 0; i < n; ++i) static_cast<Monde*>(p)->sillage(contacts[i]);
}
int inspecter(void* p, int x, int y, SbxPixel* px) { return static_cast<Monde*>(p)->inspecter(x, y, px); }
int bilan(void* p, SbxEauSable* sortie) {
    if (!sortie) return 0;
    *sortie = static_cast<Monde*>(p)->bilanEau();
    return 1;
}
int energieTransport(void* p, SbxEnergieTransport* sortie) {
    if (!sortie) return 0;
    *sortie = static_cast<Monde*>(p)->energieTransport();
    return 1;
}
int energie(void* p, SbxEnergieMouillage* sortie) {
    if (!sortie) return 0;
    *sortie = static_cast<Monde*>(p)->energieMouillage();
    return 1;
}
int appuyer(void* p, const SbxAppuiSable* charges, int n) {
    return static_cast<Monde*>(p)->appuyer(charges, n);
}
int energieAppuis(void* p, SbxEnergieAppui* sortie) {
    if (!sortie) return 0;
    *sortie = static_cast<Monde*>(p)->energieAppuis();
    return 1;
}
std::int64_t masseEau(void* p) {
    const auto eau = static_cast<Monde*>(p)->bilanEau();
    return eau.libre + eau.retenue;
}
void saturations(void* p, std::uint8_t* sortie) { static_cast<Monde*>(p)->saturations(sortie); }
void statistique(void* p, char* t, int n) { static_cast<Monde*>(p)->statistique(t, n); }
int reglage(void* p, int i, int v) { return static_cast<Monde*>(p)->reglage(i, v); }

} // namespace

extern "C" const SbxMoteur sbx_moteur_margolus = {
    "margolus", "MARGOLUS", SBX_ETAT_LOCAL | SBX_DETERMINISTE, SBX_TOUS_MATERIAUX,
    SBX_BIT(SBX_EAU) | SBX_BIT(SBX_SABLE),
    NB_REGLAGES, REGLAGES, int(sizeof PREREGLAGES / sizeof PREREGLAGES[0]), PREREGLAGES,
    "union : periode 4, debit 1/8 ; flux : periode 8 (32 sans transfert), debit 1/8, segment 16, inertie 3 ; passes suspendues au repos (surete : 64 pas) ; sable humide optionnel : pores 1/4, absorption 2/64 de pixel par face visitee, energie des pores (16-q)^2, pesanteur 4 par quantum et ligne ; appuis : poussee laterale sur 8 pixels, tassement sur 4 couches au plus",
    creer, detruire, avancer, deposer, materiaux, inspecter, statistique, reglage, masseEau, nullptr, nullptr, remuer, occuper,
    nullptr, nullptr, bilan, saturations, energie, appuyer, energieAppuis, energieTransport
};
