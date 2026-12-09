#pragma once
#include <algorithm>
#include <vector>
#include <cstdint>

// Horizons consolidés d'une colonne, en hauteur native. Le sable qui
// arrive par-dessus est meuble. L'érosion enlève les horizons traversés
// avant qu'un dépôt ultérieur ne puisse les recouvrir de nouveau.
class SolCharge {
    struct Couche { int bas, haut, durete; };
    std::vector<Couche> couches_;
    std::uint64_t dernierPas_ = 0;
    bool enContact_ = false;
    int debut_ = 0, fondSemelle_ = 0;
public:
    double chaleur = 0; // chaleur de friction conduite dans le substrat de cette colonne

    void prendreAppui(std::uint64_t pas,int altitude) {
        // Un même pied chargé pendant deux pas consécutifs garde sa position
        // la plus basse. Le bourrelet qui reflue au-dessus de cette semelle
        // ne constitue pas un nouveau déplacement du pied.
        if (!enContact_ || pas-dernierPas_>1 || altitude>debut_) {
            debut_=fondSemelle_=altitude;
            enContact_=true;
        }
        dernierPas_=pas;
    }
    void depot() { enContact_=false; }
    int enfoncement(int avant,int apres) const { return std::max(0,std::min(avant,fondSemelle_)-apres); }
    void abaisser(int altitude) { fondSemelle_=std::min(fondSemelle_,altitude); }
    void eroder(int altitude) {
        for (auto& c:couches_) c.haut=std::min(c.haut,altitude);
        couches_.erase(std::remove_if(couches_.begin(),couches_.end(),[](const Couche& c){return c.haut<=c.bas;}),couches_.end());
    }
    int durete(int altitude) const {
        int d=0;
        for (auto c:couches_) if (c.bas<altitude && altitude<=c.haut) d=std::max(d,c.durete);
        return d;
    }
    void tasser(int surface, int durete) {
        if (surface<=0) return;
        Couche nouvelle{std::max(0,surface-1024),surface,durete};
        for (auto it=couches_.begin();it!=couches_.end();) {
            if (it->durete==durete && it->bas<=nouvelle.haut && it->haut>=nouvelle.bas) {
                nouvelle.bas=std::min(nouvelle.bas,it->bas);
                nouvelle.haut=std::max(nouvelle.haut,it->haut);
                it=couches_.erase(it);
            } else if (it->durete<=durete && it->bas>=nouvelle.bas && it->haut<=nouvelle.haut) {
                it=couches_.erase(it);
            } else ++it;
        }
        couches_.push_back(nouvelle);
    }
};
