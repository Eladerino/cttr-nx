package org.cttrnx.test;

import android.content.Intent;
import android.os.Bundle;

import org.libsdl.app.SDLActivity;

import java.io.File;

/**
 * The game activity: SDLActivity under the port's own name, so the Android
 * shell has a class of its own for the later work to hang off.
 *
 * onCreate is the shell's installed() gate, mirroring the Switch build's
 * first-run check (switch/first_run.cpp): when the game folder in this
 * app's external files is missing or incomplete, the game cannot start,
 * so the player is routed to SetupActivity and SDL is never started.
 * When the folder checks out, SDLActivity's onCreate runs as before:
 * getLibraries() loads "SDL2" then "main", and libmain.so's entry is
 * SDL_main in android/android_entry.cpp, which synthesises the host
 * program's command line rooted at the same external files folder (and
 * repeats this gate natively as a backstop).
 *
 * Later work attaches here, not in SDLActivity:
 *   work item 3 (touch): the touch pad view and its settings bridge are
 *     added over this activity's SDL surface.
 */
public class CttrActivity extends SDLActivity {

    @Override
    protected void onCreate(Bundle savedInstanceState) {
        File base = getExternalFilesDir(null);
        if (base == null) base = getFilesDir();
        File gameDir = new File(new File(base, "games"), "cttr_us");
        if (!SetupActivity.isInstalled(gameDir)) {
            startActivity(new Intent(this, SetupActivity.class));
            finish();
            return;
        }
        super.onCreate(savedInstanceState);
    }
}
