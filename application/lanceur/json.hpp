// Lecteur JSON minimal pour la liste des releases GitHub et les manifestes.
#pragma once
#include <cstdlib>
#include <map>
#include <memory>
#include <string>
#include <vector>

namespace sbx::json {

struct Valeur {
    enum Type { Nul, Booleen, Nombre, Texte, Liste, Objet } type = Nul;
    bool b = false;
    double n = 0;
    std::string t;
    std::vector<Valeur> liste;
    std::map<std::string, Valeur> objet;

    const Valeur& operator[](const std::string& cle) const {
        static const Valeur vide;
        auto it = objet.find(cle);
        return it == objet.end() ? vide : it->second;
    }
    std::string texte(const std::string& defaut = "") const { return type == Texte ? t : defaut; }
    long long entier(long long defaut = 0) const { return type == Nombre ? (long long)n : defaut; }
};

class Lecteur {
public:
    explicit Lecteur(const std::string& s) : s_(s) {}
    bool lire(Valeur& v) { espaces(); if (!valeur(v)) return false; espaces(); return i_ == s_.size(); }

private:
    const std::string& s_;
    std::size_t i_ = 0;
    void espaces() { while (i_ < s_.size() && (s_[i_] == ' ' || s_[i_] == '\n' || s_[i_] == '\r' || s_[i_] == '\t')) ++i_; }
    bool mot(const char* m) { std::size_t n = std::char_traits<char>::length(m); if (s_.compare(i_, n, m)) return false; i_ += n; return true; }
    static void utf8(std::string& o, unsigned cp) {
        if (cp < 0x80) o += char(cp);
        else if (cp < 0x800) { o += char(0xC0 | (cp >> 6)); o += char(0x80 | (cp & 63)); }
        else if (cp < 0x10000) { o += char(0xE0 | (cp >> 12)); o += char(0x80 | ((cp >> 6) & 63)); o += char(0x80 | (cp & 63)); }
        else { o += char(0xF0 | (cp >> 18)); o += char(0x80 | ((cp >> 12) & 63)); o += char(0x80 | ((cp >> 6) & 63)); o += char(0x80 | (cp & 63)); }
    }
    bool chaine(std::string& o) {
        if (s_[i_] != '"') return false;
        ++i_;
        while (i_ < s_.size() && s_[i_] != '"') {
            char c = s_[i_++];
            if (c != '\\') { o += c; continue; }
            if (i_ >= s_.size()) return false;
            char e = s_[i_++];
            switch (e) {
            case 'n': o += '\n'; break; case 't': o += '\t'; break; case 'r': o += '\r'; break;
            case 'b': o += '\b'; break; case 'f': o += '\f'; break;
            case 'u': {
                if (i_ + 4 > s_.size()) return false;
                unsigned cp = unsigned(std::strtoul(s_.substr(i_, 4).c_str(), nullptr, 16));
                i_ += 4;
                if (cp >= 0xD800 && cp < 0xDC00 && i_ + 6 <= s_.size() && s_[i_] == '\\' && s_[i_ + 1] == 'u') {
                    unsigned bas = unsigned(std::strtoul(s_.substr(i_ + 2, 4).c_str(), nullptr, 16));
                    i_ += 6;
                    cp = 0x10000 + ((cp - 0xD800) << 10) + (bas - 0xDC00);
                }
                utf8(o, cp);
                break;
            }
            default: o += e;
            }
        }
        if (i_ >= s_.size()) return false;
        ++i_;
        return true;
    }
    bool valeur(Valeur& v) {
        if (i_ >= s_.size()) return false;
        char c = s_[i_];
        if (c == '{') {
            v.type = Valeur::Objet; ++i_; espaces();
            if (s_[i_] == '}') { ++i_; return true; }
            for (;;) {
                espaces();
                std::string cle;
                if (!chaine(cle)) return false;
                espaces();
                if (s_[i_++] != ':') return false;
                espaces();
                if (!valeur(v.objet[cle])) return false;
                espaces();
                if (s_[i_] == ',') { ++i_; continue; }
                if (s_[i_] == '}') { ++i_; return true; }
                return false;
            }
        }
        if (c == '[') {
            v.type = Valeur::Liste; ++i_; espaces();
            if (s_[i_] == ']') { ++i_; return true; }
            for (;;) {
                espaces();
                v.liste.emplace_back();
                if (!valeur(v.liste.back())) return false;
                espaces();
                if (s_[i_] == ',') { ++i_; continue; }
                if (s_[i_] == ']') { ++i_; return true; }
                return false;
            }
        }
        if (c == '"') { v.type = Valeur::Texte; return chaine(v.t); }
        if (mot("true")) { v.type = Valeur::Booleen; v.b = true; return true; }
        if (mot("false")) { v.type = Valeur::Booleen; return true; }
        if (mot("null")) return true;
        char* fin = nullptr;
        v.n = std::strtod(s_.c_str() + i_, &fin);
        if (fin == s_.c_str() + i_) return false;
        v.type = Valeur::Nombre;
        i_ = std::size_t(fin - s_.c_str());
        return true;
    }
};

inline bool lire(const std::string& s, Valeur& v) { return Lecteur(s).lire(v); }

} // namespace sbx::json
