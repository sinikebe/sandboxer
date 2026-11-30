/* Passerelle JNI : classe fr.sandboxer.claude.Natif. Tous les appels viennent
 * du fil de rendu de l'appli, jamais en parallèle. */
#include <jni.h>
#include "moteurs.h"
#ifdef _OPENMP
#include <omp.h>
#endif

int mesurer(char *sortie, int taille, int fils);

static int moteur = -1;
static int (*const CREER[NB_MOTEURS])(int, int, int) = { margolus_creer, pression_creer, lbm_creer };
static void (*const DETRUIRE[NB_MOTEURS])(void) = { margolus_detruire, pression_detruire, lbm_detruire };
static void (*const AVANCER[NB_MOTEURS])(int) = { margolus_avancer, pression_avancer, lbm_avancer };
static void (*const PEINDRE[NB_MOTEURS])(int, int, int, int) = { margolus_peindre, pression_peindre, lbm_peindre };
static void (*const COUL[NB_MOTEURS])(uint32_t *) = { margolus_couleurs, pression_couleurs, lbm_couleurs };

#define F(nom) Java_fr_sandboxer_claude_Natif_##nom

JNIEXPORT void JNICALL F(fils)(JNIEnv *env, jclass c, jint n) {
    pool_fixer(n);
#ifdef _OPENMP
    omp_set_num_threads(n);
#endif
}

JNIEXPORT jboolean JNICALL F(creer)(JNIEnv *env, jclass c, jint m, jint w, jint h, jint scene) {
    if (moteur >= 0) DETRUIRE[moteur]();
    moteur = -1;
    if (m < 0 || m >= NB_MOTEURS) return JNI_FALSE;
    if (!CREER[m](w, h, scene)) return JNI_FALSE;
    moteur = m;
    return JNI_TRUE;
}

JNIEXPORT void JNICALL F(avancer)(JNIEnv *env, jclass c, jint n) {
    if (moteur >= 0) AVANCER[moteur](n);
}

JNIEXPORT void JNICALL F(peindre)(JNIEnv *env, jclass c, jint x, jint y, jint r, jint mat) {
    if (moteur >= 0) PEINDRE[moteur](x, y, r, mat);
}

JNIEXPORT void JNICALL F(dessiner)(JNIEnv *env, jclass c, jobject tampon) {
    uint32_t *px = (uint32_t *)(*env)->GetDirectBufferAddress(env, tampon);
    if (moteur >= 0 && px) COUL[moteur](px);
}

/* Détruit le moteur courant : l'appli le recrée ensuite. */
JNIEXPORT jstring JNICALL F(mesurer)(JNIEnv *env, jclass c, jint fils) {
    if (moteur >= 0) DETRUIRE[moteur]();
    moteur = -1;
    char texte[1024];
    mesurer(texte, sizeof texte, fils);
    return (*env)->NewStringUTF(env, texte);
}

JNIEXPORT jboolean JNICALL F(openmp)(JNIEnv *env, jclass c) {
#ifdef _OPENMP
    return JNI_TRUE;
#else
    return JNI_FALSE;
#endif
}
