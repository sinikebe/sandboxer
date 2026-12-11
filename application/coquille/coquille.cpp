// Coquille commune de l'application de test : fenêtre SDL2, choix des
// interactions et de la scène, pinceau, vitesse, zoom, inspection d'un pixel, banc de
// mesure. Elle part de implementations/demo/app.hpp et ne connaît les moteurs
// que par l'interface SbxMoteur.
#ifndef __ANDROID__
#define SDL_MAIN_HANDLED   // sur Android, SDL.h renomme main en SDL_main, appelé par SDLActivity
#endif
#include <SDL.h>
#ifdef __ANDROID__
#include <jni.h>
#endif

#include "interface.hpp"
#include "banc.hpp"
#include "configuration.hpp"
#include "gpu.hpp"
#include "version.h"
#include "scenes.hpp"
#include "silhouettes.hpp"
#include "../../implementations/cpp-sdl2/playback.hpp"
#ifndef __EMSCRIPTEN__
#include "../lanceur/systeme.hpp"
#endif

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
#include <ctime>
#include <fstream>
#include <memory>
#include <stdexcept>
#include <string>
#include <vector>

extern "C" const char sbx_historique[];

namespace {

using namespace sbx::ui;

constexpr double tick = 1.0 / sandboxer::Playback::baseStepsPerSecond;

// Liens avec le lanceur, passés en ligne de commande quand il lance l'application.
struct LienLanceur {
    std::string donnees;   // dossier des réglages et rapports de cette version
    std::string temoin;    // fichier à écrire une fois le démarrage réussi
    std::string lanceur;   // chemin du lanceur, pour le rouvrir ou le remplacer
} lien;

#ifndef __EMSCRIPTEN__
// Écrit le témoin de démarrage, puis met en place un nouveau lanceur
// (« <lanceur>.new ») déposé par l'ancien, une fois celui-ci fermé.
void confirmerDemarrage() {
    if (!lien.temoin.empty()) {
        std::ofstream(std::filesystem::u8path(lien.temoin)) << "ok\n";
    }
    if (lien.lanceur.empty()) return;
    const auto cible = std::filesystem::u8path(lien.lanceur);
    auto nouveau = cible;
    nouveau += ".new";
    std::error_code e;
    if (!std::filesystem::exists(nouveau, e)) return;
    std::thread([cible, nouveau] {
        for (int essai = 0; essai < 40; ++essai) {   // le lanceur se ferme juste après le témoin
            if (sbx::sys::remplacer(nouveau, cible)) return;
            std::this_thread::sleep_for(std::chrono::milliseconds(250));
        }
    }).detach();
}
#endif

std::runtime_error erreurSdl(const char* operation) {
    return std::runtime_error(std::string(operation) + " : " + SDL_GetError());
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

// Conserve les nuances du grain et de la hauteur. À saturation, le sable
// réfléchit ici la moitié de la lumière du même sable sec.
std::uint32_t couleurSable(std::uint32_t sec, std::uint8_t saturation) {
    if (!saturation) return sec;
    const int lumiere = 510 - saturation;
    const auto canal = [&](int decalage) { return int((sec >> decalage) & 255) * lumiere / 510; };
    return rgb(canal(16), canal(8), canal(0));
}

// Vue de dessus : la nuance du moteur assombrit la couleur du matériau (eau
// profonde plus sombre, terrain haut plus clair).
void dessinerCarte(SDL_Texture* tex, const std::vector<std::uint8_t>& m, const std::vector<std::uint8_t>& nuances,
                  const std::vector<std::uint8_t>& saturations, int w, int h, const sbx::Personnages& personnages) {
    static const int base[4][3] = {{150, 140, 120}, {70, 170, 215}, {226, 184, 120}, {110, 118, 114}};
    void* pixels = nullptr;
    int pitch = 0;
    if (SDL_LockTexture(tex, nullptr, &pixels, &pitch) < 0) throw erreurSdl("Texture");
    for (int y = 0; y < h; ++y) {
        auto* out = reinterpret_cast<std::uint32_t*>(static_cast<std::uint8_t*>(pixels) + y * pitch);
        for (int x = 0; x < w; ++x) {
            const std::size_t i = std::size_t(y) * w + x;
            const int* c = base[m[i] & 3];
            const int n = nuances[i];
            const auto couleur = rgb(c[0] * n / 255, c[1] * n / 255, c[2] * n / 255);
            out[x] = m[i] == SBX_SABLE && !saturations.empty() ? couleurSable(couleur, saturations[i]) : couleur;
        }
    }
    dessinerPersonnages(pixels, pitch, w, h, personnages);
    SDL_UnlockTexture(tex);
}

void dessinerGrille(SDL_Texture* tex, const std::vector<std::uint8_t>& m, const std::vector<std::uint8_t>& saturations,
                   const std::vector<std::uint8_t>& condensat, const std::vector<std::uint8_t>& depots,
                   int w, int h, const Palette& pal,
                   const sbx::Personnages& personnages) {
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
            case SBX_AIR: {
                out[x] = tons.air;
                if (!condensat.empty()) {
                    const auto i = std::size_t(y) * w + x;
                    if (condensat[i]) out[x] = condensat[i] < 4 ? 0xffcbdce0 : 0xff60b6ec;
                    else if (depots[i]) out[x] = 0xff83c7bd;
                }
                break;
            }
            case SBX_EAU: out[x] = y > 0 && c[x - w] == SBX_AIR ? 0xffa9e1d7 : tons.eau; break;
            case SBX_CORPS: out[x] = 0xff545d63; break;
            case SBX_ROCHE: out[x] = (y == 0 || c[x - w] != SBX_ROCHE) ? 0xff84918b : 0xff4f5c58; break;
            default: {
                std::uint32_t bruit = graineLigne ^ (std::uint32_t(x) * 2246822519u);
                bruit = (bruit ^ (bruit >> 16)) * 3266489917u;
                const auto sec = tons.sable[bruit >> 29];
                out[x] = saturations.empty() ? sec : couleurSable(sec, saturations[std::size_t(y) * w + x]);
            }
            }
        }
    }
    dessinerPersonnages(pixels, pitch, w, h, personnages);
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
struct Tailles { int w, h; const char* libelle; };
constexpr Tailles tailles[] = {
    {320, 180, "320X180"}, {640, 360, "640X360"}, {960, 540, "960X540"}, {1920, 1080, "1920X1080"}};

// ---- Application ----
class Coquille {
public:
    Coquille(sbx::Configuration config, int scene, int taille, bool fumee, bool aPropos = false)
        : config_(std::move(config)), scene_(scene), taille_(taille), fumee_(fumee), camera_(1, 1) {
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
    ~Coquille() { if (monde_) moteurMonde_->detruire(monde_); }

    // Une image. Renvoie faux pour quitter.
    bool image();

private:
    struct Detruire {
        void operator()(SDL_Window* w) const { SDL_DestroyWindow(w); }
        void operator()(SDL_Renderer* r) const { SDL_DestroyRenderer(r); }
        void operator()(SDL_Texture* t) const { SDL_DestroyTexture(t); }
    };

    const SbxMoteur& moteur() const { return *config_.moteur; }
    int largeur() const { return tailles[taille_].w; }
    int hauteur() const { return tailles[taille_].h; }

    void chargerScene() {
        // Le monde est recréé avec les réglages courants : ceux fixés à la
        // création prennent effet ici, ceux modifiés à chaud sont conservés.
        if (monde_) { moteurMonde_->detruire(monde_); monde_ = nullptr; }
        const auto& def = sbx::scenes()[std::size_t(scene_)];
        const sbx::Scene s = sbx::construireScene(def, largeur(), hauteur(), graine_);
        const SbxScene contrat = s.contrat(interactions_);
        personnages_.charger(contrat, &moteur());
        monde_ = config_.creer(contrat);
        moteurMonde_ = config_.moteur;
        avertissement_ = sbx::decrireIncompatibilites(moteur(), sbx::incompatibilites(s, moteur()));
        auto avertir = [&](const std::string& texte) {
            if (!avertissement_.empty()) avertissement_ += '\n';
            avertissement_ += texte;
        };
        if (monde_ && !personnages_.placer(moteur(), monde_))
            avertir("VOLUME INDISPONIBLE POUR LES CORPS");
        if (personnages_.decorSeulEnVueDeDessus())
            avertir("VUE DE DESSUS / DECOR SANS PERSONNAGES");
        else if (personnages_.parcoursEnPlan())
            avertir("VUE DE DESSUS / PERSONNAGES EN PLAN, APPUIS SUR LE TERRAIN");
        else if (!s.parcours.empty() && !moteur().remuer_eau)
            avertir("SILLAGE DES PERSONNAGES INDISPONIBLE SUR CE MOTEUR");
        if (!monde_) avertir(config_.nom() + " : CREATION IMPOSSIBLE A CETTE TAILLE");
        // Un réglage à chaud que le monde n'a pas pu prendre (GPU absent) revient
        // à sa valeur en vigueur : le bouton montre ce qui tourne vraiment.
        if (monde_ && moteur().reglage)
            for (int i = 0; i < moteur().nb_reglages; ++i) {
                const SbxReglage& r = moteur().reglages[i];
                if (!r.a_chaud) continue;
                const int voulu = config_.valeurs[std::size_t(i)], obtenu = moteur().reglage(monde_, i, -1);
                if (obtenu == voulu || obtenu < 0 || obtenu >= r.nb_valeurs) continue;
                config_.valeurs[std::size_t(i)] = obtenu;
                signalerRefus(r, voulu);
            }
        materiaux_.assign(std::size_t(largeur()) * hauteur(), SBX_AIR);
        saturations_.resize((contrat.interactions & (SBX_ABSORPTION | SBX_CYCLE_EAU)) && moteur().saturations_sable ? materiaux_.size() : 0);
        condensat_.resize((contrat.interactions & SBX_CYCLE_EAU) && moteur().cycle_image ? materiaux_.size() : 0);
        depots_.resize(condensat_.size());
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

    void basculerInteraction(unsigned regle) {
        if (!interactionGeree(regle)) return;
        interactions_ ^= regle;
        chargerScene();
    }
    // Une règle facultative n'a d'effet que dans un moteur qui la porte.
    bool interactionGeree(unsigned regle) const {
        const SbxMoteur& m = moteur();
        return regle == SBX_ABSORPTION ? m.saturations_sable != nullptr
             : regle == SBX_EMPREINTES ? m.appuyer_sable != nullptr
             : m.cycle_eau != nullptr;
    }
    // Bouton MOTEUR et touche TAB : moteur suivant du registre, avec son
    // préréglage par défaut, sur la même scène.
    void moteurSuivant() {
        int k = 0;
        while (k < sbx_nb_moteurs && sbx_moteurs[k] != config_.moteur) ++k;
        config_ = sbx::configurationDuPrereglage(*sbx_moteurs[(k + 1) % sbx_nb_moteurs], 0);
        unsigned gerees = 0;
        for (unsigned regle : {unsigned(SBX_ABSORPTION), unsigned(SBX_EMPREINTES), unsigned(SBX_CYCLE_EAU)})
            if (interactionGeree(regle)) gerees |= regle;
        interactions_ &= gerees;
        // Les boutons de l'ancien moteur ne valent plus rien avant la prochaine mise en page.
        prereglages_.clear();
        reglages_.clear();
        chargerScene();
    }

    void signalerRefus(const SbxReglage& r, int v) {
        const bool gpu = !std::strcmp(r.id, "gpu");
        message_ = gpu ? std::string(sbx::gpu::description())
                       : std::string(r.nom) + " " + r.libelles[v] + " : INDISPONIBLE A CETTE TAILLE";
        messageFin_ = SDL_GetTicks() + 5000;
    }

    // Passe le réglage `i` du moteur à la valeur `v` : à chaud si le moteur le
    // permet, sinon en rechargeant la scène.
    void fixerReglage(int i, int v) {
        const SbxReglage& r = moteur().reglages[i];
        if (r.a_chaud && monde_ && moteur().reglage) {
            const int obtenu = moteur().reglage(monde_, i, v);
            config_.valeurs[std::size_t(i)] = obtenu;
            if (obtenu != v) signalerRefus(r, v);
        } else {
            config_.valeurs[std::size_t(i)] = v;
            chargerScene();
        }
    }
    // Touche M : valeur suivante du dernier réglage modifiable à chaud (la mise à niveau).
    void reglageSuivant() {
        for (int i = moteur().nb_reglages - 1; i >= 0; --i)
            if (moteur().reglages[i].a_chaud) {
                fixerReglage(i, (config_.valeurs[std::size_t(i)] + 1) % moteur().reglages[i].nb_valeurs);
                return;
            }
    }

    void disposer(int w, int h);
    void dessiner(int sx, int sy);
    void cliquer(int x, int y);
    void lancerBanc(bool echelleCycle = false) {
        sbx::ProtocoleBanc p;
        p.largeur = largeur(); p.hauteur = hauteur(); p.graine = graine_;
        p.echelleCycle = echelleCycle;
        p.echauffement = 100; p.mesures = 300;
        // Hors du moteur par défaut : la configuration affichée, avec les règles qu'elle porte.
        if (!echelleCycle && config_.moteur != sbx_moteurs[0]) {
            p.moteurs = {config_.id()};
            p.interactions = {0};
        }
        banc_ = std::make_unique<sbx::Banc>(p);
        message_ = "MESURE EN COURS";
    }
    void finirBanc() {
        const std::string r = banc_->rapport();
        std::fputs(r.c_str(), stdout);
        std::fflush(stdout);
        const bool copie = SDL_SetClipboardText(r.c_str()) == 0;
        message_ = banc_->reussi() ? "MESURE TERMINEE" : "MESURE INCOMPLETE";
        message_ += copie ? " : RAPPORT COPIE DANS LE PRESSE-PAPIERS" : " : RAPPORT DANS LA CONSOLE";
#ifndef __EMSCRIPTEN__
        if (!lien.donnees.empty()) {
            std::error_code e;
            const auto dossier = std::filesystem::u8path(lien.donnees) / "rapports";
            std::filesystem::create_directories(dossier, e);
            char nom[64];
            const std::time_t t = std::time(nullptr);
            std::strftime(nom, sizeof nom, "banc-%Y%m%d-%H%M%S.txt", std::localtime(&t));
            if (std::ofstream(dossier / nom) << r) message_ += " ET ENREGISTRE";
        }
#endif
        messageFin_ = SDL_GetTicks() + 8000;
        banc_.reset();
    }

    std::unique_ptr<SDL_Window, Detruire> fenetre_;
    std::unique_ptr<SDL_Renderer, Detruire> rendu_;
    std::unique_ptr<SDL_Texture, Detruire> texture_;
    std::unique_ptr<Palette> palette_;
    int texW_ = 0, texH_ = 0;

    sbx::Configuration config_;             // moteur et réglages choisis
    const SbxMoteur* moteurMonde_ = nullptr; // moteur qui a créé monde_
    unsigned interactions_ = 0;
    int scene_, taille_;
    bool fumee_;
    std::uint32_t graine_ = 1;
    void* monde_ = nullptr;
    std::vector<std::uint8_t> materiaux_, nuances_, saturations_, condensat_, depots_;
    sbx::Personnages personnages_;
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
    Bouton sable_, eau_, ralentir_, accelerer_, pause_, pasAPas_, mesurer_, echelleCycle_, taille_b_, versions_, replier_;
    Bouton absorption_, empreintes_, cycle_, moteurB_;
    // Rangées des préréglages et des réglages : -1 selon la place (repliées dans
    // une petite fenêtre, issue #36), 0 repliées, 1 dépliées par l'utilisateur.
    int reglagesVisibles_ = -1;
    bool temoinEcrit_ = false, quitter_ = false;
    std::vector<Bouton> prereglages_, reglages_, scenes_;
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
    versions_.r.w = 0;
#if defined(__EMSCRIPTEN__)
    const bool selecteur = !urlNote().empty();   // publiée sur le site : /<branche>/<build>/
#elif defined(__ANDROID__)
    const bool selecteur = true;                 // écran Versions de l'application Android
#else
    const bool selecteur = !lien.lanceur.empty();
#endif
    if (selecteur) { bouton(versions_, "VERSIONS"); placer(versions_); }
    // En fin de rangée : les boutons qui précèdent gardent leur place.
    moteurB_.r.w = 0;
    if (sbx_nb_moteurs > 1) { bouton(moteurB_, std::string("MOTEUR : ") + moteur().nom); placer(moteurB_); }
    aProposB_.choisi = aPropos_;
    sable_.choisi = pinceau_ == SBX_SABLE; eau_.choisi = pinceau_ == SBX_EAU;
    sable_.actif = moteur().materiaux_pinceau & SBX_BIT(SBX_SABLE);
    eau_.actif = moteur().materiaux_pinceau & SBX_BIT(SBX_EAU);
    ralentir_.actif = lecture_.canSlowDown(); accelerer_.actif = lecture_.canSpeedUp();
    aLaLigne();

    // Changer une règle recrée la scène avec la même graine.
    auto interaction = [&](Bouton& b, const char* nom, unsigned regle) {
        b.choisi = (interactions_ & regle) != 0;
        bouton(b, std::string(nom) + (b.choisi ? " OUI" : " NON"));
        b.actif = interactionGeree(regle);
        placer(b);
    };

    interaction(absorption_, "ABSORPTION (A)", SBX_ABSORPTION);
    interaction(empreintes_, "EMPREINTES (E)", SBX_EMPREINTES);
    interaction(cycle_, "CYCLE EAU (C)", SBX_CYCLE_EAU);
    // Rangées 3 et 4 : préréglages du moteur, puis un bouton par réglage (clic : valeur suivante).
    // Dans une petite fenêtre, elles se replient derrière le bouton « REGLAGES »
    // pour laisser la place à la scène.
    const SbxMoteur& m = moteur();
    const bool aDesReglages = m.nb_prereglages > 1 || m.nb_reglages > 0;
    const bool deplie = aDesReglages && (reglagesVisibles_ < 0 ? w >= 900 && h >= 560 : reglagesVisibles_ == 1);
    replier_.r.w = 0;
    if (aDesReglages) {
        // Repliées, le bouton rappelle le préréglage en cours.
        const int p = config_.prereglage();
        bouton(replier_, deplie ? "REGLAGES -" : std::string("REGLAGES + : ") + (p >= 0 ? m.prereglages[p].nom : "PERSONNALISE"));
        replier_.choisi = deplie;
        placer(replier_);
    }
    bouton(echelleCycle_, "BANC CLIMAT"); placer(echelleCycle_);
    aLaLigne();
    prereglages_.resize(deplie && m.nb_prereglages > 1 ? std::size_t(m.nb_prereglages) : 0);
    const int prereglage = config_.prereglage();
    for (std::size_t i = 0; i < prereglages_.size(); ++i) {
        bouton(prereglages_[i], m.prereglages[i].nom);
        prereglages_[i].choisi = int(i) == prereglage;
        placer(prereglages_[i]);
    }
    if (!prereglages_.empty()) aLaLigne();
    reglages_.resize(deplie ? std::size_t(m.nb_reglages) : 0);
    for (int i = 0; i < int(reglages_.size()); ++i) {
        const SbxReglage& r = m.reglages[i];
        bouton(reglages_[std::size_t(i)], std::string(r.nom) + " : " + r.libelles[config_.valeurs[std::size_t(i)]]);
        placer(reglages_[std::size_t(i)]);
    }
    if (!reglages_.empty()) aLaLigne();

    // Rangée 5 : scènes communes
    const auto& defs = sbx::scenes();
    scenes_.resize(defs.size());
    for (std::size_t i = 0; i < defs.size(); ++i) {
        bouton(scenes_[i], defs[i].bouton);
        scenes_[i].choisi = int(i) == scene_;
        placer(scenes_[i]);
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
#ifdef __EMSCRIPTEN__
    if (versions_.r.w > 0 && dans(versions_.r, x, y)) {
        // Le sélecteur web est à la racine du site, deux niveaux au-dessus de /<branche>/<build>/.
        const std::string depuis = historique_.identifiant + "/" + sbx::infoVersion().build;
        emscripten_run_script(("location.href='../../versions/?depuis=" + depuis + "'").c_str());
        return;
    }
#elif defined(__ANDROID__)
    if (versions_.r.w > 0 && dans(versions_.r, x, y)) {
        // SandboxerActivity.ouvrirVersions() ouvre l'écran Versions (Java).
        auto* env = static_cast<JNIEnv*>(SDL_AndroidGetJNIEnv());
        auto activite = static_cast<jobject>(SDL_AndroidGetActivity());
        if (env && activite) {
            jclass classe = env->GetObjectClass(activite);
            jmethodID m = env->GetMethodID(classe, "ouvrirVersions", "()V");
            if (m) env->CallVoidMethod(activite, m);
            if (env->ExceptionCheck()) env->ExceptionClear();
            env->DeleteLocalRef(classe);
            env->DeleteLocalRef(activite);
        }
        return;
    }
#else
    if (versions_.r.w > 0 && dans(versions_.r, x, y)) {
        // Rouvre le lanceur sur son sélecteur et ferme cette version.
        auto p = sbx::sys::lancer(std::filesystem::u8path(lien.lanceur), {"--choisir"});
        if (p.valide()) { p.liberer(); quitter_ = true; }
        else { message_ = "IMPOSSIBLE D'OUVRIR LE LANCEUR"; messageFin_ = SDL_GetTicks() + 5000; }
        return;
    }
#endif
    if (aPropos_) { cliquerAPropos(x, y); return; }
    auto touche = [&](const Bouton& b) { return b.r.w > 0 && dans(b.r, x, y); };
    if (touche(pause_)) { enPause_ = !enPause_; lecture_.clearFraction(); }
    else if (touche(pasAPas_)) { enPause_ = true; if (monde_) { personnages_.avancer(moteur(), monde_); ++pas_; sale_ = true; } }
    else if (touche(ralentir_)) lecture_.adjustSpeed(-1);
    else if (touche(accelerer_)) lecture_.adjustSpeed(1);
    else if (touche(sable_) && sable_.actif) pinceau_ = SBX_SABLE;
    else if (touche(eau_) && eau_.actif) pinceau_ = SBX_EAU;
    else if (touche(taille_b_)) { taille_ = (taille_ + 1) % int(std::size(tailles)); chargerScene(); }
    else if (touche(mesurer_)) lancerBanc();
    else if (touche(echelleCycle_)) lancerBanc(true);
    else if (touche(moteurB_)) moteurSuivant();
    else if (touche(absorption_)) basculerInteraction(SBX_ABSORPTION);
    else if (touche(empreintes_)) basculerInteraction(SBX_EMPREINTES);
    else if (touche(cycle_)) basculerInteraction(SBX_CYCLE_EAU);
    else if (touche(replier_)) reglagesVisibles_ = replier_.choisi ? 0 : 1;
    else if (dans(vue_, x, y)) {
        peinture_ = true;
        if (monde_) { const auto p = camera_.pixel(vue_, x, y); moteur().deposer(monde_, p.x, p.y, pinceauRayon_, pinceau_); sale_ = true; }
    } else {
        for (int i = 0; i < int(prereglages_.size()); ++i)
            if (touche(prereglages_[i])) { config_ = sbx::configurationDuPrereglage(moteur(), i); chargerScene(); return; }
        for (int i = 0; i < int(reglages_.size()); ++i)
            if (touche(reglages_[i])) { fixerReglage(i, (config_.valeurs[std::size_t(i)] + 1) % moteur().reglages[i].nb_valeurs); return; }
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
        if (!saturations_.empty()) moteur().saturations_sable(monde_, saturations_.data());
        if (!condensat_.empty()) moteur().cycle_image(monde_, condensat_.data(), depots_.data());
        if (moteur().nuances) {
            nuances_.resize(materiaux_.size());
            moteur().nuances(monde_, nuances_.data());
            dessinerCarte(texture_.get(), materiaux_, nuances_, saturations_, largeur(), hauteur(), personnages_);
        } else dessinerGrille(texture_.get(), materiaux_, saturations_, condensat_, depots_, largeur(), hauteur(), *palette_, personnages_);
        sale_ = false;
    }
    if (aPropos_) dessinerAPropos();
    else if (SDL_RenderCopy(r, texture_.get(), &camera_.zone, &vue_) < 0) throw erreurSdl("Affichage");

    for (auto* b : {&pause_, &pasAPas_, &ralentir_, &accelerer_, &sable_, &eau_, &taille_b_, &mesurer_, &echelleCycle_, &aProposB_})
        dessinerBouton(r, *b, e, b == &sable_ ? 0xe3b77a : b == &eau_ ? 0x71c6cc : 0x8ea89d);
    if (moteurB_.r.w) dessinerBouton(r, moteurB_, e, 0xc9b2e0);
    dessinerBouton(r, absorption_, e, 0x71c6cc);
    dessinerBouton(r, empreintes_, e, 0xe3b77a);
    dessinerBouton(r, cycle_, e, 0x60b6ec);
    if (replier_.r.w) dessinerBouton(r, replier_, e, 0xc9b2e0);
    for (auto& b : prereglages_) dessinerBouton(r, b, e, 0xe5bc80);
    for (auto& b : reglages_) dessinerBouton(r, b, e, 0xc9b2e0);
    for (auto& b : scenes_) dessinerBouton(r, b, e);
    if (versions_.r.w) dessinerBouton(r, versions_, e, 0x8ea89d);

    // Ligne d'état : vitesse, pas, temps par pas, statistique du moteur, avertissement
    char ligne[256];
    std::snprintf(ligne, sizeof ligne, "%s  %s  VITESSE %s  PAS %ld  %.2f MS/PAS  FILS %d", moteur().nom, enPause_ ? "PAUSE" : "SIMULATION",
                  lecture_.label(), pas_, msParPas_, sbx_fils());
    std::string etat = ligne;
    if (monde_ && moteur().statistique) {
        char stat[96] = {0};
        moteur().statistique(monde_, stat, sizeof stat);
        if (stat[0]) { etat += "  "; etat += stat; }
    }
    texte(r, 12, ligneStatut_, etat, 0xa6b9b3, e);
    int yLegende = vue_.y + 4;
    if (!avertissement_.empty()) {
        const int colonnes = std::max(1, (vue_.w - 8) / (6 * e));
        for (const auto& avis : couper(avertissement_, colonnes)) {
            texte(r, vue_.x + 4, yLegende, avis, 0xe58a6f, e);
            yLegende += 8 * e + 2;
        }
    }

    if (!aPropos_ && monde_ && !personnages_.liste().empty()) {
        int y = yLegende;
        for (const auto& a : personnages_.liste()) {
            const auto& style = silhouette(a, personnages_.pas());
            const std::string libelle = std::string(style.nom) + "  " + a.etat();
            SDL_Rect fond{vue_.x + 4, y, largeurTexte(libelle, e) + 6, 8 * e + 2};
            encre(r, 0x22302f);
            SDL_RenderFillRect(r, &fond);
            texte(r, fond.x + 3, y + 1, libelle, style.accent & 0xffffff, e);
            y += fond.h;
        }
    }

    // Inspection du pixel sous le curseur
    const int hl = 7 * e + 8;
    std::string inspection = "DEPOSER : CLIC   PAUSE : ESPACE   UN PAS : N   RECOMMENCER : R   ZOOM : MOLETTE   VUE : 0";
    if (!aPropos_ && (dans(absorption_.r, sx, sy) || dans(empreintes_.r, sx, sy) || dans(cycle_.r, sx, sy))) {
        inspection = "CHANGER UNE INTERACTION RELANCE LA SCENE AVEC LA MEME GRAINE";
    } else if (monde_ && !aPropos_ && dans(vue_, sx, sy) && moteur().inspecter) {
        const auto p = camera_.pixel(vue_, sx, sy);
        SbxPixel px{};
        if (moteur().inspecter(monde_, p.x, p.y, &px)) {
            static constexpr std::array<const char*, 5> noms{"AIR", "EAU", "SABLE", "ROCHE", "CORPS"};
            const char* nom = px.materiau < noms.size() ? noms[px.materiau] : "?";
            std::snprintf(ligne, sizeof ligne, "%s (%d, %d)", nom, p.x, p.y);
            inspection = ligne;
            const bool sable = px.materiau == SBX_SABLE && !saturations_.empty();
            if (sable) {
                const unsigned pourcent = (100u * px.saturation + 127) / 255;
                std::snprintf(ligne, sizeof ligne, "  SATURATION %u%%", pourcent);
                inspection += ligne;
            }
            sbx_cycle_cell air{};
            if (px.materiau != SBX_CORPS && (interactions_ & SBX_CYCLE_EAU) && moteur().cycle_local &&
                moteur().cycle_local(monde_, p.x, p.y, &air)) {
                std::snprintf(ligne, sizeof ligne, "  %.1f C", air.temperature / 10.0);
                inspection += ligne;
                if (px.materiau == SBX_AIR) {
                    std::snprintf(ligne, sizeof ligne, "  HR %u%%  CONDENSAT %u/64", unsigned(air.relative_humidity),
                                  unsigned(air.condensate));
                    inspection += ligne;
                    if (air.deposited_water) {
                        std::snprintf(ligne, sizeof ligne, "  DEPOT %u/64", unsigned(air.deposited_water));
                        inspection += ligne;
                    }
                }
            } else if (px.a_etat) {
                std::snprintf(ligne, sizeof ligne, "  TEMPERATURE %d  HUMIDITE %u",
                              int(px.temperature), unsigned(px.humidite));
                inspection += ligne;
            } else if (!sable && px.materiau != SBX_CORPS) inspection += "  PAS D'ETAT LOCAL DANS CE MOTEUR";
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
            case SDLK_n: enPause_ = true; pasDus = 0; if (monde_) { personnages_.avancer(moteur(), monde_); ++pas_; sale_ = true; } break;
            case SDLK_MINUS: case SDLK_KP_MINUS: lecture_.adjustSpeed(-1); break;
            case SDLK_EQUALS: case SDLK_PLUS: case SDLK_KP_PLUS: lecture_.adjustSpeed(1); break;
            case SDLK_r: chargerScene(); pasDus = 0; break;
            case SDLK_a: if (!aPropos_) { basculerInteraction(SBX_ABSORPTION); pasDus = 0; } break;
            case SDLK_e: if (!aPropos_) { basculerInteraction(SBX_EMPREINTES); pasDus = 0; } break;
            case SDLK_c: if (!aPropos_) { basculerInteraction(SBX_CYCLE_EAU); pasDus = 0; } break;
            case SDLK_m: if (monde_) reglageSuivant(); break;
            case SDLK_TAB: if (!aPropos_ && sbx_nb_moteurs > 1) { moteurSuivant(); pasDus = 0; } break;
            case SDLK_g:
                for (int i = 0; monde_ && i < moteur().nb_reglages; ++i)
                    if (!std::strcmp(moteur().reglages[i].id, "gpu")) { fixerReglage(i, 1 - config_.valeurs[std::size_t(i)]); break; }
                break;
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
            personnages_.avancer(moteur(), monde_);
            const double ms = (SDL_GetPerformanceCounter() - a) / frequence * 1000;
            msParPas_ = msParPas_ == 0 ? ms : msParPas_ * 0.9 + ms * 0.1;
            ++pas_;
            sale_ = true;
            // Garder les commandes réactives si la scène ne suit pas la vitesse choisie.
            if ((SDL_GetPerformanceCounter() - debut) / frequence >= tick) break;
        }
    }

    dessiner(souris.x, souris.y);
#ifndef __EMSCRIPTEN__
    // Témoin de démarrage : une image affichée et au moins un pas simulé.
    if (!temoinEcrit_ && (pas_ > 0 || !monde_ || enPause_)) { temoinEcrit_ = true; confirmerDemarrage(); }
#endif
    if (quitter_) return false;
    if (fumee_ && ++images_ >= 4) {
        std::printf("OK : %s (%s), scène %s, %d x %d, %ld pas simules et affiches\n",
                    config_.id().c_str(), config_.reglages().c_str(), sbx::scenes()[scene_].id, largeur(), hauteur(), pas_);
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
    sbx::Configuration config = sbx::prereglages().front();
    int scene = 0, taille = 2;
    bool fumee = false, aPropos = false;
    for (int i = 1; i < argc; ++i) {
        const std::string a = argv[i];
        const char* v = i + 1 < argc ? argv[i + 1] : nullptr;
        if (a == "--smoke-test" || a == "--fumee") fumee = true;
        else if (a == "--a-propos") aPropos = true;
        else if (a == "--moteur" && v) {
            std::string erreur;
            if (!sbx::lireConfiguration(v, config, &erreur)) { std::fprintf(stderr, "Moteur : %s\n", erreur.c_str()); return 2; }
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
        else if (a == "--donnees" && v) { lien.donnees = v; ++i; }
        else if (a == "--temoin" && v) { lien.temoin = v; ++i; }
        else if (a == "--lanceur" && v) { lien.lanceur = v; ++i; }
        else if (a == "--version") {
            const auto ver = sbx::infoVersion();
            std::printf("%s %s %s %s\n", ver.branche.c_str(), ver.build.c_str(), ver.commit.c_str(), ver.plateforme.c_str());
            return 0;
        } else {
            std::fprintf(stderr, "Usage : %s [--moteur configuration] [--scene id] [--taille 960X540] [--fils N] [--a-propos] [--smoke-test] [--version]\n", argv[0]);
            return 2;
        }
    }
    SDL_SetMainReady();
#if defined(__linux__) && !defined(__ANDROID__)
    // Le GPU des moteurs passe par EGL (moteurs/gpu.cpp). Sous X11, SDL prend
    // GLX par défaut, et un fil ne peut pas mêler GLX et EGL : demander EGL.
    SDL_SetHint("SDL_VIDEO_X11_FORCE_EGL", "1");
#endif
    if (SDL_Init(SDL_INIT_VIDEO) < 0) {
        std::fprintf(stderr, "SDL2 : %s\n", SDL_GetError());
        return 1;
    }
    try {
#ifdef __EMSCRIPTEN__
        auto* c = new Coquille(config, scene, taille, fumee, aPropos);
        emscripten_set_main_loop_arg(imageWeb, c, 0, 1);
#else
        Coquille c(config, scene, taille, fumee, aPropos);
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
