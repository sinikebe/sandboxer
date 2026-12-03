package fr.sandboxer.application;

import org.json.JSONArray;
import org.json.JSONObject;

import java.io.FileNotFoundException;
import java.util.HashMap;
import java.util.HashSet;
import java.util.Map;
import java.util.Set;
import java.util.regex.Matcher;
import java.util.regex.Pattern;

/** Les tags de build peuvent être visibles avant leur entrée dans le listing des releases. */
final class CatalogueVersions {
    static final String APK = "sandboxer-android.apk";
    private static final Pattern TAG = Pattern.compile("^branche/([a-z0-9.-]+)/build-([0-9]+)$");

    static final class Version {
        String id, identifiant, branche, commit = "", date = "", urlApk, urlManifeste, urlRelease;
        long build;
    }

    interface Lecture { String lire(String chemin) throws Exception; }
    private interface Entree { void lire(JSONObject objet) throws Exception; }

    final Map<String, Version> versions = new HashMap<>();
    private final Set<String> tagsLus = new HashSet<>();
    String erreur;

    private static void pages(Lecture lecture, String chemin, Entree entree) throws Exception {
        for (int page = 1; ; page++) {
            JSONArray lot = new JSONArray(lecture.lire(chemin + "?per_page=100&page=" + page));
            for (int i = 0; i < lot.length(); i++) entree.lire(lot.getJSONObject(i));
            if (lot.length() < 100) return;
        }
    }

    static CatalogueVersions charger(Lecture lecture) {
        CatalogueVersions catalogue = new CatalogueVersions();
        try {
            pages(lecture, "releases", catalogue::ajouter);
        } catch (Exception e) {
            catalogue.erreur = e.toString();
        }
        try {
            pages(lecture, "tags", objet -> {
                String tag = objet.optString("name");
                if (!TAG.matcher(tag).matches() || !catalogue.tagsLus.add(tag)) return;
                try {
                    JSONObject release = new JSONObject(lecture.lire("releases/tags/" + tag));
                    if (tag.equals(release.optString("tag_name"))) catalogue.ajouter(release);
                } catch (FileNotFoundException e) {
                    // Un tag seul n’a pas encore de release publique.
                }
            });
        } catch (Exception e) {
            catalogue.erreur = e.toString();
        }
        return catalogue;
    }

    private void ajouter(JSONObject objet) {
        String tag = objet.optString("tag_name");
        Matcher m = TAG.matcher(tag);
        if (!m.matches() || objet.optBoolean("draft")) return;
        Version v = new Version();
        v.identifiant = m.group(1);
        try { v.build = Long.parseLong(m.group(2)); }
        catch (NumberFormatException e) { return; }
        v.id = v.identifiant + "-" + v.build;
        String titre = objet.optString("name");
        int point = titre.indexOf(" · ");
        v.branche = point > 0 ? titre.substring(0, point) : v.identifiant;
        int po = titre.lastIndexOf('('), pf = titre.lastIndexOf(')');
        if (po >= 0 && pf > po) v.commit = titre.substring(po + 1, pf);
        String date = objet.optString("published_at");
        v.date = date.length() >= 10 ? date.substring(0, 10) : date;
        v.urlRelease = objet.optString("html_url", null);
        JSONArray actifs = objet.optJSONArray("assets");
        for (int k = 0; actifs != null && k < actifs.length(); k++) {
            JSONObject a = actifs.optJSONObject(k);
            if (a == null) continue;
            String url = a.optString("browser_download_url");
            if (url.isEmpty()) continue;
            if (APK.equals(a.optString("name"))) v.urlApk = url;
            if ("manifeste.json".equals(a.optString("name"))) v.urlManifeste = url;
        }
        if (v.urlApk != null && v.urlManifeste != null) {
            versions.put(v.id, v);
            tagsLus.add(tag);
        }
    }
}
