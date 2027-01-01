package org.cttrnx.test;

import android.content.Intent;
import android.content.SharedPreferences;
import android.os.Build;
import android.os.Bundle;
import android.os.Handler;
import android.os.Looper;
import android.os.Process;
import android.system.Os;
import android.view.KeyEvent;
import android.view.Surface;
import android.view.SurfaceHolder;
import android.view.ViewGroup;

import org.libsdl.app.SDLActivity;

import java.io.File;

/**
 * The game activity: SDLActivity under the port's own name.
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
 * Work item 3 adds the touch pad over the SDL surface, in the sibling
 * ports' shape (SPM's GameActivity): the pad is a view of its own added
 * over the game, its state crosses to the native side through the seam
 * in android/android_touch.cpp (whose state host/window.cpp merges into
 * its pad poll, so the game cannot tell the pad from a controller), and
 * a short poll carries the native menu's touch settings down (on/off,
 * what the right side does, opacity and the rest), the menu's open state
 * (the pad stands aside, fingers go to the menu, and Back becomes the
 * menu's back), and what the menu asks the app to do.
 */
public class CttrActivity extends SDLActivity implements TouchPadView.Out {

    // The touch seam (android/android_touch.cpp). The state calls are
    // the pad's whole output; the rest is the menu bridge.
    private native void nativeSetTouchState(int buttons, float lx, float ly, float rx, float ry);
    private native void nativeSetTouchSwipe(float sx, float sy, boolean held);
    private native void nativeSetTilt(float turn);
    private native void nativeMenuButton();
    private native void nativeMenuBack();
    private native void nativeMenuPointer(int phase, float fx, float fy, long ms);
    private native boolean nativeMenuOpen();
    /** {on, rightMode, opacity, controllerInUse, TouchSettings in its
     *  order..., revision} when the settings changed since `revision`,
     *  else null. */
    private native int[] nativeTouchSettings(int revision);
    /** A queued request from the native menu (REQ_*), or 0. */
    private native int nativeTakeTouchRequest();

    /** What is wrong with the memory card file at `path`, or "". Reads
     *  8 MB: not for the UI thread. */
    static native String nativeCardProblem(String path);

    private static final int REQ_EDIT_LAYOUT = 1, REQ_EDIT_AREA = 2, REQ_SHARE_LOGS = 3, REQ_SAVE_OUT = 4,
        REQ_SAVE_IN = 5, REQ_RESET_LAYOUT = 6, REQ_RESTART = 7, REQ_SHARE_RECORDINGS = 8;
    private static final int PICK_SAVE_OUT = 41, PICK_SAVE_IN = 42;  // activity results
    private static final int FIRST_MORE = 4;  // where TouchSettings starts in nativeTouchSettings

    private TouchPadView mPad;
    private final Handler mUi = new Handler(Looper.getMainLooper());
    private int mSeenRevision = -1;
    private boolean mMenuOpen = false;
    private boolean mTouchOn = true;     // the menu's own Touch controls setting
    private boolean mController = false; // a real controller is on the first port
    private final TouchSettings mSet = new TouchSettings();
    private PhoneFeel mFeel;             // the phone's own shake and tilt
    private boolean mFront = false;      // the app has the screen
    private boolean mStarted = false;    // the game was started here (not the setup page sent for)
    private boolean mRestart = false;    // the menu's Restart: start again once the game has ended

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
        // The version the menu shows is the installed app's own (build-apk.sh
        // stamps it), handed over before the native side starts.
        try {
            Os.setenv("CTTR_VERSION",
                getPackageManager().getPackageInfo(getPackageName(), 0).versionName, true);
            // The menu speaks the phone's language until the player picks one.
            Os.setenv("CTTR_LANGUAGE", java.util.Locale.getDefault().getLanguage(), true);
        } catch (Throwable ignored) {}
        mStarted = true;
        super.onCreate(savedInstanceState);
        askForSixtyHertz();

        final SharedPreferences prefs = getSharedPreferences("touch_layout", MODE_PRIVATE);
        mPad = new TouchPadView(this, new PadModel.Store() {
            @Override
            public String get(String key) {
                return prefs.getString(key, null);
            }

            @Override
            public void put(String key, String value) {
                SharedPreferences.Editor e = prefs.edit();
                if (value == null) e.remove(key);
                else e.putString(key, value);
                e.apply();
            }
        }, this);
        addContentView(mPad, new ViewGroup.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.MATCH_PARENT));
        mFeel = new PhoneFeel(this, new PhoneFeel.Tilted() {
            @Override
            public void tilt(float turn) {
                try {
                    nativeSetTilt(turn);
                } catch (Throwable ignored) {}
            }

            @Override
            public void shaken() {
                mUi.post(new Runnable() {
                    @Override
                    public void run() {
                        if (mPad != null) mPad.shaken();
                    }
                });
            }
        });
        mUi.post(mPoll);
    }

    /** Called by the native side (android_touch::phone_rumble), from its
     *  own thread: the game shakes the controller, and the player's is
     *  the phone. */
    public void phoneRumble(int strength, int ms) {
        final PhoneFeel feel = mFeel;
        if (feel != null && (mFront || strength == 0)) feel.rumble(strength, ms);
    }

    /** Tilt and shakes are read only while they have something to do. */
    private void feelTilt() {
        if (mFeel == null) return;
        final boolean playing = mFront && mTouchOn && !mController && !mMenuOpen;
        mFeel.listen(playing ? mSet.get(TouchSettings.TILT) : 0, playing ? mSet.get(TouchSettings.SHAKE) : 0);
    }

    /** The settings bridge, in SPM's GameActivity shape: what the
     *  native menu changed, the menu's open state, and its requests,
     *  ten times a second. Cheap reads; nothing here allocates steady
     *  state beyond the settings array when something actually changed. */
    private final Runnable mPoll = new Runnable() {
        @Override
        public void run() {
            if (mPad != null) {
                try {
                    int[] s = nativeTouchSettings(mSeenRevision);
                    if (s != null && s.length > FIRST_MORE + TouchSettings.COUNT) {
                        mSeenRevision = s[s.length - 1];
                        mTouchOn = s[0] != 0;
                        mController = s[3] != 0;
                        // The pad's controls stand down while a real controller is in use
                        // (the menu button stays, so the menu is never out of reach); the
                        // player's own Touch setting is kept apart, so unplugging the
                        // controller brings the pad back exactly as they left it.
                        mPad.showControls(mTouchOn && !mController);
                        mPad.setRightMode(s[1]);
                        mPad.setOpacity(s[2]);
                        if (mSet.load(s, FIRST_MORE)) mPad.settings(mSet);
                        feelTilt();
                    }
                    boolean open = nativeMenuOpen();
                    if (open != mMenuOpen) {
                        mMenuOpen = open;
                        mPad.setMenu(open);
                        feelTilt();
                    }
                    int ask = nativeTakeTouchRequest();
                    if (ask == REQ_EDIT_LAYOUT) mPad.edit(PadModel.EDIT_LAYOUT);
                    else if (ask == REQ_EDIT_AREA) mPad.edit(PadModel.EDIT_AREA);
                    else if (ask == REQ_SHARE_LOGS) LogShare.share(CttrActivity.this);
                    else if (ask == REQ_SHARE_RECORDINGS) LogShare.shareRecordings(CttrActivity.this);
                    else if (ask == REQ_SAVE_OUT) SaveFile.pickPlace(CttrActivity.this, PICK_SAVE_OUT);
                    else if (ask == REQ_SAVE_IN) SaveFile.pickCard(CttrActivity.this, PICK_SAVE_IN);
                    else if (ask == REQ_RESET_LAYOUT) mPad.resetLayouts();
                    else if (ask == REQ_RESTART) mRestart = true;
                } catch (Throwable ignored) {
                    // The library is loaded by SDL before the pad exists;
                    // a missed poll is retried by the next one.
                }
                mUi.postDelayed(this, 100);
            }
        }
    };

    /**
     * The game runs at 60 pictures a second. A phone that switches its
     * screen between rates on its own can settle on one that 60 does not
     * divide into evenly, which shows as judder, so the surface asks for
     * 60 each time the system makes it (Android 11 and up; Encore does
     * the same). The system may still say no: it is a wish, not a mode.
     */
    private void askForSixtyHertz() {
        if (Build.VERSION.SDK_INT < 30 || mSurface == null) return;
        mSurface.getHolder().addCallback(new SurfaceHolder.Callback() {
            @Override
            public void surfaceCreated(SurfaceHolder holder) {}

            @Override
            public void surfaceChanged(SurfaceHolder holder, int format, int w, int h) {
                try {
                    Surface s = holder.getSurface();
                    if (s != null && s.isValid()) {
                        s.setFrameRate(60f, Surface.FRAME_RATE_COMPATIBILITY_FIXED_SOURCE);
                    }
                } catch (Throwable ignored) {}
            }

            @Override
            public void surfaceDestroyed(SurfaceHolder holder) {}
        });
    }

    /** The shade, a call or a dialog took the screen: a finger that was on
     *  a button is no longer ours to follow, so every button is let go. */
    @Override
    public void onWindowFocusChanged(boolean hasFocus) {
        super.onWindowFocusChanged(hasFocus);
        if (!hasFocus && mPad != null) mPad.release();
    }

    @Override
    protected void onPause() {
        if (mPad != null) {
            mPad.release();  // (reports the cleared state through changed())
        }
        mFront = false;
        feelTilt();
        if (mFeel != null) mFeel.rumble(0, 0);
        super.onPause();
    }

    @Override
    protected void onResume() {
        super.onResume();
        mFront = true;
        feelTilt();
    }

    @Override
    protected void onActivityResult(int request, int result, Intent data) {
        super.onActivityResult(request, result, data);
        if (result != RESULT_OK || data == null || data.getData() == null) return;
        if (request == PICK_SAVE_OUT) SaveFile.copyOut(this, data.getData());
        else if (request == PICK_SAVE_IN) SaveFile.bringIn(this, data.getData());
    }

    @Override
    protected void onDestroy() {
        mUi.removeCallbacks(mPoll);
        if (mFeel != null) mFeel.close();
        super.onDestroy();
        // The runtime is made for one run: its threads and its picture memory are never taken apart. Android would keep this process
        // for the next start, which would then find them half there, so it ends with the game.
        if (mStarted && isFinishing()) Process.killProcess(Process.myPid());
    }

    /**
     * SDL calls this (from its own thread) when the game has ended. For a restart another process is asked first, while this app is still
     * in front and may open one: it waits for this one to be gone and starts the game anew.
     */
    @Override
    public void finish() {
        try {
            if (mStarted && !mRestart) mRestart = nativeTakeTouchRequest() == REQ_RESTART;  // (asked a moment ago, not picked up yet)
        } catch (Throwable ignored) {}
        if (mStarted && mRestart) {
            mRestart = false;
            startActivity(new Intent(this, RestartActivity.class).putExtra(RestartActivity.PID, Process.myPid())
                .addFlags(Intent.FLAG_ACTIVITY_NEW_TASK | Intent.FLAG_ACTIVITY_NO_ANIMATION));
        }
        super.finish();
    }

    /**
     * Back is taken here, before the key can reach the SDL surface. The
     * surface view holds the input focus, and SDL turns a Back it sees
     * into a key event of its own, so the activity's onBackPressed below
     * was not reliably reached and Back never got to the menu at all.
     * Intercepted at dispatch, both halves of the press are the app's:
     * with the menu up, Back is the menu's back; with it down, Back
     * opens the menu (the pad's MENU button, by the other road). The
     * native flags are consumed once by the window thread, which owns
     * the menu; mMenuOpen is the poll's view of it, at most a tenth of
     * a second stale.
     */
    @Override
    public boolean dispatchKeyEvent(KeyEvent e) {
        if (e.getKeyCode() == KeyEvent.KEYCODE_BACK) {
            if (e.getAction() == KeyEvent.ACTION_DOWN && e.getRepeatCount() == 0) {
                try {
                    if (mMenuOpen) nativeMenuBack();
                    else nativeMenuButton();
                } catch (Throwable ignored) {}
            }
            return true;
        }
        return super.dispatchKeyEvent(e);
    }

    @Override
    public void onBackPressed() {
        // A fallback for any road that still delivers Back here (the
        // dispatch above takes the key first in the normal run of
        // things): with the menu up, Back is the menu's back (SPM's
        // shape); the native side closes the menu at its top level.
        // Otherwise the system's own behaviour stands.
        if (mMenuOpen) {
            try {
                nativeMenuBack();
            } catch (Throwable ignored) {}
            return;
        }
        super.onBackPressed();
    }

    // TouchPadView.Out

    @Override
    public void changed(int buttons, float lx, float ly, float rx, float ry,
                        float sx, float sy, boolean swipeHeld) {
        try {
            nativeSetTouchState(buttons, lx, ly, rx, ry);
            nativeSetTouchSwipe(sx, sy, swipeHeld);
        } catch (Throwable ignored) {}
    }

    @Override
    public void menu() {
        try {
            nativeMenuButton();
        } catch (Throwable ignored) {}
    }

    @Override
    public void pointer(int phase, float x, float y, long ms) {
        try {
            nativeMenuPointer(phase, x, y, ms);
        } catch (Throwable ignored) {}
    }

    @Override
    public void editorClosed() {
        // Nothing to tell the native side: it closed the menu when it
        // asked for the editor, and the pad's settings are its own.
    }
}
