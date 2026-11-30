package fr.sandboxer.claude;

import java.nio.ByteBuffer;

/** Appels vers les moteurs C (jni/). Toujours depuis le fil de rendu. */
final class Natif {
    static { System.loadLibrary("sandboxer"); }

    static native void fils(int n);
    static native boolean creer(int moteur, int largeur, int hauteur, int scene);
    static native void avancer(int pas);
    static native void peindre(int x, int y, int rayon, int materiau);
    static native void dessiner(ByteBuffer pixelsRgba);
    static native String mesurer(int fils);
    static native boolean openmp();

    private Natif() {}
}
