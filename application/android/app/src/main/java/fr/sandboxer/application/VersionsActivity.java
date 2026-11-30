package fr.sandboxer.application;

import android.app.Activity;
import android.app.PendingIntent;
import android.content.Intent;
import android.content.SharedPreferences;
import android.content.pm.PackageInstaller;
import android.graphics.Typeface;
import android.net.Uri;
import android.os.Build;
import android.os.Bundle;
import android.os.Handler;
import android.os.Looper;
import android.provider.Settings;
import android.view.Gravity;
import android.view.View;
import android.view.ViewGroup;
import android.widget.Button;
import android.widget.HorizontalScrollView;
import android.widget.LinearLayout;
import android.widget.ScrollView;
import android.widget.TextView;

import org.json.JSONArray;
import org.json.JSONObject;

import java.io.ByteArrayOutputStream;
import java.io.File;
import java.io.FileInputStream;
import java.io.FileOutputStream;
import java.io.InputStream;
import java.io.OutputStream;
import java.net.HttpURLConnection;
import java.net.URL;
import java.security.MessageDigest;
import java.util.ArrayList;
import java.util.Collections;
import java.util.HashMap;
import java.util.List;
import java.util.Map;
import java.util.TreeMap;
import java.util.concurrent.ExecutorService;
import java.util.concurrent.Executors;
import java.util.regex.Matcher;
import java.util.regex.Pattern;

/**
 * Écran Versions : liste des releases groupées par branche (main, dev, puis les
 * autres), téléchargement et vérification SHA-256 de l'APK choisi, installation
 * par l'installeur système. Les APK des versions déjà utilisées sont gardés dans
 * le dossier privé de l'application ; le réglage « anciennes versions gardées »
 * retire d'abord la moins récemment utilisée. Rien ne part sur le réseau avant
 * l'ouverture de cet écran.
 */
public class VersionsActivity extends Activity {
    private static final String DEPOT = "sinikebe/sandboxer";
    private static final String ACTIF = "sandboxer-android.apk";
    private static final Pattern TAG = Pattern.compile("^branche/([a-z0-9.-]+)/build-(\\d+)$");
    private static final String ACTION_INSTALLATION = "fr.sandboxer.application.INSTALLATION";

    private static final int FOND = 0xff172322, CARTE = 0xff1d2b29, TEXTE = 0xffe6eded,
            DOUX = 0xffa6b9b3, ACCENT = 0xffe5bc80, ERREUR = 0xffe58a6f, CHOISI = 0xff2a3a37;

    static final class Version {
        String id, identifiant, branche, commit = "", date = "", urlApk, urlManifeste, urlRelease;
        long build;
    }

    private final ExecutorService fond = Executors.newSingleThreadExecutor();
    private final Handler ui = new Handler(Looper.getMainLooper());
    private final Map<String, Version> enLigne = new HashMap<>();
    private SharedPreferences prefs;
    private File dossier;
    private String courante, selection;
    private boolean occupe;

    private TextView message, garderTexte;
    private LinearLayout liste;
    private Button utiliser, notes;

    @Override
    protected void onCreate(Bundle state) {
        super.onCreate(state);
        prefs = getSharedPreferences("versions", MODE_PRIVATE);
        dossier = new File(getFilesDir(), "versions");
        dossier.mkdirs();
        courante = BuildConfig.SBX_IDENT + "-" + BuildConfig.SBX_BUILD;
        selection = courante;
        construireEcran();
        garderApkCourant();
        marquerUtilisation(courante);
        afficher();
        charger();
    }

    @Override
    protected void onNewIntent(Intent intent) {
        super.onNewIntent(intent);
        if (!ACTION_INSTALLATION.equals(intent.getAction())) return;
        int statut = intent.getIntExtra(PackageInstaller.EXTRA_STATUS, PackageInstaller.STATUS_FAILURE);
        if (statut == PackageInstaller.STATUS_PENDING_USER_ACTION) {
            Intent confirmation = intent.getParcelableExtra(Intent.EXTRA_INTENT);
            if (confirmation != null) startActivity(confirmation);
        } else if (statut != PackageInstaller.STATUS_SUCCESS) {
            String detail = intent.getStringExtra(PackageInstaller.EXTRA_STATUS_MESSAGE);
            dire("Installation refusée" + (detail != null ? " : " + detail : ""), true);
            occupe = false;
            afficher();
        }
    }

    @Override
    protected void onDestroy() {
        fond.shutdownNow();
        super.onDestroy();
    }

    // ---- Écran ----

    private int dp(int v) { return Math.round(v * getResources().getDisplayMetrics().density); }

    private Button bouton(LinearLayout rangee, String titre, View.OnClickListener action) {
        Button b = new Button(this, null, android.R.attr.borderlessButtonStyle);
        b.setAllCaps(false);
        b.setText(titre);
        b.setTextColor(TEXTE);
        b.setOnClickListener(action);
        rangee.addView(b, new LinearLayout.LayoutParams(ViewGroup.LayoutParams.WRAP_CONTENT, dp(48)));
        return b;
    }

    private void construireEcran() {
        LinearLayout racine = new LinearLayout(this);
        racine.setOrientation(LinearLayout.VERTICAL);
        racine.setBackgroundColor(FOND);
        racine.setPadding(dp(12), dp(8), dp(12), dp(8));

        TextView titre = new TextView(this);
        titre.setText("Sandboxer : versions");
        titre.setTextColor(TEXTE);
        titre.setTextSize(20);
        racine.addView(titre);
        TextView actuelle = new TextView(this);
        actuelle.setText("Version utilisée : " + libelle(BuildConfig.SBX_BRANCHE, BuildConfig.SBX_IDENT)
                + " · " + BuildConfig.SBX_BUILD + (BuildConfig.SBX_COMMIT.isEmpty() ? "" : " (" + BuildConfig.SBX_COMMIT + ")"));
        actuelle.setTextColor(DOUX);
        racine.addView(actuelle);

        HorizontalScrollView defile = new HorizontalScrollView(this);
        LinearLayout rangee = new LinearLayout(this);
        rangee.setGravity(Gravity.CENTER_VERTICAL);
        defile.addView(rangee);
        racine.addView(defile);
        utiliser = bouton(rangee, "Utiliser cette version", v -> utiliserSelection());
        bouton(rangee, "Rechercher une mise à jour", v -> charger());
        notes = bouton(rangee, "Notes de la version", v -> ouvrirNotes());
        bouton(rangee, "−", v -> changerGarder(-1));
        garderTexte = new TextView(this);
        garderTexte.setTextColor(DOUX);
        rangee.addView(garderTexte);
        bouton(rangee, "+", v -> changerGarder(1));
        bouton(rangee, "Retour", v -> finish());

        message = new TextView(this);
        message.setTextColor(DOUX);
        message.setPadding(0, dp(4), 0, dp(4));
        racine.addView(message);

        ScrollView defileListe = new ScrollView(this);
        liste = new LinearLayout(this);
        liste.setOrientation(LinearLayout.VERTICAL);
        defileListe.addView(liste);
        racine.addView(defileListe, new LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, 0, 1));
        setContentView(racine);
    }

    private void dire(String texte, boolean erreur) {
        message.setText(texte);
        message.setTextColor(erreur ? ERREUR : DOUX);
    }

    private static String libelle(String branche, String identifiant) {
        return branche == null || branche.isEmpty() ? identifiant : branche;
    }

    private int garder() { return prefs.getInt("garder", 5); }

    private void changerGarder(int d) {
        prefs.edit().putInt("garder", Math.max(0, Math.min(50, garder() + d))).apply();
        evincer(null);
        afficher();
    }

    private File apk(String id) { return new File(dossier, id + ".apk"); }

    private List<String> locales() {
        List<String> ids = new ArrayList<>();
        File[] f = dossier.listFiles();
        if (f != null) for (File x : f) if (x.getName().endsWith(".apk")) ids.add(x.getName().substring(0, x.getName().length() - 4));
        return ids;
    }

    /** Toutes les versions connues (en ligne et présentes), par branche. */
    private Map<String, List<Version>> parBranche() {
        Map<String, Version> toutes = new HashMap<>(enLigne);
        for (String id : locales()) {
            if (toutes.containsKey(id)) continue;
            Version v = new Version();
            v.id = id;
            int tiret = id.lastIndexOf('-');
            v.identifiant = tiret > 0 ? id.substring(0, tiret) : id;
            try { v.build = Long.parseLong(id.substring(tiret + 1)); } catch (NumberFormatException e) { v.build = 0; }
            v.branche = prefs.getString("branche_" + v.identifiant, v.identifiant);
            toutes.put(id, v);
        }
        if (!toutes.containsKey(courante)) {
            Version v = new Version();
            v.id = courante;
            v.identifiant = BuildConfig.SBX_IDENT;
            v.branche = libelle(BuildConfig.SBX_BRANCHE, BuildConfig.SBX_IDENT);
            v.commit = BuildConfig.SBX_COMMIT;
            try { v.build = Long.parseLong(BuildConfig.SBX_BUILD); } catch (NumberFormatException e) { v.build = 0; }
            toutes.put(courante, v);
        }
        Map<String, List<Version>> groupes = new TreeMap<>((a, b) -> {
            int ra = a.equals("main") ? 0 : a.equals("dev") ? 1 : 2, rb = b.equals("main") ? 0 : b.equals("dev") ? 1 : 2;
            return ra != rb ? ra - rb : a.compareTo(b);
        });
        for (Version v : toutes.values()) {
            List<Version> g = groupes.get(v.identifiant);
            if (g == null) groupes.put(v.identifiant, g = new ArrayList<>());
            g.add(v);
        }
        for (List<Version> g : groupes.values()) Collections.sort(g, (a, b) -> Long.compare(b.build, a.build));
        return groupes;
    }

    private void afficher() {
        garderTexte.setText(" Anciennes versions gardées : " + garder() + " ");
        liste.removeAllViews();
        for (Map.Entry<String, List<Version>> e : parBranche().entrySet()) {
            List<Version> g = e.getValue();
            TextView tete = new TextView(this);
            tete.setText(g.get(0).branche + "  (" + g.size() + (g.size() > 1 ? " versions" : " version") + ", dernière " + g.get(0).build + ")");
            tete.setTextColor(ACCENT);
            tete.setTypeface(Typeface.DEFAULT_BOLD);
            tete.setPadding(0, dp(10), 0, dp(4));
            liste.addView(tete);
            for (Version v : g) {
                TextView ligne = new TextView(this);
                String etat = v.id.equals(courante) ? "en cours" : apk(v.id).isFile() ? "sur l'appareil"
                        : v.urlApk != null ? "à télécharger" : "indisponible";
                ligne.setText("   " + v.build + "   " + (v.commit.length() > 7 ? v.commit.substring(0, 7) : v.commit)
                        + "   " + v.date + "   [" + etat + "]");
                ligne.setTextColor(v.id.equals(courante) ? ACCENT : TEXTE);
                ligne.setTypeface(Typeface.MONOSPACE);
                ligne.setPadding(dp(4), dp(10), dp(4), dp(10));
                ligne.setBackgroundColor(v.id.equals(selection) ? CHOISI : CARTE);
                ligne.setOnClickListener(x -> { selection = v.id; afficher(); });
                liste.addView(ligne, new LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT));
            }
        }
        Version s = enLigne.get(selection);
        utiliser.setEnabled(!occupe && selection != null && !selection.equals(courante) && (apk(selection).isFile() || (s != null && s.urlApk != null)));
        notes.setEnabled(s != null && s.urlRelease != null);
    }

    // ---- Réseau ----

    private static byte[] telecharger(String url, String accept) throws Exception {
        for (int redirections = 0; redirections < 5; redirections++) {
            HttpURLConnection c = (HttpURLConnection) new URL(url).openConnection();
            c.setRequestProperty("User-Agent", "sandboxer-android");
            if (accept != null) c.setRequestProperty("Accept", accept);
            c.setConnectTimeout(15000);
            c.setReadTimeout(30000);
            c.setInstanceFollowRedirects(true);
            int code = c.getResponseCode();
            if (code / 100 == 3 && c.getHeaderField("Location") != null) { url = c.getHeaderField("Location"); continue; }
            if (code != 200) throw new Exception("HTTP " + code);
            try (InputStream in = c.getInputStream()) {
                ByteArrayOutputStream out = new ByteArrayOutputStream();
                byte[] tampon = new byte[65536];
                int n;
                while ((n = in.read(tampon)) > 0) out.write(tampon, 0, n);
                return out.toByteArray();
            }
        }
        throw new Exception("trop de redirections");
    }

    private void charger() {
        if (occupe) return;
        occupe = true;
        dire("Lecture de la liste des versions…", false);
        afficher();
        fond.execute(() -> {
            Map<String, Version> lu = new HashMap<>();
            String erreur = null;
            try {
                for (int page = 1; page <= 10; page++) {
                    JSONArray r = new JSONArray(new String(telecharger("https://api.github.com/repos/" + DEPOT
                            + "/releases?per_page=100&page=" + page, "application/vnd.github+json"), "UTF-8"));
                    for (int i = 0; i < r.length(); i++) {
                        JSONObject o = r.getJSONObject(i);
                        if (o.optBoolean("draft")) continue;
                        Matcher m = TAG.matcher(o.optString("tag_name"));
                        if (!m.matches()) continue;
                        Version v = new Version();
                        v.identifiant = m.group(1);
                        v.build = Long.parseLong(m.group(2));
                        v.id = v.identifiant + "-" + v.build;
                        String titre = o.optString("name", "");
                        int point = titre.indexOf(" · ");
                        v.branche = point > 0 ? titre.substring(0, point) : v.identifiant;
                        int po = titre.lastIndexOf('('), pf = titre.lastIndexOf(')');
                        if (po >= 0 && pf > po) v.commit = titre.substring(po + 1, pf);
                        String date = o.optString("published_at", "");
                        v.date = date.length() >= 10 ? date.substring(0, 10) : date;
                        v.urlRelease = o.optString("html_url", null);
                        JSONArray actifs = o.optJSONArray("assets");
                        for (int k = 0; actifs != null && k < actifs.length(); k++) {
                            JSONObject a = actifs.getJSONObject(k);
                            if (ACTIF.equals(a.optString("name"))) v.urlApk = a.optString("browser_download_url");
                            if ("manifeste.json".equals(a.optString("name"))) v.urlManifeste = a.optString("browser_download_url");
                        }
                        if (v.urlApk != null) lu.put(v.id, v);
                    }
                    if (r.length() < 100) break;
                }
            } catch (Exception e) {
                erreur = "Liste des versions indisponible : " + e.getMessage();
            }
            final String err = erreur;
            ui.post(() -> {
                occupe = false;
                if (err == null) {
                    enLigne.clear();
                    enLigne.putAll(lu);
                    SharedPreferences.Editor ed = prefs.edit();
                    for (Version v : lu.values()) ed.putString("branche_" + v.identifiant, v.branche);
                    ed.apply();
                    dire(resumeMiseAJour(), false);
                } else dire(err, true);
                afficher();
            });
        });
    }

    /** La mise à jour se cherche sur la branche de la version utilisée, au plus grand numéro de build. */
    private String resumeMiseAJour() {
        Version derniere = null;
        for (Version v : enLigne.values())
            if (v.identifiant.equals(BuildConfig.SBX_IDENT) && (derniere == null || v.build > derniere.build)) derniere = v;
        long actuel;
        try { actuel = Long.parseLong(BuildConfig.SBX_BUILD); } catch (NumberFormatException e) { actuel = -1; }
        if (derniere != null && derniere.build > actuel) {
            selection = derniere.id;
            return derniere.branche + " · " + derniere.build + " disponible : « Utiliser cette version » pour mettre à jour.";
        }
        return derniere != null ? "Vous utilisez la dernière version de " + derniere.branche + "." : "Liste des versions à jour.";
    }

    private void ouvrirNotes() {
        Version v = enLigne.get(selection);
        if (v != null && v.urlRelease != null) startActivity(new Intent(Intent.ACTION_VIEW, Uri.parse(v.urlRelease)));
    }

    // ---- APK gardés ----

    private void marquerUtilisation(String id) {
        prefs.edit().putLong("utilisation_" + id, System.currentTimeMillis()).apply();
    }

    /** Garde l'APK de la version installée, pour pouvoir y revenir sans le retélécharger. */
    private void garderApkCourant() {
        File cible = apk(courante);
        if (cible.isFile() || BuildConfig.SBX_BUILD.equals("local")) return;
        fond.execute(() -> {
            File part = new File(dossier, courante + ".apk.part");
            try (InputStream in = new FileInputStream(getApplicationInfo().sourceDir); OutputStream out = new FileOutputStream(part)) {
                byte[] t = new byte[65536];
                int n;
                while ((n = in.read(t)) > 0) out.write(t, 0, n);
            } catch (Exception e) {
                part.delete();
                return;
            }
            if (part.renameTo(cible)) ui.post(() -> { evincer(null); afficher(); });
        });
    }

    /** Retire les APK les moins récemment utilisés au-delà du réglage, sauf la version utilisée et `garde`. */
    private void evincer(String garde) {
        List<String> anciennes = new ArrayList<>();
        for (String id : locales()) if (!id.equals(courante) && !id.equals(garde)) anciennes.add(id);
        Collections.sort(anciennes, (a, b) -> Long.compare(prefs.getLong("utilisation_" + b, 0), prefs.getLong("utilisation_" + a, 0)));
        for (int i = garder(); i < anciennes.size(); i++) apk(anciennes.get(i)).delete();
    }

    // ---- Changement de version ----

    private static String sha256(File f) throws Exception {
        MessageDigest md = MessageDigest.getInstance("SHA-256");
        try (InputStream in = new FileInputStream(f)) {
            byte[] t = new byte[65536];
            int n;
            while ((n = in.read(t)) > 0) md.update(t, 0, n);
        }
        StringBuilder s = new StringBuilder();
        for (byte b : md.digest()) s.append(String.format("%02x", b));
        return s.toString();
    }

    private void utiliserSelection() {
        if (occupe || selection == null || selection.equals(courante)) return;
        if (Build.VERSION.SDK_INT >= 26 && !getPackageManager().canRequestPackageInstalls()) {
            dire("Autorisez « Installer des applis inconnues » pour Sandboxer, puis revenez ici.", true);
            startActivity(new Intent(Settings.ACTION_MANAGE_UNKNOWN_APP_SOURCES, Uri.parse("package:" + getPackageName())));
            return;
        }
        final String id = selection;
        final Version v = enLigne.get(id);
        occupe = true;
        dire(apk(id).isFile() ? "Préparation de " + id + "…" : "Téléchargement de " + id + "…", false);
        afficher();
        fond.execute(() -> {
            String erreur = null;
            try {
                File cible = apk(id);
                if (!cible.isFile()) {
                    if (v == null || v.urlApk == null || v.urlManifeste == null) throw new Exception("version indisponible");
                    JSONObject man = new JSONObject(new String(telecharger(v.urlManifeste, null), "UTF-8"));
                    String attendu = null;
                    JSONArray f = man.getJSONArray("fichiers");
                    for (int i = 0; i < f.length(); i++)
                        if (ACTIF.equals(f.getJSONObject(i).optString("nom"))) attendu = f.getJSONObject(i).optString("sha256");
                    if (attendu == null) throw new Exception("APK absent du manifeste");
                    File part = new File(dossier, id + ".apk.part");
                    try (OutputStream out = new FileOutputStream(part)) { out.write(telecharger(v.urlApk, null)); }
                    if (!attendu.equalsIgnoreCase(sha256(part))) { part.delete(); throw new Exception("SHA-256 différent du manifeste"); }
                    if (!part.renameTo(cible)) throw new Exception("enregistrement impossible");
                }
                installer(cible);
            } catch (Exception e) {
                erreur = e.getMessage();
            }
            final String err = erreur;
            ui.post(() -> {
                if (err != null) { occupe = false; dire("Changement de version impossible : " + err, true); }
                else {
                    marquerUtilisation(id);
                    evincer(id);
                    dire("Confirmez l'installation de " + id + ". L'application redémarre sur cette version.", false);
                }
                afficher();
            });
        });
    }

    /** Confie l'APK à l'installeur système ; Android demande une confirmation d'un toucher. */
    private void installer(File apk) throws Exception {
        PackageInstaller pi = getPackageManager().getPackageInstaller();
        PackageInstaller.SessionParams p = new PackageInstaller.SessionParams(PackageInstaller.SessionParams.MODE_FULL_INSTALL);
        p.setAppPackageName(getPackageName());
        int session = pi.createSession(p);
        try (PackageInstaller.Session s = pi.openSession(session)) {
            try (InputStream in = new FileInputStream(apk); OutputStream out = s.openWrite("sandboxer.apk", 0, apk.length())) {
                byte[] t = new byte[65536];
                int n;
                while ((n = in.read(t)) > 0) out.write(t, 0, n);
                s.fsync(out);
            }
            Intent retour = new Intent(this, VersionsActivity.class).setAction(ACTION_INSTALLATION);
            int drapeaux = PendingIntent.FLAG_UPDATE_CURRENT | (Build.VERSION.SDK_INT >= 31 ? PendingIntent.FLAG_MUTABLE : 0);
            s.commit(PendingIntent.getActivity(this, session, retour, drapeaux).getIntentSender());
        }
    }
}
