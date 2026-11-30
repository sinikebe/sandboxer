// Coquille commune de l'application de test : fenêtre SDL2, sélecteur de
// moteur et de scène, pinceau, vitesse, zoom, inspection d'un pixel, banc de
// mesure. Elle part de implementations/demo/app.hpp et ne connaît les moteurs
// que par l'interface SbxMoteur.
#define SDL_MAIN_HANDLED
#include <SDL.h>

#include "banc.hpp"
#include "version.h"
#include "scenes.hpp"
#include "../../implementations/cpp-sdl2/playback.hpp"

#ifdef __EMSCRIPTEN__
#include <emscripten.h>
#endif

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <stdexcept>
#include <string>
#include <vector>

extern "C" const char sbx_historique[];

namespace {

constexpr double tick = 1.0 / sandboxer::Playback::baseStepsPerSecond;

std::runtime_error erreurSdl(const char* operation) {
    return std::runtime_error(std::string(operation) + " : " + SDL_GetError());
}

std::uint32_t rgb(int r, int g, int b) {
    return 0xff000000u | (std::uint32_t(r) << 16) | (std::uint32_t(g) << 8) | std::uint32_t(b);
}

void encre(SDL_Renderer* r, std::uint32_t c) {
    SDL_SetRenderDrawColor(r, (c >> 16) & 255, (c >> 8) & 255, c & 255, 255);
}

// ---- Police bitmap 5 × 7 (reprise de demo/app.hpp, avec quelques signes en plus) ----
constexpr std::uint8_t lettres[][5] = {
    {126,9,9,9,126},{127,73,73,73,54},{62,65,65,65,34},{127,65,65,34,28},
    {127,73,73,73,65},{127,9,9,9,1},{62,65,73,73,122},{127,8,8,8,127},
    {0,65,127,65,0},{32,64,65,63,1},{127,8,20,34,65},{127,64,64,64,64},
    {127,2,12,2,127},{127,4,8,16,127},{62,65,65,65,62},{127,9,9,9,6},
    {62,65,81,33,94},{127,9,25,41,70},{38,73,73,73,50},{1,1,127,1,1},
    {63,64,64,64,63},{31,32,64,32,31},{63,64,56,64,63},{99,20,8,20,99},
    {3,4,120,4,3},{97,81,73,69,67}
};
constexpr std::uint8_t chiffres[][5] = {
    {62,81,73,69,62},{0,66,127,64,0},{98,81,73,73,70},{34,65,73,73,54},
    {24,20,18,127,16},{39,69,69,69,57},{60,74,73,73,48},{1,113,9,5,3},
    {54,73,73,73,54},{6,73,73,41,30}
};

const std::uint8_t* glyphe(char c) {
    static constexpr std::uint8_t plus[] = {8, 8, 62, 8, 8}, moins[] = {8, 8, 8, 8, 8},
        point[] = {0, 0, 96, 0, 0}, pourcent[] = {99, 19, 8, 100, 99}, deuxPoints[] = {0, 0, 54, 0, 0},
        barre[] = {64, 48, 8, 6, 1}, ouvre[] = {0, 28, 34, 65, 0}, ferme[] = {0, 65, 34, 28, 0},
        virgule[] = {0, 128, 96, 0, 0}, apostrophe[] = {0, 0, 7, 0, 0}, milieu[] = {0, 0, 8, 0, 0},
        exclamation[] = {0, 0, 95, 0, 0}, question[] = {2, 1, 81, 9, 6}, guillemet[] = {0, 7, 0, 7, 0},
        egal[] = {20, 20, 20, 20, 20}, souligne[] = {64, 64, 64, 64, 64}, pointVirgule[] = {0, 128, 102, 0, 0},
        diese[] = {20, 127, 20, 127, 20}, inferieur[] = {8, 20, 34, 65, 0}, superieur[] = {0, 65, 34, 20, 8},
        crochetO[] = {0, 127, 65, 65, 0}, crochetF[] = {0, 65, 65, 127, 0}, et[] = {54, 73, 85, 34, 80};
    if (c >= 'a' && c <= 'z') c = char(c - 'a' + 'A');
    if (c >= 'A' && c <= 'Z') return lettres[c - 'A'];
    if (c >= '0' && c <= '9') return chiffres[c - '0'];
    switch (c) {
    case '+': return plus; case '-': return moins; case '.': return point; case '%': return pourcent;
    case ':': return deuxPoints; case '/': return barre; case '(': return ouvre; case ')': return ferme;
    case ',': return virgule; case '\'': return apostrophe; case '*': return milieu;
    case '!': return exclamation; case '?': return question; case '"': return guillemet; case '=': return egal;
    case '_': return souligne; case ';': return pointVirgule; case '#': return diese; case '<': return inferieur;
    case '>': return superieur; case '[': return crochetO; case ']': return crochetF; case '&': return et;
    default: return nullptr;
    }
}

int largeurTexte(const std::string& t, int echelle) { return int(t.size()) * 6 * echelle; }

// La police n'a pas d'accents : les lettres accentuées perdent leur accent.
std::string ascii(const std::string& t) {
    std::string r;
    for (std::size_t i = 0; i < t.size();) {
        unsigned char c = static_cast<unsigned char>(t[i]);
        unsigned cp = c;
        int n = 1;
        if (c >= 0xF0) { cp = c & 7; n = 4; } else if (c >= 0xE0) { cp = c & 15; n = 3; } else if (c >= 0xC0) { cp = c & 31; n = 2; }
        for (int k = 1; k < n && i + k < t.size(); ++k) cp = (cp << 6) | (static_cast<unsigned char>(t[i + k]) & 63);
        i += std::size_t(n);
        if (cp < 0x80) { r += char(cp); continue; }
        static const char* latin = "AAAAAAACEEEEIIIIDNOOOOOxOUUUUYTsaaaaaaaceeeeiiiidnooooo/ouuuuyty";
        if (cp >= 0xC0 && cp <= 0xFF) { r += latin[cp - 0xC0]; if (cp == 0xC6 || cp == 0xE6) r += 'E'; continue; }
        if (cp == 0x152 || cp == 0x153) { r += "OE"; continue; }
        if (cp == 0xAB || cp == 0xBB || cp == 0x201C || cp == 0x201D) { r += '"'; continue; }
        if (cp == 0x2019 || cp == 0x2018) { r += '\''; continue; }
        if (cp == 0xB7) { r += '*'; continue; }
        if (cp == 0x2013 || cp == 0x2014) { r += '-'; continue; }
        if (cp == 0xA0 || cp == 0x202F) { r += ' '; continue; }
        if (cp == 0x2026) { r += "..."; continue; }
    }
    return r;
}

// Coupe un texte en lignes d'au plus `colonnes` caractères.
std::vector<std::string> couper(const std::string& t, int colonnes) {
    std::vector<std::string> lignes;
    std::string ligne, mot;
    auto pousserMot = [&]() {
        if (mot.empty()) return;
        if (!ligne.empty() && int(ligne.size() + 1 + mot.size()) > colonnes) { lignes.push_back(ligne); ligne.clear(); }
        ligne += (ligne.empty() ? "" : " ") + mot;
        mot.clear();
    };
    for (char c : t) {
        if (c == '\n') { pousserMot(); lignes.push_back(ligne); ligne.clear(); }
        else if (c == ' ') pousserMot();
        else mot += c;
    }
    pousserMot();
    if (!ligne.empty()) lignes.push_back(ligne);
    return lignes;
}

struct CommitHistorique { std::string build, hash, date, auteur, titre, note; };
struct Historique { std::string branche, identifiant, build; std::vector<CommitHistorique> commits; };

Historique lireHistorique() {
    Historique h;
    std::vector<std::string> lignes;
    std::string l;
    for (const char* p = sbx_historique; *p; ++p) { if (*p == '\n') { lignes.push_back(l); l.clear(); } else l += *p; }
    auto champs = [](const std::string& x) {
        std::vector<std::string> c; std::string f;
        for (char ch : x) { if (ch == '\t') { c.push_back(f); f.clear(); } else f += ch; }
        c.push_back(f);
        return c;
    };
    for (std::size_t i = 0; i < lignes.size(); ++i) {
        const auto c = champs(lignes[i]);
        if (i == 0) { if (c.size() >= 3) { h.branche = c[0]; h.identifiant = c[1]; h.build = c[2]; } continue; }
        if (c.size() < 6) continue;
        std::string note;
        for (std::size_t k = 0; k < c[5].size(); ++k) {
            if (c[5][k] == '\\' && k + 1 < c[5].size() && c[5][k + 1] == 'n') { note += '\n'; ++k; } else note += c[5][k];
        }
        h.commits.push_back({c[0], c[1], c[2], c[3], c[4], note});
    }
    return h;
}

void ouvrirLien(const std::string& url) {
#if SDL_VERSION_ATLEAST(2, 0, 14)
    SDL_OpenURL(url.c_str());
#else
    std::printf("%s\n", url.c_str());
#endif
}

void texte(SDL_Renderer* r, int x, int y, const std::string& t, std::uint32_t couleur, int echelle = 1) {
    std::vector<SDL_Rect> points;
    for (char c : t) {
        if (const auto* bits = glyphe(c)) {
            for (int col = 0; col < 5; ++col)
                for (int lig = 0; lig < 8; ++lig)
                    if (bits[col] & (1 << lig)) points.push_back({x + col * echelle, y + lig * echelle, echelle, echelle});
        }
        x += 6 * echelle;
    }
    encre(r, couleur);
    if (!points.empty()) SDL_RenderFillRects(r, points.data(), int(points.size()));
}

bool dans(SDL_Rect r, int x, int y) { return x >= r.x && y >= r.y && x < r.x + r.w && y < r.y + r.h; }

// ---- Rendu de la grille de matériaux ----
struct Palette {
    struct Ligne { std::uint32_t air, eau; std::array<std::uint32_t, 8> sable; };
    std::vector<Ligne> lignes;
    explicit Palette(int hauteur) : lignes(hauteur) {
        for (int y = 0; y < hauteur; ++y) {
            const double p = double(y) / hauteur;
            auto& l = lignes[y];
            l.air = rgb(182 + int(46 * p), 205 + int(29 * p), 203 + int(19 * p));
            l.eau = rgb(64 - int(32 * p), 164 - int(45 * p), 172 - int(42 * p));
            const int bande = int(4 * std::sin(y * 0.023) + 2 * std::sin(y * 0.07));
            for (int g = 0; g < 8; ++g) {
                const int ton = (g - 3) * 4 + bande;
                l.sable[g] = rgb(201 + ton, 154 + ton, 92 + ton);
            }
        }
    }
};

void dessinerGrille(SDL_Texture* tex, const std::vector<std::uint8_t>& m, int w, int h, const Palette& pal) {
    void* pixels = nullptr;
    int pitch = 0;
    if (SDL_LockTexture(tex, nullptr, &pixels, &pitch) < 0) throw erreurSdl("Texture");
    for (int y = 0; y < h; ++y) {
        auto* out = reinterpret_cast<std::uint32_t*>(static_cast<std::uint8_t*>(pixels) + y * pitch);
        const auto* c = m.data() + std::size_t(y) * w;
        const auto& tons = pal.lignes[y];
        const std::uint32_t graineLigne = std::uint32_t(y + 1) * 2654435761u;
        for (int x = 0; x < w; ++x) {
            switch (c[x]) {
            case SBX_AIR: out[x] = tons.air; break;
            case SBX_EAU: out[x] = y > 0 && c[x - w] == SBX_AIR ? 0xffa9e1d7 : tons.eau; break;
            case SBX_ROCHE: out[x] = (y == 0 || c[x - w] != SBX_ROCHE) ? 0xff84918b : 0xff4f5c58; break;
            default: {
                std::uint32_t bruit = graineLigne ^ (std::uint32_t(x) * 2246822519u);
                bruit = (bruit ^ (bruit >> 16)) * 3266489917u;
                out[x] = tons.sable[bruit >> 29];
            }
            }
        }
    }
    SDL_UnlockTexture(tex);
}

struct Camera {
    int zoom = 1, w, h;
    SDL_Rect zone;
    Camera(int w_, int h_) : w(w_), h(h_), zone{0, 0, w_, h_} {}
    SDL_Point pixel(SDL_Rect vue, int x, int y) const {
        return {zone.x + (x - vue.x) * zone.w / vue.w, zone.y + (y - vue.y) * zone.h / vue.h};
    }
    void agrandir(int z, SDL_Rect vue, int x, int y) {
        const SDL_Point a = pixel(vue, x, y);
        zoom = std::clamp(z, 1, 8);
        zone.w = w / zoom; zone.h = h / zoom;
        zone.x = std::clamp(a.x - (x - vue.x) * zone.w / vue.w, 0, w - zone.w);
        zone.y = std::clamp(a.y - (y - vue.y) * zone.h / vue.h, 0, h - zone.h);
    }
};

// ---- Boutons ----
struct Bouton {
    SDL_Rect r{};
    std::string libelle;
    bool choisi = false, actif = true;
};

void dessinerBouton(SDL_Renderer* r, const Bouton& b, int echelle, std::uint32_t accent = 0x8ea89d) {
    encre(r, b.choisi ? 0x344644 : 0x24312f);
    SDL_RenderFillRect(r, &b.r);
    if (b.choisi) { encre(r, accent); SDL_RenderDrawRect(r, &b.r); }
    texte(r, b.r.x + 10, b.r.y + (b.r.h - 7 * echelle) / 2, b.libelle, b.actif ? 0xe6eded : 0x5d6e6a, echelle);
}

struct Tailles { int w, h; const char* libelle; };
constexpr Tailles tailles[] = {
    {320, 180, "320X180"}, {640, 360, "640X360"}, {960, 540, "960X540"}, {1920, 1080, "1920X1080"}};

const SbxMoteur* trouverMoteur(const std::string& id) {
    for (int i = 0; i < sbx_nb_moteurs; ++i) if (id == sbx_moteurs[i]->id) return sbx_moteurs[i];
    return nullptr;
}

// ---- Application ----
class Coquille {
public:
    Coquille(int moteur, int scene, int taille, bool fumee, bool aPropos = false)
        : moteur_(moteur), scene_(scene), taille_(taille), fumee_(fumee), camera_(1, 1) {
        aPropos_ = aPropos;
        deplie_ = aPropos ? 0 : -1;
        fenetre_.reset(SDL_CreateWindow("Sandboxer", SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED, 1280, 760,
                                        SDL_WINDOW_RESIZABLE | SDL_WINDOW_ALLOW_HIGHDPI));
        if (!fenetre_) throw erreurSdl("Fenêtre");
        SDL_SetWindowMinimumSize(fenetre_.get(), 480, 340);
        SDL_SetHint(SDL_HINT_RENDER_SCALE_QUALITY, "0");
        rendu_.reset(SDL_CreateRenderer(fenetre_.get(), -1, SDL_RENDERER_ACCELERATED | SDL_RENDERER_PRESENTVSYNC));
        if (!rendu_) rendu_.reset(SDL_CreateRenderer(fenetre_.get(), -1, SDL_RENDERER_SOFTWARE));
        if (!rendu_) throw erreurSdl("Rendu");
        chargerScene();
        precedent_ = SDL_GetPerformanceCounter();
    }
    ~Coquille() { if (monde_) moteur().detruire(monde_); }

    // Une image. Renvoie faux pour quitter.
    bool image();

private:
    struct Detruire {
        void operator()(SDL_Window* w) const { SDL_DestroyWindow(w); }
        void operator()(SDL_Renderer* r) const { SDL_DestroyRenderer(r); }
        void operator()(SDL_Texture* t) const { SDL_DestroyTexture(t); }
    };

    const SbxMoteur& moteur() const { return *sbx_moteurs[moteur_]; }
    int largeur() const { return tailles[taille_].w; }
    int hauteur() const { return tailles[taille_].h; }

    void chargerScene() {
        int modePrecedent = monde_ && moteur().mode ? moteur().mode(monde_, -1) : -1;
        if (monde_) { sbx_moteurs[ancienMoteur_]->detruire(monde_); monde_ = nullptr; }
        const auto& def = sbx::scenes()[std::size_t(scene_)];
        const sbx::Scene s = sbx::construireScene(def, largeur(), hauteur(), graine_);
        const SbxScene contrat = s.contrat();
        monde_ = moteur().creer(&contrat);
        ancienMoteur_ = moteur_;
        avertissement_ = sbx::decrireIncompatibilites(moteur(), sbx::incompatibilites(s, moteur()));
        if (!monde_) avertissement_ = std::string(moteur().nom) + " : CREATION IMPOSSIBLE";
        if (monde_ && moteur().mode && modePrecedent >= 0 && memeMoteurQueMode_ == moteur_) moteur().mode(monde_, modePrecedent);
        memeMoteurQueMode_ = moteur_;
        materiaux_.assign(std::size_t(largeur()) * hauteur(), SBX_AIR);
        if (!texture_ || texW_ != largeur() || texH_ != hauteur()) {
            texture_.reset(SDL_CreateTexture(rendu_.get(), SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_STREAMING,
                                             largeur(), hauteur()));
            if (!texture_) throw erreurSdl("Texture");
            texW_ = largeur(); texH_ = hauteur();
            palette_ = std::make_unique<Palette>(hauteur());
        }
        camera_ = Camera(largeur(), hauteur());
        if (!(moteur().materiaux_pinceau & SBX_BIT(pinceau_)))
            pinceau_ = (moteur().materiaux_pinceau & SBX_BIT(SBX_SABLE)) ? SBX_SABLE : SBX_EAU;
        pinceauRayon_ = std::max(1, largeur() / 384);
        lecture_.clearFraction();
        pas_ = 0;
        msParPas_ = 0;
        sale_ = true;
        peinture_ = false;
    }

    void disposer(int w, int h);
    void dessiner(int sx, int sy);
    void cliquer(int x, int y);
    void lancerBanc() {
        sbx::ProtocoleBanc p;
        p.largeur = largeur(); p.hauteur = hauteur(); p.graine = graine_;
        p.echauffement = 100; p.mesures = 300;
        banc_ = std::make_unique<sbx::Banc>(p);
        message_ = "MESURE EN COURS";
    }
    void finirBanc() {
        const std::string r = banc_->rapport();
        std::fputs(r.c_str(), stdout);
        std::fflush(stdout);
        const bool copie = SDL_SetClipboardText(r.c_str()) == 0;
        message_ = copie ? "MESURE TERMINEE : RAPPORT COPIE DANS LE PRESSE-PAPIERS" : "MESURE TERMINEE : RAPPORT DANS LA CONSOLE";
        messageFin_ = SDL_GetTicks() + 8000;
        banc_.reset();
    }

    std::unique_ptr<SDL_Window, Detruire> fenetre_;
    std::unique_ptr<SDL_Renderer, Detruire> rendu_;
    std::unique_ptr<SDL_Texture, Detruire> texture_;
    std::unique_ptr<Palette> palette_;
    int texW_ = 0, texH_ = 0;

    int moteur_, scene_, taille_, ancienMoteur_ = 0, memeMoteurQueMode_ = -1;
    bool fumee_;
    std::uint32_t graine_ = 1;
    void* monde_ = nullptr;
    std::vector<std::uint8_t> materiaux_;
    Camera camera_;
    int pinceau_ = SBX_SABLE, pinceauRayon_ = 2;
    bool enPause_ = false, peinture_ = false, sale_ = true;
    sandboxer::Playback lecture_;
    Uint64 precedent_ = 0;
    long pas_ = 0;
    double msParPas_ = 0;
    int images_ = 0;
    std::string avertissement_, message_;
    Uint32 messageFin_ = 0;
    std::unique_ptr<sbx::Banc> banc_;

    // Écran « À propos / Mises à jour »
    bool aPropos_ = false;
    Historique historique_ = lireHistorique();
    int defilement_ = 0, deplie_ = -1;
    Bouton aProposB_, lienCommit_, lienNote_, fermer_;
    std::vector<std::pair<SDL_Rect, int>> lignesCommits_;
    void dessinerAPropos();
    bool cliquerAPropos(int x, int y);
    std::string urlNote() const {
        const auto v = sbx::infoVersion();
        if (v.build.empty() || v.build.find_first_not_of("0123456789") != std::string::npos) return {};
        return std::string("https://github.com/") + SBX_DEPOT + "/releases/tag/branche/" + historique_.identifiant + "/build-" + v.build;
    }

    // Disposition courante
    int echelle_ = 1, largeurFenetre_ = 0, hauteurFenetre_ = 0;
    SDL_Rect vue_{};
    Bouton sable_, eau_, ralentir_, accelerer_, pause_, pasAPas_, mesurer_, taille_b_, mode_;
    std::vector<Bouton> moteurs_, scenes_;
    int ligneStatut_ = 0;
};

void Coquille::disposer(int w, int h) {
    largeurFenetre_ = w; hauteurFenetre_ = h;
    echelle_ = w >= 1100 ? 2 : 1;
    const int e = echelle_;
    const int hb = 14 + 7 * e;  // hauteur d'un bouton
    auto bouton = [&](Bouton& b, const std::string& lib) { b.libelle = lib; b.r.w = 20 + largeurTexte(lib, e); b.r.h = hb; };
    // Rangées de boutons qui passent à la ligne si la fenêtre est étroite.
    int x = 12, y = 8;
    auto placer = [&](Bouton& b) {
        if (x + b.r.w > w - 12 && x > 12) { x = 12; y += hb + 5; }
        b.r.x = x; b.r.y = y; x += b.r.w + 5;
    };
    auto aLaLigne = [&]() { x = 12; y += hb + 8; };

    // Rangée 1 : lecture et pinceau
    bouton(pause_, enPause_ ? "LECTURE" : "PAUSE"); placer(pause_);
    bouton(pasAPas_, "UN PAS"); placer(pasAPas_);
    bouton(ralentir_, "-"); placer(ralentir_);
    bouton(accelerer_, "+"); placer(accelerer_);
    bouton(sable_, "1 SABLE"); placer(sable_);
    bouton(eau_, "2 EAU"); placer(eau_);
    bouton(taille_b_, std::string("TAILLE ") + tailles[taille_].libelle); placer(taille_b_);
    bouton(mesurer_, "MESURER"); placer(mesurer_);
    bouton(aProposB_, "A PROPOS"); placer(aProposB_);
    aProposB_.choisi = aPropos_;
    sable_.choisi = pinceau_ == SBX_SABLE; eau_.choisi = pinceau_ == SBX_EAU;
    sable_.actif = moteur().materiaux_pinceau & SBX_BIT(SBX_SABLE);
    eau_.actif = moteur().materiaux_pinceau & SBX_BIT(SBX_EAU);
    ralentir_.actif = lecture_.canSlowDown(); accelerer_.actif = lecture_.canSpeedUp();
    aLaLigne();

    // Rangée 2 : moteurs
    moteurs_.resize(std::size_t(sbx_nb_moteurs));
    for (int i = 0; i < sbx_nb_moteurs; ++i) {
        bouton(moteurs_[i], sbx_moteurs[i]->nom);
        moteurs_[i].choisi = i == moteur_;
        placer(moteurs_[i]);
    }
    aLaLigne();

    // Rangée 3 : scènes communes et mode du moteur
    const auto& defs = sbx::scenes();
    scenes_.resize(defs.size());
    for (std::size_t i = 0; i < defs.size(); ++i) {
        bouton(scenes_[i], defs[i].bouton);
        scenes_[i].choisi = int(i) == scene_;
        placer(scenes_[i]);
    }
    mode_.r.w = 0;
    if (moteur().mode && monde_) {
        bouton(mode_, moteur().mode(monde_, -1) ? moteur().mode_actif : moteur().mode_inactif);
        placer(mode_);
    }
    aLaLigne();
    ligneStatut_ = y;

    const int haut = y + 7 * e + 10;
    const int bas = h - (2 * (7 * e + 8)) - 6;
    const int dispo = std::max(1, bas - haut);
    const double s = std::max(0.001, std::min((w - 24.0) / largeur(), double(dispo) / hauteur()));
    const int vw = std::max(1, int(largeur() * s)), vh = std::max(1, int(hauteur() * s));
    vue_ = {(w - vw) / 2, haut + (dispo - vh) / 2, vw, vh};
}

void Coquille::cliquer(int x, int y) {
    if (banc_) return;
    if (dans(aProposB_.r, x, y)) { aPropos_ = !aPropos_; defilement_ = 0; return; }
    if (aPropos_) { cliquerAPropos(x, y); return; }
    auto touche = [&](const Bouton& b) { return b.r.w > 0 && dans(b.r, x, y); };
    if (touche(pause_)) { enPause_ = !enPause_; lecture_.clearFraction(); }
    else if (touche(pasAPas_)) { enPause_ = true; if (monde_) { moteur().avancer(monde_, 1); ++pas_; sale_ = true; } }
    else if (touche(ralentir_)) lecture_.adjustSpeed(-1);
    else if (touche(accelerer_)) lecture_.adjustSpeed(1);
    else if (touche(sable_) && sable_.actif) pinceau_ = SBX_SABLE;
    else if (touche(eau_) && eau_.actif) pinceau_ = SBX_EAU;
    else if (touche(taille_b_)) { taille_ = (taille_ + 1) % int(std::size(tailles)); chargerScene(); }
    else if (touche(mesurer_)) lancerBanc();
    else if (touche(mode_) && monde_) moteur().mode(monde_, !moteur().mode(monde_, -1));
    else if (dans(vue_, x, y)) {
        peinture_ = true;
        if (monde_) { const auto p = camera_.pixel(vue_, x, y); moteur().deposer(monde_, p.x, p.y, pinceauRayon_, pinceau_); sale_ = true; }
    } else {
        for (int i = 0; i < int(moteurs_.size()); ++i) if (touche(moteurs_[i])) { moteur_ = i; chargerScene(); return; }
        for (int i = 0; i < int(scenes_.size()); ++i) if (touche(scenes_[i])) { scene_ = i; chargerScene(); return; }
    }
}

void Coquille::dessiner(int sx, int sy) {
    SDL_Renderer* r = rendu_.get();
    const int e = echelle_;
    encre(r, 0x172322);
    SDL_RenderClear(r);
    if (sale_ && monde_) {
        moteur().materiaux(monde_, materiaux_.data());
        dessinerGrille(texture_.get(), materiaux_, largeur(), hauteur(), *palette_);
        sale_ = false;
    }
    if (aPropos_) dessinerAPropos();
    else if (SDL_RenderCopy(r, texture_.get(), &camera_.zone, &vue_) < 0) throw erreurSdl("Affichage");

    for (auto* b : {&pause_, &pasAPas_, &ralentir_, &accelerer_, &sable_, &eau_, &taille_b_, &mesurer_, &aProposB_})
        dessinerBouton(r, *b, e, b == &sable_ ? 0xe3b77a : b == &eau_ ? 0x71c6cc : 0x8ea89d);
    for (auto& b : moteurs_) dessinerBouton(r, b, e, 0xe5bc80);
    for (auto& b : scenes_) dessinerBouton(r, b, e);
    if (mode_.r.w) dessinerBouton(r, mode_, e);

    // Ligne d'état : vitesse, pas, temps par pas, statistique du moteur, avertissement
    char ligne[256];
    std::snprintf(ligne, sizeof ligne, "%s  VITESSE %s  PAS %ld  %.2f MS/PAS  FILS %d", enPause_ ? "PAUSE" : "SIMULATION",
                  lecture_.label(), pas_, msParPas_, sbx_fils());
    std::string etat = ligne;
    if (monde_ && moteur().statistique) {
        char stat[96];
        moteur().statistique(monde_, stat, sizeof stat);
        etat += "  ";
        etat += stat;
    }
    texte(r, 12, ligneStatut_, etat, 0xa6b9b3, e);
    if (!avertissement_.empty()) texte(r, 12, vue_.y + 4, avertissement_, 0xe58a6f, e);

    // Inspection du pixel sous le curseur
    const int hl = 7 * e + 8;
    std::string inspection = "DEPOSER : CLIC   PAUSE : ESPACE   UN PAS : N   SCENE : R   ZOOM : MOLETTE   VUE : 0";
    if (monde_ && !aPropos_ && dans(vue_, sx, sy) && moteur().inspecter) {
        const auto p = camera_.pixel(vue_, sx, sy);
        SbxPixel px{};
        if (moteur().inspecter(monde_, p.x, p.y, &px)) {
            static const char* noms[] = {"AIR", "EAU", "SABLE", "ROCHE"};
            if (px.a_etat)
                std::snprintf(ligne, sizeof ligne, "%s (%d, %d)  TEMPERATURE %d  HUMIDITE %u", noms[px.materiau & 3], p.x, p.y,
                              int(px.temperature), unsigned(px.humidite));
            else
                std::snprintf(ligne, sizeof ligne, "%s (%d, %d)  PAS D'ETAT LOCAL DANS CE MOTEUR", noms[px.materiau & 3], p.x, p.y);
            inspection = ligne;
        }
    }
    texte(r, 12, hauteurFenetre_ - 2 * hl, inspection, 0xbac9c5, e);

    // Version et zoom, toujours visibles
    const auto v = sbx::infoVersion();
    const std::string version = v.branche + " * " + v.build + " (" + v.commit + ")";
    texte(r, 12, hauteurFenetre_ - hl, version, 0xe5bc80, e);
    const std::string zoom = "ZOOM X" + std::to_string(camera_.zoom);
    texte(r, largeurFenetre_ - 12 - largeurTexte(zoom, e), hauteurFenetre_ - hl, zoom, 0xe5bc80, e);

    if (!message_.empty() && (banc_ || SDL_GetTicks() < messageFin_)) {
        std::string m = message_;
        if (banc_) {
            std::snprintf(ligne, sizeof ligne, " %d %%  %s", int(banc_->progression() * 100), banc_->etape().c_str());
            m += ligne;
        }
        SDL_Rect fond{vue_.x, vue_.y + vue_.h / 2 - 20, vue_.w, 40};
        encre(r, 0x24312f);
        SDL_RenderFillRect(r, &fond);
        texte(r, fond.x + 12, fond.y + (40 - 7 * e) / 2, m, 0xf2e9ce, e);
    }

    if (dans(vue_, sx, sy) && !banc_ && !aPropos_) {
        const int rayon = std::max(3, pinceauRayon_ * vue_.w / camera_.zone.w);
        SDL_Rect curseur{sx - rayon, sy - rayon, rayon * 2 + 1, rayon * 2 + 1};
        encre(r, 0x384944);
        SDL_RenderDrawRect(r, &curseur);
    }
    SDL_RenderPresent(r);
}

void Coquille::dessinerAPropos() {
    SDL_Renderer* r = rendu_.get();
    const int e = echelle_;
    const int hl = 7 * e + 6;
    SDL_Rect fond = {12, vue_.y, largeurFenetre_ - 24, hauteurFenetre_ - vue_.y - 2 * (7 * e + 8) - 6};
    encre(r, 0x1d2b29);
    SDL_RenderFillRect(r, &fond);
    const auto v = sbx::infoVersion();
    int y = fond.y + 10;
    texte(r, fond.x + 12, y, "VERSION " + v.branche + " * " + v.build + " (" + v.commit + ")  " + v.plateforme, 0xf2e9ce, e);
    y += hl + 8;
    int x = fond.x + 12;
    auto bouton = [&](Bouton& b, const std::string& lib) {
        b.libelle = lib; b.r = {x, y, 20 + largeurTexte(lib, e), 14 + 7 * e}; x += b.r.w + 6;
        dessinerBouton(r, b, e);
    };
    bouton(lienCommit_, "VOIR LE COMMIT");
    lienNote_.actif = !urlNote().empty();
    bouton(lienNote_, lienNote_.actif ? "NOTE DE MISE A JOUR" : "NOTE : PAS DE RELEASE (BUILD LOCAL)");
    bouton(fermer_, "FERMER");
    y += 14 + 7 * e + 12;
    texte(r, fond.x + 12, y, "HISTORIQUE DES COMMITS (CLIC : NOTE, MOLETTE : DEFILER)", 0xa6b9b3, e);
    y += hl + 4;
    lignesCommits_.clear();
    const int colonnes = std::max(20, (fond.w - 48) / (6 * e));
    const int bas = fond.y + fond.h - 6;
    if (historique_.commits.empty()) texte(r, fond.x + 12, y, "HISTORIQUE NON DISPONIBLE DANS CE BUILD", 0xe58a6f, e);
    for (int i = defilement_; i < int(historique_.commits.size()) && y + hl <= bas; ++i) {
        const auto& c = historique_.commits[std::size_t(i)];
        const std::string tete = "BUILD " + c.build + "  " + c.hash.substr(0, 7) + "  " + c.date + "  " + ascii(c.titre);
        const auto lignesTete = couper(tete, colonnes);
        const SDL_Rect zone{fond.x + 6, y - 2, fond.w - 12, hl * int(lignesTete.size())};
        if (i == deplie_) { encre(r, 0x2a3a37); SDL_RenderFillRect(r, &zone); }
        lignesCommits_.push_back({zone, i});
        for (const auto& l : lignesTete) { if (y + hl > bas) break; texte(r, fond.x + 12, y, l, c.hash.compare(0, 7, v.commit) == 0 ? 0xe5bc80 : 0xe6eded, e); y += hl; }
        if (i == deplie_) {
            const auto note = c.note.empty() ? std::string("PAS DE NOTE.") : ascii(c.note);
            for (const auto& l : couper(note, colonnes - 4)) {
                if (y + hl > bas) break;
                texte(r, fond.x + 36, y, l, 0xbac9c5, e);
                y += hl;
            }
            y += 4;
        }
    }
}

bool Coquille::cliquerAPropos(int x, int y) {
    if (dans(fermer_.r, x, y)) { aPropos_ = false; return true; }
    if (dans(lienCommit_.r, x, y)) {
        const auto v = sbx::infoVersion();
        ouvrirLien(std::string("https://github.com/") + SBX_DEPOT + "/commit/" + v.commit);
        return true;
    }
    if (dans(lienNote_.r, x, y) && lienNote_.actif) { ouvrirLien(urlNote()); return true; }
    for (const auto& [zone, i] : lignesCommits_)
        if (dans(zone, x, y)) { deplie_ = deplie_ == i ? -1 : i; return true; }
    return false;
}

bool Coquille::image() {
    int w, h;
    SDL_GetRendererOutputSize(rendu_.get(), &w, &h);
    int fw, fh;
    SDL_GetWindowSize(fenetre_.get(), &fw, &fh);
    const double ratio = fw > 0 ? double(w) / fw : 1.0;
    disposer(w, h);
    const auto debut = SDL_GetPerformanceCounter();
    const double frequence = double(SDL_GetPerformanceFrequency());
    int pasDus = enPause_ || banc_ || aPropos_ ? 0 : lecture_.stepsDue(fumee_ ? tick : (debut - precedent_) / frequence);
    precedent_ = debut;

    SDL_Event ev;
    bool continuer = true;
    auto pointeur = [&](int x, int y) { return SDL_Point{int(x * ratio), int(y * ratio)}; };
    while (SDL_PollEvent(&ev)) {
        if (ev.type == SDL_QUIT) continuer = false;
        if (ev.type == SDL_WINDOWEVENT && ev.window.event == SDL_WINDOWEVENT_FOCUS_LOST) peinture_ = false;
        if (ev.type == SDL_KEYDOWN && !ev.key.repeat && !banc_) {
            switch (ev.key.keysym.sym) {
            case SDLK_ESCAPE: continuer = false; break;
            case SDLK_AC_BACK: continuer = false; break;
            case SDLK_SPACE: enPause_ = !enPause_; lecture_.clearFraction(); pasDus = 0; break;
            case SDLK_n: enPause_ = true; pasDus = 0; if (monde_) { moteur().avancer(monde_, 1); ++pas_; sale_ = true; } break;
            case SDLK_MINUS: case SDLK_KP_MINUS: lecture_.adjustSpeed(-1); break;
            case SDLK_EQUALS: case SDLK_PLUS: case SDLK_KP_PLUS: lecture_.adjustSpeed(1); break;
            case SDLK_r: chargerScene(); pasDus = 0; break;
            case SDLK_m: if (monde_ && moteur().mode) moteur().mode(monde_, !moteur().mode(monde_, -1)); break;
            case SDLK_0: case SDLK_KP_0: camera_ = Camera(largeur(), hauteur()); break;
            case SDLK_1: case SDLK_KP_1: if (moteur().materiaux_pinceau & SBX_BIT(SBX_SABLE)) pinceau_ = SBX_SABLE; break;
            case SDLK_2: case SDLK_KP_2: if (moteur().materiaux_pinceau & SBX_BIT(SBX_EAU)) pinceau_ = SBX_EAU; break;
            }
        }
        if (ev.type == SDL_MOUSEBUTTONDOWN && ev.button.button == SDL_BUTTON_LEFT) {
            const auto p = pointeur(ev.button.x, ev.button.y);
            cliquer(p.x, p.y);
            pasDus = enPause_ ? 0 : pasDus;
        }
        if (ev.type == SDL_MOUSEBUTTONUP && ev.button.button == SDL_BUTTON_LEFT) peinture_ = false;
        if (ev.type == SDL_MOUSEWHEEL) {
            int mx, my;
            SDL_GetMouseState(&mx, &my);
            const auto p = pointeur(mx, my);
            int d = ev.wheel.y;
            if (ev.wheel.direction == SDL_MOUSEWHEEL_FLIPPED) d = -d;
            if (aPropos_) defilement_ = std::max(0, defilement_ - d * 3);
            else if (d && dans(vue_, p.x, p.y)) camera_.agrandir(d > 0 ? camera_.zoom * 2 : camera_.zoom / 2, vue_, p.x, p.y);
        }
    }

    int mx, my;
    const auto boutons = SDL_GetMouseState(&mx, &my);
    const auto souris = pointeur(mx, my);
    if (peinture_ && monde_ && (boutons & SDL_BUTTON_LMASK) && dans(vue_, souris.x, souris.y)) {
        const auto p = camera_.pixel(vue_, souris.x, souris.y);
        moteur().deposer(monde_, p.x, p.y, pinceauRayon_, pinceau_);
        sale_ = true;
    }

    if (banc_) {
        if (banc_->travailler(0.03)) finirBanc();
    } else if (monde_) {
        for (int i = 0; i < pasDus; ++i) {
            const auto a = SDL_GetPerformanceCounter();
            moteur().avancer(monde_, 1);
            const double ms = (SDL_GetPerformanceCounter() - a) / frequence * 1000;
            msParPas_ = msParPas_ == 0 ? ms : msParPas_ * 0.9 + ms * 0.1;
            ++pas_;
            sale_ = true;
            // Garder les commandes réactives si la scène ne suit pas la vitesse choisie.
            if ((SDL_GetPerformanceCounter() - debut) / frequence >= tick) break;
        }
    }

    dessiner(souris.x, souris.y);
    if (fumee_ && ++images_ >= 4) {
        std::printf("OK : %s, %d x %d, %ld pas simules et affiches\n", moteur().id, largeur(), hauteur(), pas_);
        return false;
    }
#ifndef __EMSCRIPTEN__
    const double reste = tick - (SDL_GetPerformanceCounter() - debut) / frequence;
    if (reste >= 0.001) SDL_Delay(Uint32(reste * 1000));
#endif
    return continuer;
}

#ifdef __EMSCRIPTEN__
void imageWeb(void* c) {
    if (!static_cast<Coquille*>(c)->image()) emscripten_cancel_main_loop();
}
#endif

} // namespace

int main(int argc, char** argv) {
    int moteur = 0, scene = 0, taille = 2;
    bool fumee = false, aPropos = false;
    for (int i = 1; i < argc; ++i) {
        const std::string a = argv[i];
        const char* v = i + 1 < argc ? argv[i + 1] : nullptr;
        if (a == "--smoke-test" || a == "--fumee") fumee = true;
        else if (a == "--a-propos") aPropos = true;
        else if (a == "--moteur" && v) {
            if (!trouverMoteur(v)) { std::fprintf(stderr, "Moteur inconnu : %s\n", v); return 2; }
            for (int k = 0; k < sbx_nb_moteurs; ++k) if (!std::strcmp(sbx_moteurs[k]->id, v)) moteur = k;
            ++i;
        } else if (a == "--scene" && v) {
            const auto& d = sbx::scenes();
            int trouve = -1;
            for (int k = 0; k < int(d.size()); ++k) if (!std::strcmp(d[k].id, v)) trouve = k;
            if (trouve < 0) { std::fprintf(stderr, "Scène inconnue : %s\n", v); return 2; }
            scene = trouve; ++i;
        } else if (a == "--taille" && v) {
            for (int k = 0; k < int(std::size(tailles)); ++k) if (!std::strcmp(tailles[k].libelle, v)) taille = k;
            ++i;
        } else if (a == "--fils" && v) { sbx_fixer_fils(std::atoi(v)); ++i; }
        else if (a == "--version") {
            const auto ver = sbx::infoVersion();
            std::printf("%s %s %s %s\n", ver.branche.c_str(), ver.build.c_str(), ver.commit.c_str(), ver.plateforme.c_str());
            return 0;
        } else {
            std::fprintf(stderr, "Usage : %s [--moteur id] [--scene id] [--taille 960X540] [--fils N] [--a-propos] [--smoke-test] [--version]\n", argv[0]);
            return 2;
        }
    }
    SDL_SetMainReady();
    if (SDL_Init(SDL_INIT_VIDEO) < 0) {
        std::fprintf(stderr, "SDL2 : %s\n", SDL_GetError());
        return 1;
    }
    try {
#ifdef __EMSCRIPTEN__
        auto* c = new Coquille(moteur, scene, taille, fumee, aPropos);
        emscripten_set_main_loop_arg(imageWeb, c, 0, 1);
#else
        Coquille c(moteur, scene, taille, fumee, aPropos);
        while (c.image()) {}
#endif
    } catch (const std::exception& e) {
        std::fprintf(stderr, "%s\n", e.what());
        SDL_Quit();
        return 1;
    }
    SDL_Quit();
    return 0;
}
