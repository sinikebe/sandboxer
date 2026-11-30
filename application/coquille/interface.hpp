// Éléments d'interface communs à la coquille et au lanceur : police bitmap
// 5 × 7, texte, boutons, liens.
#pragma once
#define SDL_MAIN_HANDLED
#include <SDL.h>

#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

namespace sbx::ui {

inline std::uint32_t rgb(int r, int g, int b) {
    return 0xff000000u | (std::uint32_t(r) << 16) | (std::uint32_t(g) << 8) | std::uint32_t(b);
}

inline void encre(SDL_Renderer* r, std::uint32_t c) {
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

inline const std::uint8_t* glyphe(char c) {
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

inline int largeurTexte(const std::string& t, int echelle) { return int(t.size()) * 6 * echelle; }

// La police n'a pas d'accents : les lettres accentuées perdent leur accent.
inline std::string ascii(const std::string& t) {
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
inline std::vector<std::string> couper(const std::string& t, int colonnes) {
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


inline void ouvrirLien(const std::string& url) {
#if SDL_VERSION_ATLEAST(2, 0, 14)
    SDL_OpenURL(url.c_str());
#else
    std::printf("%s\n", url.c_str());
#endif
}

inline void texte(SDL_Renderer* r, int x, int y, const std::string& t, std::uint32_t couleur, int echelle = 1) {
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

inline bool dans(SDL_Rect r, int x, int y) { return x >= r.x && y >= r.y && x < r.x + r.w && y < r.y + r.h; }

struct Bouton {
    SDL_Rect r{};
    std::string libelle;
    bool choisi = false, actif = true;
};

inline void dessinerBouton(SDL_Renderer* r, const Bouton& b, int echelle, std::uint32_t accent = 0x8ea89d) {
    encre(r, b.choisi ? 0x344644 : 0x24312f);
    SDL_RenderFillRect(r, &b.r);
    if (b.choisi) { encre(r, accent); SDL_RenderDrawRect(r, &b.r); }
    texte(r, b.r.x + 10, b.r.y + (b.r.h - 7 * echelle) / 2, b.libelle, b.actif ? 0xe6eded : 0x5d6e6a, echelle);
}


} // namespace sbx::ui
