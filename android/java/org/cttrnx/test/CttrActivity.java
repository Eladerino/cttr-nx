package org.cttrnx.test;

import org.libsdl.app.SDLActivity;

/**
 * The game activity: SDLActivity under the port's own name, so the Android
 * shell has a class of its own for the later work to hang off.
 *
 * The body is empty on purpose. SDLActivity's defaults are exactly what
 * the native side expects: getLibraries() loads "SDL2" then "main", and
 * libmain.so's entry is SDL_main in android/android_entry.cpp, which
 * synthesises the host program's command line rooted at this app's
 * external files folder.
 *
 * Later work attaches here, not in SDLActivity:
 *   work item 2 (in-app import): onCreate checks whether the game folder
 *     is installed and, when it is not, starts SetupActivity instead of
 *     the game, mirroring the installed() gate in switch/first_run.cpp.
 *   work item 3 (touch): the touch pad view and its settings bridge are
 *     added over this activity's SDL surface.
 */
public class CttrActivity extends SDLActivity {
}
