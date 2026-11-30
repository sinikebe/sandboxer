package fr.sandboxer.application;

import android.content.Intent;

import org.libsdl.app.SDLActivity;

/** La coquille SDL2 commune (libmain.so). Son bouton « Versions » appelle ouvrirVersions(). */
public class SandboxerActivity extends SDLActivity {
    @Override
    protected String[] getLibraries() {
        return new String[] {"SDL2", "main"};
    }

    /** Appelée depuis le code natif (fil SDL). */
    public void ouvrirVersions() {
        runOnUiThread(() -> startActivity(new Intent(this, VersionsActivity.class)));
    }
}
