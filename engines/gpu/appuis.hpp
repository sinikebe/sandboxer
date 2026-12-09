// Les appuis sont des interventions locales de l'hôte comme ses corps.
// Ils modifient les vrais solides ; une couche libre ou une paroi ne porte
// pas le pied. La chaleur de frottement est déposée dans le bain du terrain.
#pragma once
#include "noyau.hpp"
#include <cmath>
#include <vector>

namespace sbx::noyau {
inline bool appuiValide(const SbxAppuiSable& a, int w, int h) {
    return a.x0 >= 0 && a.x0 < a.x1 && a.x1 <= w && a.y >= 0 && a.y < h &&
           std::isfinite(a.pression) && a.pression > 0 && a.sens >= -1 && a.sens <= 1;
}

// Host contacts modify only the bearing cells and the connected berm.
struct ZoneAppui {
    int w, x0, x1 = 0, y0, y1 = 0;
    ZoneAppui(int largeur, int hauteur) : w(largeur), x0(largeur), y0(hauteur) {}
    void toucher(int i) {
        const int x = i % w, y = i / w;
        x0 = std::min(x0, x); x1 = std::max(x1, x + 1);
        y0 = std::min(y0, y); y1 = std::max(y1, y + 1);
    }
    bool vide() const { return x0 >= x1; }

    template<class T>
    void envoyer(const gpu::Cible& cible, const std::vector<T>& donnees) const {
        glBindTexture(GL_TEXTURE_2D, cible.texture);
        const int largeur = x1-x0, hauteur = y1-y0;
        if constexpr (sizeof(T) == sizeof(ivec4)) {
            if (cible.format == gpu::ENTIERS4_COURTS) {
                std::vector<std::int16_t> court(std::size_t(largeur)*hauteur*4);
                std::size_t k = 0;
                for (int y=y0; y<y1; ++y) for (int x=x0; x<x1; ++x) {
                    const auto v = donnees[std::size_t(y)*w+x];
                    for (int c : {v.x, v.y, v.z, v.w}) court[k++] = std::int16_t(c);
                }
                glTexSubImage2D(GL_TEXTURE_2D,0,x0,y0,largeur,hauteur,GL_RGBA_INTEGER,GL_SHORT,court.data());
                return;
            }
        }
        constexpr GLenum longueurLigne = 0x0cf2; // GL_UNPACK_ROW_LENGTH, ES 3 / GL 3
        glPixelStorei(longueurLigne,w);
        const GLenum format = sizeof(T) == sizeof(int) ? GL_RED_INTEGER : GL_RGBA_INTEGER;
        glTexSubImage2D(GL_TEXTURE_2D,0,x0,y0,largeur,hauteur,format,GL_INT,donnees.data()+std::size_t(y0)*w+x0);
        glPixelStorei(longueurLigne,0);
    }
};

// Each heated skeleton has one thermal stock. The solver transports its
// integer identifier with the grain; GPU passes only need to copy one R32I
// texture. Zero denotes a grain at the common reference temperature.
class ChaleurAppuis {
public:
    Champ1 grains;

    void creer(const SbxScene& s, int masseSeche) {
        grains.creer(s.largeur, s.hauteur);
        capacite_ = 256. * masseSeche;
        stocks_.reserve(grains.lu.size() + 1);
        stocks_.push_back(0.);
        bool premiere = true;
        for (std::size_t i = 0; s.temperature && i < grains.lu.size(); ++i) {
            if (s.materiaux[i] != SBX_SABLE) continue;
            const int t = s.temperature[i];
            if (premiere) { reference_ = t; premiere = false; }
            if (t != reference_) deposer(int(i), (t - reference_) * capacite_);
        }
    }

    bool active() const { return !grains.lu.empty(); }
    bool aTransporter() const { return stocks_.size() > 1; }

    double deposer(int i, double chaleur) {
        int& id = grains.lu[std::size_t(i)];
        if (!id) {
            id = int(stocks_.size());
            editee_ = true;
            stocks_.push_back(0.);
        }
        const double avant = stocks_[id];
        stocks_[id] += chaleur;
        return stocks_[id] - avant;
    }

    int16_t temperature(int i) const {
        const double t = reference_ + stocks_[grains.lu[std::size_t(i)]] / capacite_;
        return int16_t(std::clamp(t, -32768., 32767.));
    }

    void echanger(int i, int j) {
        if (aTransporter() && grains.lu[std::size_t(i)] != grains.lu[std::size_t(j)]) {
            std::swap(grains.lu[std::size_t(i)], grains.lu[std::size_t(j)]);
            editee_ = true;
        }
    }

    void renvoyer(const ZoneAppui* zone = nullptr) {
        if (!editee_) return;
        if (zone) zone->envoyer(grains.cibles[grains.courante], grains.lu);
        else grains.versGpu();
        editee_ = false;
    }

    template<class Origine>
    void permuterBloc(int x, int y, Origine origine) {
        const int i = y * grains.w + x, w = grains.w;
        int* b = grains.lu.data() + i;
        if (!(b[0] | b[1] | b[w] | b[w+1])) return;
        const int avant[]{b[0], b[1], b[w], b[w+1]};
        for (int k = 0; k < 4; ++k) {
            const ivec2 de = origine(ivec2(x + (k & 1), y + (k >> 1)));
            b[(k & 1) + (k >> 1) * w] = avant[de.x - x + 2 * (de.y - y)];
        }
    }

    void permuterGpu(GLuint prog, int unite) {
        gpu::lier(prog, "IdentifiantsThermiques", unite, grains.texture());
        gpu::dessiner(grains.cibles[1 - grains.courante]);
        grains.echanger(true);
        cpuAJour_ = false;
    }

    // A single readback per changed GPU state is shared by inspection and
    // all loads. ES 3 guarantees integer RGBA reads from a signed target.
    void versCpu() {
        if (cpuAJour_) return;
        gpu::Session session;
        glBindFramebuffer(GL_FRAMEBUFFER, grains.cibles[grains.courante].cadre);
        const int lignes = std::min(grains.h, 32);
        std::vector<ivec4> pixels(std::size_t(grains.w) * lignes);
        for (int y = 0; y < grains.h; y += lignes) {
            const int n = std::min(lignes, grains.h - y);
            glReadPixels(0, y, grains.w, n, GL_RGBA_INTEGER, GL_INT, pixels.data());
            for (int i = 0; i < n * grains.w; ++i)
                grains.lu[std::size_t(y) * grains.w + i] = pixels[std::size_t(i)].x;
        }
        cpuAJour_ = true;
    }

private:
    std::vector<double> stocks_;
    double capacite_ = 1.;
    int reference_ = 0;
    bool cpuAJour_ = true, editee_ = false;
};

inline constexpr const char* TRANSPORT_CHALEUR_APPUIS =
    "uniform isampler2D IdentifiantsThermiques;"
    "ivec4 passeChaleurAppuis(ivec2 p) { return texelFetch(IdentifiantsThermiques, origineSable(p), 0); }";

// La maille transporte son grain et son eau liée. Le liquide libre garde
// sa position et sa vitesse pendant le contact quasi-statique du pied.
template<class Liee, class Tassement, class Tasser, class Permuter, class Corps>
int appuisLateraux(std::vector<ivec4>& m, int w, int h, int masseSeche, int capacite,
                   const SbxAppuiSable* appuis, int n, SbxEnergieAppui& energie,
                   Liee liee, Tassement tassement, Tasser tasser, Permuter permuter, Corps corps, ChaleurAppuis& chaleur, ZoneAppui& zone) {
    int acceptes = 0;
    for (int i = 0; i < n; ++i) {
        const auto& a = appuis[i];
        if (!appuiValide(a,w,h)) continue;
        bool porte = false;
        for (int x = a.x0; x < a.x1; ++x) {
            const int ici = a.y*w+x;
            if (m[ici].x != SBX_SABLE) continue;
            if (a.y > 0 && m[ici-w].x != 0 && !corps(ici-w)) continue;
            int fond = a.y+1;
            while (fond < h && m[fond*w+x].x == SBX_SABLE) ++fond;
            if (fond < h && m[fond*w+x].x != SBX_ROCHE && !corps(fond*w+x)) continue;
            porte = true;
            const int appui = a.y+1 < fond ? ici+w : ici;
            const int compacte = std::max(tassement(m[appui]),tassement(m[ici]));
            if (compacte >= 5) continue;
            // Une ligne de tassement abaisse la semelle d'un pixel sous une
            // force exprimée en poids d'une colonne sèche haute de h pixels.
            const double poids = double(masseSeche)*256;
            const double travail = double(a.pression)*h*poids;
            const int preference = a.sens ? a.sens : x-a.x0 < a.x1-1-x ? -1 : 1;
            for (int d : {preference,-preference}) {
                int bout = ici, vide = -1;
                // Un chemin continu de grains pousse le bourrelet au bord de
                // la semelle. Il ne franchit ni la roche ni un autre corps.
                for (int dx=1; dx<=12; ++dx) {
                    const int nx=x+d*dx;
                    if (nx<0 || nx>=w) break;
                    const int k=ici+d*dx, type=m[k].x;
                    const bool dehors=nx<a.x0 || nx>=a.x1;
                    if (type==0) {
                        if (dehors && (a.y+1==h || m[k+w].x!=0)) { bout=k-d; vide=k; }
                        break;
                    }
                    if (type!=SBX_SABLE) break;
                    if (!dehors) continue;
                    for (int hauteur=1; hauteur<=4 && hauteur<=a.y; ++hauteur) {
                        const int dessus=k-hauteur*w;
                        if (m[dessus].x==0) { bout=k; vide=dessus; break; }
                        if (m[dessus].x!=SBX_SABLE) break;
                    }
                    if (vide>=0) break;
                }
                if (vide<0) continue;
                double potentiel = 0;
                for (int k=vide; k<bout && k%w==bout%w; k+=w)
                    potentiel+=256.*(masseSeche+liee(m[k+w]));
                const int distance=std::abs(bout-ici);
                const double resistance=poids*(.2+.12*compacte+.06*distance+.4*liee(m[ici])/capacite);
                if (travail<potentiel+resistance) continue;
                tasser(m[appui],compacte+1);
                zone.toucher(appui); zone.toucher(vide); zone.toucher(ici);
                energie.thermal += chaleur.deposer(appui, travail-potentiel);
                int k=vide;
                while (k/w < a.y) { permuter(m[k],m[k+w]); chaleur.echanger(k,k+w); k+=w; }
                while (k!=ici) { permuter(m[k],m[k-d]); chaleur.echanger(k,k-d); k-=d; }
                energie.potential+=potentiel;
                energie.external_work+=travail;
                break;
            }
        }
        acceptes+=porte;
    }
    return acceptes;
}
}
