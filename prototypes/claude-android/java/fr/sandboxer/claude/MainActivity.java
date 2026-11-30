package fr.sandboxer.claude;

import android.app.Activity;
import android.graphics.Bitmap;
import android.graphics.Canvas;
import android.graphics.Color;
import android.graphics.Paint;
import android.graphics.Rect;
import android.os.Bundle;
import android.view.MotionEvent;
import android.view.SurfaceHolder;
import android.view.SurfaceView;
import android.view.View;
import android.view.ViewGroup;
import android.view.WindowManager;
import android.widget.Button;
import android.widget.FrameLayout;
import android.widget.LinearLayout;
import android.widget.TextView;

import java.nio.ByteBuffer;
import java.nio.ByteOrder;
import java.util.ArrayList;

/**
 * Prototype Claude, version Android : les trois moteurs C du PC, au choix.
 * Un fil de rendu possède la simulation ; l'interface ne fait que poser des
 * demandes (champs volatils et file de coups de pinceau).
 */
public final class MainActivity extends Activity implements SurfaceHolder.Callback, Runnable {
    static final String[] MOTEURS = {"Margolus", "Pression", "LBM"};
    static final String[] SCENES = {"besoin", "active", "barrage"};
    static final String[] MATERIAUX = {"air", "eau", "sable", "roche"};
    /** Taille d'un pixel de simulation en pixels d'écran, par moteur (le LBM coûte ~90 octets par cellule). */
    static final int[] ECHELLE = {2, 2, 4};

    private SurfaceView vue;
    private TextView texte;
    private Button bMoteur, bScene, bMateriau, bPas, bFils, bPause;
    private Thread fil;
    private volatile boolean actif;

    // demandes de l'interface, lues par le fil de rendu
    private volatile int moteur = 0, scene = 0, materiau = 2, pasParImage = 4, fils;
    private volatile boolean pause, recreer = true, mesure;
    private final ArrayList<int[]> coups = new ArrayList<>();
    private volatile String resultatMesure = "";

    // état du fil de rendu
    private int largeur, hauteur, ecranL, ecranH;
    private Bitmap image;
    private ByteBuffer pixels;
    private double msParPas;

    @Override
    protected void onCreate(Bundle b) {
        super.onCreate(b);
        getWindow().addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON);
        fils = Math.max(1, Math.min(8, Runtime.getRuntime().availableProcessors()));

        FrameLayout racine = new FrameLayout(this);
        vue = new SurfaceView(this);
        vue.getHolder().addCallback(this);
        vue.setOnTouchListener(new View.OnTouchListener() {
            @Override public boolean onTouch(View v, MotionEvent e) { return toucher(e); }
        });
        racine.addView(vue, new FrameLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.MATCH_PARENT));

        LinearLayout barre = new LinearLayout(this);
        barre.setOrientation(LinearLayout.HORIZONTAL);
        barre.setBackgroundColor(0x99000000);
        bMoteur = bouton(barre, new View.OnClickListener() { @Override public void onClick(View v) {
            moteur = (moteur + 1) % MOTEURS.length; recreer = true; libelles(); } });
        bScene = bouton(barre, new View.OnClickListener() { @Override public void onClick(View v) {
            scene = (scene + 1) % SCENES.length; recreer = true; libelles(); } });
        bMateriau = bouton(barre, new View.OnClickListener() { @Override public void onClick(View v) {
            materiau = (materiau + 1) % MATERIAUX.length; libelles(); } });
        bPas = bouton(barre, new View.OnClickListener() { @Override public void onClick(View v) {
            pasParImage = pasParImage >= 64 ? 1 : pasParImage * 2; libelles(); } });
        bFils = bouton(barre, new View.OnClickListener() { @Override public void onClick(View v) {
            int max = Runtime.getRuntime().availableProcessors();
            fils = fils >= max ? 1 : Math.min(max, fils * 2); libelles(); } });
        bPause = bouton(barre, new View.OnClickListener() { @Override public void onClick(View v) {
            pause = !pause; libelles(); } });
        bouton(barre, new View.OnClickListener() { @Override public void onClick(View v) { recreer = true; } }).setText("Réinit.");
        bouton(barre, new View.OnClickListener() { @Override public void onClick(View v) {
            mesure = true; resultatMesure = "Mesure en cours…"; } }).setText("Mesurer");
        racine.addView(barre, new FrameLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT));

        texte = new TextView(this);
        texte.setTextColor(Color.WHITE);
        texte.setBackgroundColor(0x66000000);
        texte.setTextSize(12);
        texte.setPadding(12, 8, 12, 8);
        FrameLayout.LayoutParams lp = new FrameLayout.LayoutParams(ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        lp.gravity = android.view.Gravity.BOTTOM | android.view.Gravity.START;
        racine.addView(texte, lp);

        setContentView(racine);
        libelles();
    }

    private Button bouton(LinearLayout barre, View.OnClickListener l) {
        Button b = new Button(this);
        b.setAllCaps(false);
        b.setTextSize(12);
        b.setOnClickListener(l);
        barre.addView(b, new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f));
        return b;
    }

    private void libelles() {
        bMoteur.setText(MOTEURS[moteur]);
        bScene.setText("Scène " + SCENES[scene]);
        bMateriau.setText(moteur == 2 ? "Pinceau sable" : "Pinceau " + MATERIAUX[materiau]);
        bPas.setText(pasParImage + " pas/img");
        bFils.setText(fils + " fils");
        bPause.setText(pause ? "Reprendre" : "Pause");
    }

    private boolean toucher(MotionEvent e) {
        int a = e.getActionMasked();
        if (a != MotionEvent.ACTION_DOWN && a != MotionEvent.ACTION_MOVE) return true;
        int w = vue.getWidth(), h = vue.getHeight();
        if (w <= 0 || h <= 0) return true;
        synchronized (coups) {
            for (int i = 0; i < e.getPointerCount(); i++)
                coups.add(new int[]{(int) (e.getX(i) * 65536 / w), (int) (e.getY(i) * 65536 / h)});
        }
        return true;
    }

    // ---------- fil de rendu ----------

    @Override public void surfaceCreated(SurfaceHolder h) {}
    @Override public void surfaceChanged(SurfaceHolder h, int format, int w, int hh) {
        arreter();
        ecranL = w; ecranH = hh; recreer = true;
        actif = true;
        fil = new Thread(this, "simulation");
        fil.start();
    }
    @Override public void surfaceDestroyed(SurfaceHolder h) { arreter(); }

    private void arreter() {
        actif = false;
        if (fil != null) {
            try { fil.join(); } catch (InterruptedException ignore) { Thread.currentThread().interrupt(); }
            fil = null;
        }
    }

    private void creer() {
        int m = moteur, s = ECHELLE[m];
        // la passe de pression code x et y sur 11 bits : 2047 au plus
        largeur = Math.max(64, Math.min(2047, ecranL / s));
        hauteur = Math.max(64, Math.min(2047, ecranH / s));
        if (!Natif.creer(m, largeur, hauteur, scene)) {
            resultatMesure = "Mémoire insuffisante pour " + largeur + "×" + hauteur;
            largeur = hauteur = 0;
            return;
        }
        image = Bitmap.createBitmap(largeur, hauteur, Bitmap.Config.ARGB_8888);
        pixels = ByteBuffer.allocateDirect(largeur * hauteur * 4).order(ByteOrder.nativeOrder());
        msParPas = 0;
    }

    @Override public void run() {
        Paint p = new Paint();
        p.setFilterBitmap(false);
        Rect dst = new Rect();
        int filsActuels = -1;
        long derniere = System.nanoTime();
        double fps = 0;
        while (actif) {
            if (fils != filsActuels) { filsActuels = fils; Natif.fils(filsActuels); recreer = true; }
            if (mesure) {
                mesure = false;
                resultatMesure = Natif.mesurer(filsActuels);
                recreer = true;
            }
            if (recreer) { recreer = false; creer(); }
            if (largeur == 0) { dormir(); continue; }

            int[][] lot;
            synchronized (coups) { lot = coups.toArray(new int[0][]); coups.clear(); }
            int rayon = Math.max(2, largeur / 80);
            int mat = moteur == 2 ? 2 : materiau;
            for (int[] c : lot) Natif.peindre((int) ((long) c[0] * largeur >> 16), (int) ((long) c[1] * hauteur >> 16), rayon, mat);

            if (!pause) {
                int n = pasParImage;
                long t0 = System.nanoTime();
                Natif.avancer(n);
                double ms = (System.nanoTime() - t0) / 1e6 / n;
                msParPas = msParPas == 0 ? ms : msParPas * 0.9 + ms * 0.1;
            }
            Natif.dessiner(pixels);
            pixels.rewind();
            image.copyPixelsFromBuffer(pixels);
            pixels.rewind();

            Canvas c = vue.getHolder().lockCanvas();
            if (c == null) { dormir(); continue; }
            dst.set(0, 0, c.getWidth(), c.getHeight());
            c.drawBitmap(image, null, dst, p);
            vue.getHolder().unlockCanvasAndPost(c);

            long t = System.nanoTime();
            fps = fps * 0.9 + 1e9 / Math.max(1, t - derniere) * 0.1;
            derniere = t;
            final String s = String.format("%s, %d×%d, %d fils%s : %.3f ms/pas, %.0f img/s\n%s",
                    MOTEURS[moteur], largeur, hauteur, filsActuels,
                    moteur == 0 ? "" : Natif.openmp() ? " (OpenMP)" : " (passe C sur 1 fil)",
                    msParPas, fps, resultatMesure);
            texte.post(new Runnable() { @Override public void run() { texte.setText(s); } });
        }
    }

    private static void dormir() {
        try { Thread.sleep(16); } catch (InterruptedException ignore) { Thread.currentThread().interrupt(); }
    }
}
