// Lanceur de l'application de test (Windows et Linux).
//
// Il garde chaque version téléchargée dans son propre dossier, lance la version
// par défaut, et propose un sélecteur de version groupé par branche. Rien ne
// part sur le réseau au démarrage : la liste des releases n'est lue qu'à
// l'ouverture du sélecteur ou sur « Rechercher une mise à jour ».
//
//   Sandboxer/
//     sandboxer(.exe)              ce lanceur
//     versions/<branche>-<build>/  application d'un build (jamais modifiée), version.txt, derniere-utilisation
//     donnees/<branche>-<build>/   réglages et rapports de ce build (survivent à l'éviction du binaire)
//     etat.txt                     version confirmée, version à l'essai, nombre d'anciennes versions gardées
//
// Une version choisie est « à l'essai » jusqu'à ce qu'elle écrive son témoin de
// démarrage ; sinon le lanceur revient à la dernière version confirmée.
#include "../coquille/interface.hpp"
#include "json.hpp"
#include "sha256.hpp"
#include "systeme.hpp"
#include "version.h"

#include <algorithm>
#include <atomic>
#include <ctime>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <sstream>

namespace fs = std::filesystem;
using namespace sbx::ui;

namespace {

constexpr int VERSION_LANCEUR = 1;   // à augmenter quand le lanceur change
constexpr int DELAI_TEMOIN_S = 30;

#ifdef _WIN32
const char* const ACTIF_APPLICATION = "sandboxer-windows-x86_64.exe";
const char* const ACTIF_LANCEUR = "sandboxer-lanceur-windows-x86_64.exe";
const char* const NOM_APPLICATION = "sandboxer-app.exe";
#else
const char* const ACTIF_APPLICATION = "sandboxer-linux-x86_64";
const char* const ACTIF_LANCEUR = "sandboxer-lanceur-linux-x86_64";
const char* const NOM_APPLICATION = "sandboxer-app";
#endif

std::map<std::string, std::string> lireCles(const std::string& texte) {
    std::map<std::string, std::string> m;
    std::istringstream in(texte);
    std::string l;
    while (std::getline(in, l)) {
        auto p = l.find('=');
        if (p != std::string::npos) m[l.substr(0, p)] = l.substr(p + 1);
    }
    return m;
}

std::string ecrireCles(const std::map<std::string, std::string>& m) {
    std::string t;
    for (const auto& [k, v] : m) t += k + "=" + v + "\n";
    return t;
}

struct Version {
    std::string id;           // <identifiant>-<build>
    std::string branche, identifiant, commit, titre, date;
    long build = 0;
    bool locale = false, enLigne = false;
    long long derniereUtilisation = 0;
    std::string urlApplication, urlManifeste, urlRelease;
};

class Lanceur {
public:
    Lanceur() : racine_(sbx::sys::executable().parent_path()) {
        fs::create_directories(racine_ / "versions");
        fs::create_directories(racine_ / "donnees");
        etat_ = lireCles(sbx::sys::lireTexte(racine_ / "etat.txt"));
        if (!etat_.count("garder")) etat_["garder"] = "5";
        nettoyerPartiels();
        lireLocales();
        resoudreEssai();
    }

    std::string confirmee() const { auto it = etat_.find("confirmee"); return it == etat_.end() ? "" : it->second; }
    bool locale(const std::string& id) const { return versions_.count(id) && versions_.at(id).locale; }

    // Démarrage normal : lance la version confirmée sans ouvrir le sélecteur.
    bool lancerParDefaut() {
        const auto id = confirmee();
        if (id.empty() || !locale(id)) return false;
        marquerUtilisation(id);
        auto p = sbx::sys::lancer(binaire(id), argumentsApplication(id));
        const bool lance = p.valide();
        p.liberer();
        return lance;
    }

    int executerSelecteur();

private:
    fs::path racine_;
    std::map<std::string, std::string> etat_;
    std::map<std::string, Version> versions_;
    std::string message_;
    std::uint32_t couleurMessage_ = 0xbac9c5;
    std::string selection_;
    std::set<std::string> deplies_;
    int defilement_ = 0;

    // Téléchargement en arrière-plan
    std::thread tache_;
    std::atomic<bool> occupe_{false};
    std::mutex verrou_;
    std::string resultatTache_;
    bool listeChargee_ = false;
    std::string lanceurDisponible_;

    fs::path dossier(const std::string& id) const { return racine_ / "versions" / id; }
    fs::path binaire(const std::string& id) const { return dossier(id) / NOM_APPLICATION; }
    fs::path temoin(const std::string& id) const { return dossier(id) / "demarrage-ok"; }

    std::vector<std::string> argumentsApplication(const std::string& id) const {
        return {"--donnees", (racine_ / "donnees" / id).u8string(), "--temoin", temoin(id).u8string(),
                "--lanceur", sbx::sys::executable().u8string()};
    }

    void sauverEtat() { sbx::sys::ecrireAtomique(racine_ / "etat.txt", ecrireCles(etat_)); }

    void nettoyerPartiels() {
        std::error_code e;
        for (auto& d : fs::directory_iterator(racine_ / "versions", e))
            if (d.path().extension() == ".part") fs::remove_all(d.path(), e);
    }

    void lireLocales() {
        std::error_code e;
        for (auto& d : fs::directory_iterator(racine_ / "versions", e)) {
            if (!d.is_directory() || !fs::exists(d.path() / NOM_APPLICATION)) continue;
            const auto c = lireCles(sbx::sys::lireTexte(d.path() / "version.txt"));
            Version v;
            v.id = d.path().filename().u8string();
            v.branche = c.count("branche") ? c.at("branche") : v.id;
            v.identifiant = c.count("identifiant") ? c.at("identifiant") : v.id;
            v.build = c.count("build") ? std::atol(c.at("build").c_str()) : 0;
            v.commit = c.count("commit") ? c.at("commit") : "";
            v.titre = c.count("titre") ? c.at("titre") : v.id;
            v.date = c.count("date") ? c.at("date") : "";
            v.urlRelease = c.count("release") ? c.at("release") : "";
            v.derniereUtilisation = std::atoll(sbx::sys::lireTexte(d.path() / "derniere-utilisation").c_str());
            v.locale = true;
            versions_[v.id] = v;
        }
    }

    // Une version restée « à l'essai » (lanceur interrompu) est confirmée si
    // elle a écrit son témoin, sinon abandonnée au profit de la version confirmée.
    void resoudreEssai() {
        const auto it = etat_.find("essai");
        if (it == etat_.end() || it->second.empty()) return;
        const std::string id = it->second;
        if (fs::exists(temoin(id))) etat_["confirmee"] = id;
        else message_ = "LA VERSION " + id + " N'A PAS CONFIRME SON DEMARRAGE : RETOUR A " +
                        (confirmee().empty() ? std::string("AUCUNE") : confirmee());
        etat_.erase("essai");
        sauverEtat();
    }

    void marquerUtilisation(const std::string& id) {
        const auto t = std::to_string((long long)std::time(nullptr));
        sbx::sys::ecrireAtomique(dossier(id) / "derniere-utilisation", t);
        if (versions_.count(id)) versions_[id].derniereUtilisation = std::atoll(t.c_str());
    }

    // Garde les N anciennes versions utilisées le plus récemment ; la version
    // confirmée et celle à l'essai ne sont jamais supprimées.
    void evincer() {
        const int garder = std::max(0, std::atoi(etat_["garder"].c_str()));
        std::vector<Version*> anciennes;
        for (auto& [id, v] : versions_)
            if (v.locale && id != confirmee() && id != etat_["essai"]) anciennes.push_back(&v);
        std::sort(anciennes.begin(), anciennes.end(),
                  [](const Version* a, const Version* b) { return a->derniereUtilisation > b->derniereUtilisation; });
        std::error_code e;
        for (std::size_t i = std::size_t(garder); i < anciennes.size(); ++i) {
            fs::remove_all(dossier(anciennes[i]->id), e);
            anciennes[i]->locale = false;
        }
        for (auto it = versions_.begin(); it != versions_.end();)
            it = (!it->second.locale && !it->second.enLigne) ? versions_.erase(it) : std::next(it);
    }

    void chargerListe();
    void telechargerEtLancer(const std::string& id);
    bool essayer(const std::string& id, SDL_Renderer* r);
    void dessiner(SDL_Renderer* r, int w, int h, int sx, int sy, std::vector<std::pair<SDL_Rect, std::string>>& zones,
                  std::map<std::string, Bouton>& boutons);
};

void Lanceur::chargerListe() {
    occupe_ = true;
    if (tache_.joinable()) tache_.join();
    tache_ = std::thread([this] {
        std::vector<unsigned char> d;
        std::string err, resultat;
        std::map<std::string, Version> enLigne;
        std::string lanceur;
        for (int page = 1; page <= 10; ++page) {
            const std::string url = std::string("https://api.github.com/repos/") + SBX_DEPOT + "/releases?per_page=100&page=" + std::to_string(page);
            if (!sbx::sys::telecharger(url, d, err, "application/vnd.github+json")) { resultat = "LISTE DES VERSIONS INDISPONIBLE : " + err; break; }
            sbx::json::Valeur j;
            if (!sbx::json::lire(std::string(d.begin(), d.end()), j) || j.type != sbx::json::Valeur::Liste) { resultat = "REPONSE GITHUB ILLISIBLE"; break; }
            for (const auto& r : j.liste) {
                if (r["draft"].b) continue;
                const std::string tag = r["tag_name"].texte();
                const auto p1 = tag.find('/'), p2 = tag.rfind("/build-");
                if (tag.compare(0, 8, "branche/") || p2 == std::string::npos || p1 == p2) continue;
                Version v;
                v.identifiant = tag.substr(8, p2 - 8);
                v.build = std::atol(tag.c_str() + p2 + 7);
                v.id = v.identifiant + "-" + std::to_string(v.build);
                v.titre = r["name"].texte(tag);
                const auto pt = v.titre.find(" * ");
                v.branche = v.titre.substr(0, v.titre.find(" \xC2\xB7 "));
                (void)pt;
                const auto po = v.titre.rfind('('), pf = v.titre.rfind(')');
                if (po != std::string::npos && pf > po) v.commit = v.titre.substr(po + 1, pf - po - 1);
                v.date = r["published_at"].texte().substr(0, 10);
                v.urlRelease = r["html_url"].texte();
                for (const auto& a : r["assets"].liste) {
                    const auto nom = a["name"].texte();
                    if (nom == ACTIF_APPLICATION) v.urlApplication = a["browser_download_url"].texte();
                    if (nom == "manifeste.json") v.urlManifeste = a["browser_download_url"].texte();
                }
                v.enLigne = !v.urlApplication.empty();
                if (v.enLigne) enLigne[v.id] = v;
            }
            if (j.liste.size() < 100) break;
        }
        // Lanceur plus récent ? Le manifeste de la release la plus récente donne sa version.
        if (resultat.empty()) {
            const Version* recente = nullptr;
            for (const auto& [id, v] : enLigne) if (!recente || v.build > recente->build) recente = &v;
            if (recente && !recente->urlManifeste.empty() && sbx::sys::telecharger(recente->urlManifeste, d, err)) {
                sbx::json::Valeur m;
                if (sbx::json::lire(std::string(d.begin(), d.end()), m) && m["lanceur"].entier() > VERSION_LANCEUR)
                    lanceur = recente->id;
            }
        }
        std::lock_guard<std::mutex> g(verrou_);
        for (auto& [id, v] : versions_) v.enLigne = false;
        for (auto& [id, v] : enLigne) {
            auto& cible = versions_[id];
            const bool loc = cible.locale;
            const long long u = cible.derniereUtilisation;
            cible = v;
            cible.locale = loc;
            cible.derniereUtilisation = u;
        }
        listeChargee_ = resultat.empty();
        lanceurDisponible_ = lanceur;
        resultatTache_ = resultat.empty() ? "LISTE DES VERSIONS A JOUR" : resultat;
        occupe_ = false;
    });
}

void Lanceur::telechargerEtLancer(const std::string& id) {
    occupe_ = true;
    if (tache_.joinable()) tache_.join();
    const Version v = versions_[id];
    tache_ = std::thread([this, v] {
        std::string err, resultat;
        std::vector<unsigned char> app, man;
        if (!sbx::sys::telecharger(v.urlManifeste, man, err)) resultat = "MANIFESTE INDISPONIBLE : " + err;
        else if (!sbx::sys::telecharger(v.urlApplication, app, err)) resultat = "TELECHARGEMENT IMPOSSIBLE : " + err;
        else {
            sbx::json::Valeur m;
            std::string attendu;
            if (sbx::json::lire(std::string(man.begin(), man.end()), m))
                for (const auto& f : m["fichiers"].liste) if (f["nom"].texte() == ACTIF_APPLICATION) attendu = f["sha256"].texte();
            if (attendu.empty() || attendu != sbx::sha256(app)) resultat = "SHA-256 DIFFERENT DU MANIFESTE : FICHIER REFUSE";
            else {
                const fs::path part = racine_ / "versions" / (v.id + ".part");
                std::error_code e;
                fs::remove_all(part, e);
                fs::create_directories(part);
                std::ofstream(part / NOM_APPLICATION, std::ios::binary).write(reinterpret_cast<const char*>(app.data()), std::streamsize(app.size()));
                sbx::sys::rendreExecutable(part / NOM_APPLICATION);
                std::map<std::string, std::string> info{{"branche", v.branche}, {"identifiant", v.identifiant},
                    {"build", std::to_string(v.build)}, {"commit", v.commit}, {"titre", v.titre}, {"date", v.date}, {"release", v.urlRelease}};
                sbx::sys::ecrireAtomique(part / "version.txt", ecrireCles(info));
                fs::remove_all(dossier(v.id), e);
                fs::rename(part, dossier(v.id), e);
                if (e) resultat = "INSTALLATION IMPOSSIBLE : " + e.message();
            }
        }
        // Nouveau lanceur : l'application le mettra en place une fois ce lanceur fermé.
        if (resultat.empty() && !lanceurDisponible_.empty()) {
            const Version& l = versions_[lanceurDisponible_];
            std::vector<unsigned char> d, mm;
            if (sbx::sys::telecharger(l.urlManifeste, mm, err)) {
                sbx::json::Valeur m;
                std::string attendu, url;
                if (sbx::json::lire(std::string(mm.begin(), mm.end()), m))
                    for (const auto& f : m["fichiers"].liste) if (f["nom"].texte() == ACTIF_LANCEUR) attendu = f["sha256"].texte();
                url = l.urlApplication.substr(0, l.urlApplication.rfind('/') + 1) + ACTIF_LANCEUR;
                if (!attendu.empty() && sbx::sys::telecharger(url, d, err) && sbx::sha256(d) == attendu) {
                    fs::path nouveau = sbx::sys::executable();
                    nouveau += ".new";
                    std::ofstream(nouveau, std::ios::binary).write(reinterpret_cast<const char*>(d.data()), std::streamsize(d.size()));
                    sbx::sys::rendreExecutable(nouveau);
                }
            }
        }
        std::lock_guard<std::mutex> g(verrou_);
        if (resultat.empty()) { versions_[v.id].locale = true; resultatTache_ = "LANCER:" + v.id; }
        else resultatTache_ = resultat;
        occupe_ = false;
    });
}

// Lance une version à l'essai et attend son témoin de démarrage.
bool Lanceur::essayer(const std::string& id, SDL_Renderer* r) {
    std::error_code e;
    fs::remove(temoin(id), e);
    etat_["essai"] = id;
    sauverEtat();
    marquerUtilisation(id);
    auto p = sbx::sys::lancer(binaire(id), argumentsApplication(id));
    if (!p.valide()) {
        etat_.erase("essai"); sauverEtat();
        message_ = "IMPOSSIBLE DE LANCER " + id; couleurMessage_ = 0xe58a6f;
        return false;
    }
    const auto debut = SDL_GetTicks();
    while (SDL_GetTicks() - debut < DELAI_TEMOIN_S * 1000u) {
        if (fs::exists(temoin(id))) {
            etat_["confirmee"] = id;
            etat_.erase("essai");
            sauverEtat();
            evincer();
            p.liberer();
            return true;
        }
        int code = 0;
        if (p.termine(code)) break;
        SDL_Event ev;
        while (SDL_PollEvent(&ev)) {}
        encre(r, 0x172322);
        SDL_RenderClear(r);
        texte(r, 24, 24, "DEMARRAGE DE " + id + "...", 0xf2e9ce, 2);
        SDL_RenderPresent(r);
        SDL_Delay(100);
    }
    etat_.erase("essai");
    sauverEtat();
    message_ = "LA VERSION " + id + " N'A PAS DEMARRE : RETOUR A " + (confirmee().empty() ? std::string("AUCUNE") : confirmee());
    couleurMessage_ = 0xe58a6f;
    p.liberer();
    return false;
}

void Lanceur::dessiner(SDL_Renderer* r, int w, int h, int sx, int sy, std::vector<std::pair<SDL_Rect, std::string>>& zones,
                       std::map<std::string, Bouton>& boutons) {
    const int e = w >= 1100 ? 2 : 1;
    const int hl = 7 * e + 8, hb = 14 + 7 * e;
    encre(r, 0x172322);
    SDL_RenderClear(r);
    texte(r, 14, 12, "SANDBOXER : VERSIONS", 0xf2e9ce, 2);
    int x = 14, y = 12 + 7 * 2 + 14;
    auto bouton = [&](const std::string& cle, const std::string& lib, bool actif = true) {
        Bouton& b = boutons[cle];
        b.libelle = lib; b.actif = actif;
        b.r = {x, y, 20 + largeurTexte(lib, e), hb};
        if (x + b.r.w > w - 14 && x > 14) { x = 14; y += hb + 5; b.r.x = x; b.r.y = y; }
        x += b.r.w + 6;
        dessinerBouton(r, b, e);
    };
    const bool choisie = !selection_.empty() && versions_.count(selection_);
    bouton("utiliser", "UTILISER CETTE VERSION", choisie && !occupe_);
    bouton("maj", "RECHERCHER UNE MISE A JOUR", !occupe_);
    bouton("notes", "NOTES DE LA VERSION", choisie && !versions_[selection_].urlRelease.empty());
    bouton("moins", "-", !occupe_);
    bouton("garder", "ANCIENNES VERSIONS GARDEES : " + etat_["garder"], false);
    bouton("plus", "+", !occupe_);
    bouton("quitter", "QUITTER");
    y += hb + 10;
    std::string m = occupe_ ? std::string("TRAVAIL EN COURS...") : message_;
    texte(r, 14, y, m, occupe_ ? 0xe5bc80 : couleurMessage_, e);
    y += hl + 6;

    // Groupes par branche : main, dev, puis les autres par dernière date.
    std::map<std::string, std::vector<const Version*>> groupes;
    for (const auto& [id, v] : versions_) if (v.locale || v.enLigne) groupes[v.identifiant].push_back(&v);
    std::vector<std::string> ordre;
    for (const auto& [b, vs] : groupes) ordre.push_back(b);
    auto rang = [](const std::string& b) { return b == "main" ? 0 : b == "dev" ? 1 : 2; };
    auto plusRecente = [&](const std::string& b) { std::string d; for (auto* v : groupes[b]) d = std::max(d, v->date); return d; };
    std::sort(ordre.begin(), ordre.end(), [&](const std::string& a, const std::string& b) {
        if (rang(a) != rang(b)) return rang(a) < rang(b);
        return plusRecente(a) > plusRecente(b);
    });
    std::string brancheCourante;
    if (versions_.count(confirmee())) brancheCourante = versions_[confirmee()].identifiant;
    zones.clear();
    int ligne = 0;
    const int colonnes = std::max(20, (w - 40) / (6 * e));
    if (ordre.empty()) texte(r, 14, y, listeChargee_ ? "AUCUNE VERSION PUBLIEE" : "AUCUNE VERSION SUR CET APPAREIL", 0xa6b9b3, e);
    for (const auto& b : ordre) {
        auto& vs = groupes[b];
        std::sort(vs.begin(), vs.end(), [](const Version* a, const Version* c) { return a->build > c->build; });
        const bool ouvert = deplies_.count(b) || (deplies_.empty() && b == brancheCourante) || (brancheCourante.empty() && deplies_.empty() && &b == &ordre.front());
        const std::string tete = std::string(ouvert ? "- " : "+ ") + vs.front()->branche + "  (" + std::to_string(vs.size()) +
                                 " VERSION" + (vs.size() > 1 ? "S" : "") + ", DERNIERE " + std::to_string(vs.front()->build) + ")";
        if (ligne++ >= defilement_ && y + hl < h) {
            zones.push_back({{10, y - 2, w - 20, hl}, "#" + b});
            texte(r, 14, y, tete, 0xe5bc80, e);
            y += hl;
        }
        if (!ouvert) continue;
        for (const auto* v : vs) {
            if (ligne++ < defilement_ || y + hl >= h) continue;
            std::string etat = v->id == confirmee() ? "EN COURS" : v->locale ? "SUR L'APPAREIL" : "A TELECHARGER";
            if (v->locale && !v->enLigne && listeChargee_) etat += ", SUPPRIMEE EN LIGNE";
            std::string l = "    " + std::to_string(v->build) + "  " + v->commit + "  " + v->date + "  [" + etat + "]";
            if ((int)l.size() > colonnes) l.resize(std::size_t(colonnes));
            const SDL_Rect zone{10, y - 2, w - 20, hl};
            if (v->id == selection_) { encre(r, 0x2a3a37); SDL_RenderFillRect(r, &zone); }
            else if (dans(zone, sx, sy)) { encre(r, 0x22302e); SDL_RenderFillRect(r, &zone); }
            zones.push_back({zone, v->id});
            texte(r, 14, y, l, v->id == confirmee() ? 0x91cabe : 0xe6eded, e);
            y += hl;
        }
    }
    SDL_RenderPresent(r);
}

int Lanceur::executerSelecteur() {
    SDL_Window* fen = SDL_CreateWindow("Sandboxer - versions", SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED, 1000, 640,
                                       SDL_WINDOW_RESIZABLE | SDL_WINDOW_ALLOW_HIGHDPI);
    if (!fen) return 1;
    SDL_Renderer* r = SDL_CreateRenderer(fen, -1, SDL_RENDERER_ACCELERATED | SDL_RENDERER_PRESENTVSYNC);
    if (!r) r = SDL_CreateRenderer(fen, -1, SDL_RENDERER_SOFTWARE);
    if (!r) return 1;
    selection_ = confirmee();
    chargerListe();  // l'écran des versions vient d'être ouvert
    std::vector<std::pair<SDL_Rect, std::string>> zones;
    std::map<std::string, Bouton> boutons;
    bool continuer = true;
    int code = 0;
    while (continuer) {
        int w, h, fw, fh;
        SDL_GetRendererOutputSize(r, &w, &h);
        SDL_GetWindowSize(fen, &fw, &fh);
        const double ratio = fw > 0 ? double(w) / fw : 1.0;
        {
            std::lock_guard<std::mutex> g(verrou_);
            if (!resultatTache_.empty()) {
                const std::string res = resultatTache_;
                resultatTache_.clear();
                if (res.rfind("LANCER:", 0) == 0) {
                    const std::string id = res.substr(7);
                    message_.clear();
                    if (essayer(id, r)) { continuer = false; break; }
                } else {
                    message_ = res;
                    couleurMessage_ = res == "LISTE DES VERSIONS A JOUR" ? 0x91cabe : 0xe58a6f;
                    // Recherche de mise à jour : proposer la plus récente de la branche courante.
                    if (res == "LISTE DES VERSIONS A JOUR" && versions_.count(confirmee())) {
                        const auto& cour = versions_[confirmee()];
                        const Version* best = nullptr;
                        for (const auto& [id, v] : versions_) if (v.enLigne && v.identifiant == cour.identifiant && (!best || v.build > best->build)) best = &v;
                        if (best && best->build > cour.build) {
                            selection_ = best->id;
                            message_ = cour.branche + " " + std::to_string(best->build) + " DISPONIBLE : CHOISIR \"UTILISER CETTE VERSION\" POUR METTRE A JOUR";
                            couleurMessage_ = 0xe5bc80;
                        } else if (best) message_ = "VOUS UTILISEZ LA DERNIERE VERSION DE " + cour.branche;
                    }
                    if (!lanceurDisponible_.empty()) message_ += "  (NOUVEAU LANCEUR INSTALLE AU PROCHAIN LANCEMENT)";
                }
            }
        }
        int mx, my;
        SDL_GetMouseState(&mx, &my);
        const int sx = int(mx * ratio), sy = int(my * ratio);
        SDL_Event ev;
        while (SDL_PollEvent(&ev)) {
            if (ev.type == SDL_QUIT) continuer = false;
            if (ev.type == SDL_KEYDOWN && (ev.key.keysym.sym == SDLK_ESCAPE || ev.key.keysym.sym == SDLK_AC_BACK)) continuer = false;
            if (ev.type == SDL_MOUSEWHEEL) defilement_ = std::max(0, defilement_ - ev.wheel.y * 3);
            if (ev.type == SDL_MOUSEBUTTONDOWN && ev.button.button == SDL_BUTTON_LEFT) {
                const int x = int(ev.button.x * ratio), y = int(ev.button.y * ratio);
                auto clic = [&](const char* cle) { return boutons.count(cle) && boutons[cle].actif && dans(boutons[cle].r, x, y); };
                if (clic("quitter")) continuer = false;
                else if (clic("maj")) chargerListe();
                else if (clic("notes")) ouvrirLien(versions_[selection_].urlRelease);
                else if (clic("moins") || clic("plus")) {
                    int n = std::atoi(etat_["garder"].c_str()) + (clic("plus") ? 1 : -1);
                    etat_["garder"] = std::to_string(std::clamp(n, 0, 50));
                    sauverEtat();
                    evincer();
                } else if (clic("utiliser")) {
                    const auto& v = versions_[selection_];
                    if (v.locale) { if (essayer(v.id, r)) continuer = false; }
                    else if (v.enLigne) telechargerEtLancer(v.id);
                } else {
                    for (const auto& [zone, id] : zones) {
                        if (!dans(zone, x, y)) continue;
                        if (id[0] == '#') {
                            const std::string b = id.substr(1);
                            if (deplies_.empty()) for (const auto& [i, v] : versions_) if (i == confirmee()) deplies_.insert(v.identifiant);
                            if (deplies_.count(b)) deplies_.erase(b); else deplies_.insert(b);
                        } else selection_ = id;
                    }
                }
            }
        }
        if (!continuer) break;
        dessiner(r, w, h, sx, sy, zones, boutons);
        SDL_Delay(16);
    }
    if (tache_.joinable()) tache_.join();
    SDL_DestroyRenderer(r);
    SDL_DestroyWindow(fen);
    return code;
}

} // namespace

int main(int argc, char** argv) {
    bool choisir = false;
    for (int i = 1; i < argc; ++i) {
        const std::string a = argv[i];
        if (a == "--choisir") choisir = true;
        else if (a == "--version") { std::printf("lanceur %d\n", VERSION_LANCEUR); return 0; }
    }
    Lanceur l;
    if (!choisir && l.lancerParDefaut()) return 0;
    SDL_SetMainReady();
    if (SDL_Init(SDL_INIT_VIDEO) < 0) { std::fprintf(stderr, "SDL2 : %s\n", SDL_GetError()); return 1; }
    const int code = l.executerSelecteur();
    SDL_Quit();
    return code;
}
