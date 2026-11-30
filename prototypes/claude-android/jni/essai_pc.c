/* Essai sur PC (Linux, gcc) des moteurs Android, sans JNI ni Android :
 *   gcc -O2 -std=c11 -o essai_pc essai_pc.c margolus.c pression.c lbm.c pool.c mesure.c -lm -lpthread && ./essai_pc */
#include <stdio.h>
#include <stdlib.h>
#include "moteurs.h"
int mesurer(char *sortie, int taille, int fils);

int main(void) {
    char t[1024];
    mesurer(t, sizeof t, 4);
    puts(t);
    /* le pinceau et le rendu de chaque moteur */
    static uint32_t px[320 * 180];
    for (int m = 0; m < 3; m++) {
        int (*c[3])(int, int, int) = { margolus_creer, pression_creer, lbm_creer };
        void (*a[3])(int) = { margolus_avancer, pression_avancer, lbm_avancer };
        void (*p[3])(int, int, int, int) = { margolus_peindre, pression_peindre, lbm_peindre };
        void (*k[3])(uint32_t *) = { margolus_couleurs, pression_couleurs, lbm_couleurs };
        void (*d[3])(void) = { margolus_detruire, pression_detruire, lbm_detruire };
        for (int s = 0; s < 3; s++) {
            if (!c[m](320, 180, s)) { printf("moteur %d scène %d : échec\n", m, s); return 1; }
            long long m0 = m == 2 ? lbm_masse_eau() : 0;
            a[m](200); p[m](160, 20, 6, 2); a[m](800); k[m](px);
            long sable = 0, eau = 0;
            for (int i = 0; i < 320 * 180; i++) { sable += px[i] == COULEURS[2]; eau += px[i] == COULEURS[1]; }
            printf("moteur %d scène %d : %ld px sable, %ld px eau%s\n", m, s, sable, eau,
                   m == 2 ? (lbm_masse_eau() == m0 ? ", masse d'eau exacte" : ", MASSE CHANGÉE") : "");
            d[m]();
        }
    }
    return 0;
}
