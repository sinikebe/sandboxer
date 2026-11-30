#include "banc.hpp"
#include "version.h"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <numeric>

namespace sbx {
namespace {
double maintenant() {
    using namespace std::chrono;
    return duration<double>(steady_clock::now().time_since_epoch()).count();
}
const SbxMoteur* trouverMoteur(const std::string& id) {
    for (int i = 0; i < sbx_nb_moteurs; ++i) if (id == sbx_moteurs[i]->id) return sbx_moteurs[i];
    return nullptr;
}
}

InfoVersion infoVersion() { return {SBX_BUILD, SBX_BRANCHE, SBX_COMMIT, SBX_PLATEFORME}; }

Banc::Banc(ProtocoleBanc protocole) : p_(std::move(protocole)) {
    std::vector<const SbxMoteur*> moteurs;
    if (p_.moteurs.empty()) for (int i = 0; i < sbx_nb_moteurs; ++i) moteurs.push_back(sbx_moteurs[i]);
    else for (const auto& id : p_.moteurs) {
        if (auto* m = trouverMoteur(id)) moteurs.push_back(m);
        else resultats_.push_back({id, "", "MOTEUR INCONNU"});
    }
    for (auto* m : moteurs)
        for (const auto& id : p_.scenes) {
            if (auto* s = trouverScene(id)) taches_.push_back({m, s});
            else resultats_.push_back({m->id, id, "SCENE INCONNUE"});
        }
}

Banc::~Banc() { if (monde_) taches_[courante_].moteur->detruire(monde_); }

bool Banc::fini() const { return courante_ >= taches_.size(); }

double Banc::progression() const {
    if (taches_.empty()) return 1;
    const double total = p_.echauffement + p_.mesures;
    return (courante_ + (fini() ? 0 : pas_ / total)) / taches_.size();
}

std::string Banc::etape() const {
    if (fini()) return "TERMINE";
    return std::string(taches_[courante_].moteur->nom) + " / " + taches_[courante_].scene->bouton;
}

void Banc::demarrer() {
    const auto& t = taches_[courante_];
    const Scene scene = construireScene(*t.scene, p_.largeur, p_.hauteur, p_.graine);
    const SbxScene contrat = scene.contrat();
    monde_ = t.moteur->creer(&contrat);
    pas_ = 0;
    temps_.clear();
    temps_.reserve(std::size_t(p_.mesures));
    if (!monde_) {
        resultats_.push_back({t.moteur->id, t.scene->id, "CREATION IMPOSSIBLE"});
        ++courante_;
    }
}

void Banc::terminer() {
    const auto& t = taches_[courante_];
    ResultatBanc r{t.moteur->id, t.scene->id, ""};
    std::vector<std::uint8_t> m(std::size_t(p_.largeur) * p_.hauteur);
    t.moteur->materiaux(monde_, m.data());
    r.empreinte = empreinte(m.data(), m.size());
    t.moteur->detruire(monde_);
    monde_ = nullptr;
    if (!temps_.empty()) {
        std::vector<double> tri = temps_;
        std::sort(tri.begin(), tri.end());
        r.mediane = tri[tri.size() / 2] * 1000;
        r.p95 = tri[std::min(tri.size() - 1, std::size_t(tri.size() * 0.95))] * 1000;
        r.moyenne = std::accumulate(tri.begin(), tri.end(), 0.0) / tri.size() * 1000;
        r.ok = true;
    }
    const Scene scene = construireScene(*t.scene, p_.largeur, p_.hauteur, p_.graine);
    r.remarque = decrireIncompatibilites(*t.moteur, incompatibilites(scene, *t.moteur));
    resultats_.push_back(r);
    ++courante_;
}

bool Banc::travailler(double budget) {
    const double fin = maintenant() + budget;
    while (!fini()) {
        if (!monde_) { demarrer(); if (!monde_) continue; }
        const auto& t = taches_[courante_];
        while (pas_ < p_.echauffement + p_.mesures) {
            const double a = maintenant();
            t.moteur->avancer(monde_, 1);
            const double b = maintenant();
            if (pas_ >= p_.echauffement) temps_.push_back(b - a);
            ++pas_;
            if (b >= fin) return false;
        }
        terminer();
        if (maintenant() >= fin) return fini();
    }
    return true;
}

std::string Banc::rapport() const {
    const auto v = infoVersion();
    char ligne[512];
    std::string t;
    std::snprintf(ligne, sizeof ligne,
                  "Banc Sandboxer\nVersion : %s · %s (%s)\nPlateforme : %s\nFils : %d\n"
                  "Protocole : %d x %d, graine %u, %d pas d'échauffement, %d pas mesurés hors rendu\n\n",
                  v.branche.c_str(), v.build.c_str(), v.commit.c_str(), v.plateforme.c_str(), sbx_fils(),
                  p_.largeur, p_.hauteur, unsigned(p_.graine), p_.echauffement, p_.mesures);
    t += ligne;
    t += "moteur\tscène\tmédiane ms\tp95 ms\tmoyenne ms\tempreinte\tremarque\n";
    for (const auto& r : resultats_) {
        if (r.ok)
            std::snprintf(ligne, sizeof ligne, "%s\t%s\t%.3f\t%.3f\t%.3f\t%08x\t%s\n", r.moteur.c_str(), r.scene.c_str(),
                          r.mediane, r.p95, r.moyenne, unsigned(r.empreinte), r.remarque.c_str());
        else
            std::snprintf(ligne, sizeof ligne, "%s\t%s\t-\t-\t-\t-\t%s\n", r.moteur.c_str(), r.scene.c_str(), r.remarque.c_str());
        t += ligne;
    }
    return t;
}

} // namespace sbx
