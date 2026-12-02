package fr.sandboxer.application;

import org.json.JSONArray;
import org.json.JSONException;
import org.json.JSONObject;
import org.junit.Test;
import java.io.FileNotFoundException;
import java.io.IOException;
import java.util.ArrayList;
import java.util.Arrays;
import java.util.List;
import static org.junit.Assert.*;

public class CatalogueVersionsTest {
    private static final String PREFIXE = "branche/prototype-mpm-biphasique/build-";
    private static final String RELEASES = "releases?per_page=100&page=";
    private static final String TAGS = "tags?per_page=100&page=";
    private static final String FICHE = "releases/tags/" + PREFIXE;

    private JSONObject tag(int build) throws JSONException {
        return new JSONObject().put("name", PREFIXE + build);
    }

    private JSONObject release(int build) throws JSONException {
        JSONArray fichiers = new JSONArray();
        for (String nom : Arrays.asList("sandboxer-android.apk", "manifeste.json"))
            fichiers.put(new JSONObject().put("name", nom).put("browser_download_url", "https://exemple/" + nom));
        return new JSONObject().put("tag_name", PREFIXE + build).put("name", "prototype/mpm-biphasique · " + build + " (abc1234)")
                .put("assets", fichiers).put("draft", false).put("prerelease", true);
    }

    @Test public void retrouveLesBuildsAbsentsSurUneDeuxiemePageDeTags() {
        List<String> visites = new ArrayList<>();
        CatalogueVersions c = CatalogueVersions.charger(chemin -> {
            visites.add(chemin);
            if (chemin.equals(RELEASES + "1")) return new JSONArray().put(release(44)).toString();
            if (chemin.equals(TAGS + "1")) {
                JSONArray lot = new JSONArray();
                for (int i = 0; i < 100; ++i) lot.put(tag(44));
                return lot.toString();
            }
            if (chemin.equals(TAGS + "2")) return new JSONArray().put(tag(66)).put(tag(66)).toString();
            if (chemin.equals(FICHE + "66")) return release(66).toString();
            throw new AssertionError(chemin);
        });
        assertNull(c.erreur);
        assertEquals(2, c.versions.size());
        CatalogueVersions.Version v = c.versions.get("prototype-mpm-biphasique-66");
        assertEquals("prototype/mpm-biphasique", v.branche);
        assertEquals(66L, v.build);
        assertEquals("abc1234", v.commit);
        assertNotNull(v.urlApk);
        assertNotNull(v.urlManifeste);
        assertEquals(Arrays.asList(RELEASES + "1", TAGS + "1", TAGS + "2", FICHE + "66"), visites);
    }

    @Test public void ignoreTagSansReleaseBrouillonEtFichiersIncomplets() {
        CatalogueVersions c = CatalogueVersions.charger(chemin -> {
            if (chemin.equals(RELEASES + "1")) return "[]";
            if (chemin.equals(TAGS + "1")) return new JSONArray().put(tag(1)).put(tag(2)).put(tag(3)).put(tag(4)).toString();
            if (chemin.equals(FICHE + "1")) throw new FileNotFoundException();
            if (chemin.equals(FICHE + "2")) return release(2).put("draft", true).toString();
            if (chemin.equals(FICHE + "3") || chemin.equals(FICHE + "4")) {
                int build = Integer.parseInt(chemin.substring(FICHE.length()));
                JSONObject r = release(build);
                r.getJSONArray("assets").remove(build - 3);
                return r.toString();
            }
            throw new AssertionError(chemin);
        });
        assertNull(c.erreur);
        assertTrue(c.versions.isEmpty());
    }

    @Test public void unePanneDuComplementConserveLesReleasesLues() {
        CatalogueVersions c = CatalogueVersions.charger(chemin -> {
            if (chemin.equals(RELEASES + "1")) return new JSONArray().put(release(44)).toString();
            throw new IOException("HTTP 403");
        });
        assertNotNull(c.erreur);
        assertTrue(c.versions.containsKey("prototype-mpm-biphasique-44"));
    }
}
