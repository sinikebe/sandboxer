#include "configuration.hpp"

#include <cstring>

namespace sbx {
namespace {

// Le moteur principal (issue #69) vient en premier : c'est celui que la coquille ouvre.
// Suit l'ordre des rapports d'avant la fusion des moteurs, pour les comparer ligne à ligne.
const char* const ordreHistorique[] = {"principal", "cpp-pixels", "cpp-margolus-etat", "cpp-vases", "cpp-flux-tuile",
                                       "claude-margolus", "claude-pression", "claude-lbm"};

std::vector<std::string> decouper(const std::string& t, char separateur) {
    std::vector<std::string> r;
    std::string x;
    for (char c : t) { if (c == separateur) { r.push_back(x); x.clear(); } else x += c; }
    r.push_back(x);
    return r;
}

} // namespace

int Configuration::prereglage() const {
    for (int p = 0; p < moteur->nb_prereglages; ++p) {
        bool egal = true;
        for (int i = 0; i < moteur->nb_reglages; ++i) egal &= moteur->prereglages[p].valeurs[i] == valeurs[std::size_t(i)];
        if (egal) return p;
    }
    return -1;
}

std::string Configuration::id() const {
    const int p = prereglage();
    if (p >= 0) return moteur->prereglages[p].id;
    std::string t = moteur->id;
    for (int i = 0; i < moteur->nb_reglages; ++i) {
        const SbxReglage& r = moteur->reglages[i];
        t += i ? '+' : ':';
        t += std::string(r.id) + "=" + r.valeurs[valeurs[std::size_t(i)]];
    }
    return t;
}

std::string Configuration::reglages() const {
    std::string t = moteur->id;
    for (int i = 0; i < moteur->nb_reglages; ++i) {
        const SbxReglage& r = moteur->reglages[i];
        t += std::string(" ") + r.id + "=" + r.valeurs[valeurs[std::size_t(i)]];
    }
    return t;
}

std::string Configuration::nom() const {
    const int p = prereglage();
    if (p >= 0) return moteur->prereglages[p].nom;
    std::string t = moteur->nom;
    for (int i = 0; i < moteur->nb_reglages; ++i) {
        const SbxReglage& r = moteur->reglages[i];
        t += std::string(i ? ", " : " (") + r.nom + " " + r.libelles[valeurs[std::size_t(i)]];
    }
    return moteur->nb_reglages ? t + ")" : t;
}

Configuration configurationDuPrereglage(const SbxMoteur& moteur, int prereglage) {
    Configuration c;
    c.moteur = &moteur;
    for (int i = 0; i < moteur.nb_reglages; ++i) c.valeurs.push_back(moteur.prereglages[prereglage].valeurs[i]);
    return c;
}

bool lireConfiguration(const std::string& texte, Configuration& sortie, std::string* erreur) {
    auto echec = [&](const std::string& e) { if (erreur) *erreur = e; return false; };
    for (int k = 0; k < sbx_nb_moteurs; ++k)
        for (int p = 0; p < sbx_moteurs[k]->nb_prereglages; ++p)
            if (texte == sbx_moteurs[k]->prereglages[p].id) { sortie = configurationDuPrereglage(*sbx_moteurs[k], p); return true; }
    const auto deux = texte.find(':');
    const std::string idMoteur = texte.substr(0, deux);
    const SbxMoteur* m = nullptr;
    for (int k = 0; k < sbx_nb_moteurs; ++k) if (idMoteur == sbx_moteurs[k]->id) m = sbx_moteurs[k];
    if (!m) return echec("moteur ou préréglage inconnu : " + idMoteur);
    Configuration c = configurationDuPrereglage(*m, 0);
    if (deux != std::string::npos)
        for (const auto& paire : decouper(texte.substr(deux + 1), '+')) {
            const auto egal = paire.find('=');
            if (egal == std::string::npos) return echec("réglage sans valeur : " + paire);
            const std::string nom = paire.substr(0, egal), valeur = paire.substr(egal + 1);
            int reglage = -1, indice = -1;
            for (int i = 0; i < m->nb_reglages; ++i) if (nom == m->reglages[i].id) reglage = i;
            if (reglage < 0) return echec("réglage inconnu pour " + idMoteur + " : " + nom);
            for (int v = 0; v < m->reglages[reglage].nb_valeurs; ++v) if (valeur == m->reglages[reglage].valeurs[v]) indice = v;
            if (indice < 0) return echec("valeur inconnue pour " + nom + " : " + valeur);
            c.valeurs[std::size_t(reglage)] = indice;
        }
    sortie = c;
    return true;
}

std::vector<Configuration> prereglages() {
    std::vector<Configuration> r;
    Configuration c;
    for (const char* id : ordreHistorique) if (lireConfiguration(id, c)) r.push_back(c);
    for (int k = 0; k < sbx_nb_moteurs; ++k)
        for (int p = 0; p < sbx_moteurs[k]->nb_prereglages; ++p) {
            c = configurationDuPrereglage(*sbx_moteurs[k], p);
            bool present = false;
            for (const auto& x : r) present |= x == c;
            if (!present) r.push_back(c);
        }
    return r;
}

std::vector<Configuration> matrice() { return matrice(sbx_nb_moteurs); }

std::vector<Configuration> matriceBanc() { return matrice(sbx_nb_moteurs > 0 ? 1 : 0); }

std::vector<Configuration> matrice(int moteurs) {
    std::vector<Configuration> r;
    for (int k = 0; k < moteurs; ++k) {
        const SbxMoteur& m = *sbx_moteurs[k];
        Configuration c;
        c.moteur = &m;
        c.valeurs.assign(std::size_t(m.nb_reglages), 0);
        for (;;) {
            r.push_back(c);
            int i = m.nb_reglages - 1;
            while (i >= 0 && ++c.valeurs[std::size_t(i)] == m.reglages[i].nb_valeurs) c.valeurs[std::size_t(i--)] = 0;
            if (i < 0) break;
        }
    }
    return r;
}

} // namespace sbx
