package org.cttrnx.test;

import android.app.Activity;
import android.content.Intent;
import android.content.res.ColorStateList;
import android.database.Cursor;
import android.graphics.Color;
import android.graphics.Typeface;
import android.graphics.drawable.GradientDrawable;
import android.net.Uri;
import android.os.Bundle;
import android.os.StatFs;
import android.provider.OpenableColumns;
import android.view.Gravity;
import android.view.View;
import android.view.WindowManager;
import android.widget.Button;
import android.widget.LinearLayout;
import android.widget.ProgressBar;
import android.widget.ScrollView;
import android.widget.TextView;

import java.io.File;
import java.io.FileOutputStream;
import java.io.InputStream;
import java.io.OutputStream;
import java.util.concurrent.ExecutorService;
import java.util.concurrent.Executors;

/**
 * The setup screen (work item 2, in-app import): the player's own disc
 * image in, a checked game folder out.
 *
 * The shape follows the sibling ports' setup screens (a document picker,
 * progress, plain errors), but the checking and installing is this port's
 * own extractor setup core (extractor/src/setup_core.cpp), reached
 * through the JNI bridge in android/jni_import.cpp: the same verify +
 * install pipeline the Switch first-run setup runs in-app. The picker
 * hands over a stream, not a path, and the core works on paths, so the
 * picked image is first copied into app storage (that copy is the one
 * slow step, and it happens once); the core then verifies the copy, and
 * only a verified image is installed into games/cttr_us.
 *
 * Nothing here trusts the picked file: a wrong file is an error message,
 * not a crash, and native failures come back as result codes with a
 * plain detail string (see jni_import.cpp's result table).
 *
 * Work item 3 dresses the screen in the port's own colours, the
 * quickmenu's palette (charcoal, amber, light text), so the Android
 * shell reads as the same port as the game's own menu and the sibling
 * ports' setup screens (SPM's launcher, Encore's SetupActivity: title,
 * status, pick, progress, error, done). The flow, the wording and the
 * checks are work item 2's, unchanged. Deliberately not adopted: SPM's
 * launcher destinations (Play/Settings/Help pages) - CTTR's setup is a
 * one-job screen like Encore's, and routes straight to the game.
 */
public class SetupActivity extends Activity {

    private static final int REQ_PICK_ISO = 1;

    // The setup core and the game live in libmain.so, the library the
    // game activity loads through SDL. Loading it here runs no game
    // code; it makes the bridge's native methods callable.
    static {
        System.loadLibrary("SDL2");
        System.loadLibrary("main");
    }

    /** The boot program the setup core verifies against. Calling it
     *  proves the bridge is loaded and linked before any file work. */
    private native String nativeSetupInfo();

    /** Verify isoPath and, only if it verifies, install into gameDir.
     *  Progress arrives on onNativeProgress. Result codes are
     *  jni_import.cpp's table: 0 installed, 1..8 the verify refusal,
     *  100 install failed, 101 the bridge itself failed; the detail
     *  for 100/101 (and any reader detail for a refusal) is
     *  nativeLastError(). */
    private native int nativeInstall(String isoPath, String gameDir);

    private native String nativeLastError();

    /** Progress lines from the native install, on its thread. */
    @SuppressWarnings("unused")
    public void onNativeProgress(final String line) {
        runOnUiThread(new Runnable() {
            @Override
            public void run() {
                setStatus(line);
            }
        });
    }

    /** The six files a set-up games/cttr_us holds, mirroring the
     *  installed() check in switch/first_run.cpp and the gate in
     *  android/android_entry.cpp. CttrActivity routes on the same set. */
    static boolean isInstalled(File gameDir) {
        return new File(gameDir, "disc.iso").isFile()
            && new File(new File(gameDir, "patched"), "SLUS_211.91").isFile()
            && new File(gameDir, "patches_run.txt").isFile()
            && new File(gameDir, "patches.txt").isFile()
            && new File(gameDir, "region.json").isFile()
            && new File(gameDir, "keys.ini").isFile();
    }

    private File mBaseDir;
    private File mGameDir;
    private TextView mStatus;
    private ProgressBar mProgress;
    private Button mPickButton;
    private Button mCancelButton;
    private volatile boolean mCancelled = false;
    private final ExecutorService mWork = Executors.newSingleThreadExecutor();
    private boolean mBusy = false;

    @Override
    protected void onCreate(Bundle savedInstanceState) {
        super.onCreate(savedInstanceState);

        mBaseDir = getExternalFilesDir(null);
        if (mBaseDir == null) mBaseDir = getFilesDir();
        mGameDir = new File(new File(mBaseDir, "games"), "cttr_us");

        // The port's own colours (the quickmenu's palette): charcoal
        // ground, amber for the title and the action, light text.
        final float density = getResources().getDisplayMetrics().density;
        final int ink = Color.rgb(24, 25, 31);
        final int amber = Color.rgb(232, 164, 60);
        final int paper = Color.rgb(232, 232, 238);
        final int faint = Color.rgb(158, 160, 172);

        LinearLayout root = new LinearLayout(this);
        root.setOrientation(LinearLayout.VERTICAL);
        root.setGravity(Gravity.CENTER_HORIZONTAL);
        root.setBackgroundColor(ink);
        int pad = (int) (28 * density);
        root.setPadding(pad, (int) (40 * density), pad, pad);

        TextView title = new TextView(this);
        title.setText("Crash Tag Team Racing");
        title.setTextSize(24);
        title.setTypeface(Typeface.DEFAULT_BOLD);
        title.setTextColor(amber);
        root.addView(title);

        TextView sub = new TextView(this);
        sub.setText("CTTR NX · setup");
        sub.setTextSize(13);
        sub.setTextColor(faint);
        LinearLayout.LayoutParams subLp = new LinearLayout.LayoutParams(
            LinearLayout.LayoutParams.WRAP_CONTENT, LinearLayout.LayoutParams.WRAP_CONTENT);
        subLp.topMargin = (int) (4 * density);
        root.addView(sub, subLp);

        mStatus = new TextView(this);
        mStatus.setTextSize(15);
        mStatus.setTextColor(paper);
        mStatus.setLineSpacing(0, 1.25f);
        LinearLayout.LayoutParams statusLp = new LinearLayout.LayoutParams(
            LinearLayout.LayoutParams.MATCH_PARENT, LinearLayout.LayoutParams.WRAP_CONTENT);
        statusLp.topMargin = (int) (28 * density);
        root.addView(mStatus, statusLp);

        mProgress = new ProgressBar(this, null, android.R.attr.progressBarStyleHorizontal);
        mProgress.setProgressTintList(ColorStateList.valueOf(amber));
        mProgress.setIndeterminateTintList(ColorStateList.valueOf(amber));
        mProgress.setVisibility(View.GONE);
        LinearLayout.LayoutParams progressLp = new LinearLayout.LayoutParams(
            LinearLayout.LayoutParams.MATCH_PARENT, LinearLayout.LayoutParams.WRAP_CONTENT);
        progressLp.topMargin = (int) (18 * density);
        root.addView(mProgress, progressLp);

        mPickButton = new Button(this);
        mPickButton.setText("Choose disc image");
        mPickButton.setTextColor(Color.rgb(26, 22, 14));
        mPickButton.setTextSize(15);
        mPickButton.setTypeface(Typeface.DEFAULT_BOLD);
        mPickButton.setAllCaps(false);
        GradientDrawable buttonShape = new GradientDrawable();
        buttonShape.setColor(amber);
        buttonShape.setCornerRadius(8 * density);
        mPickButton.setBackground(buttonShape);
        mPickButton.setPadding((int) (22 * density), (int) (12 * density),
            (int) (22 * density), (int) (12 * density));
        mPickButton.setOnClickListener(new View.OnClickListener() {
            @Override
            public void onClick(View v) {
                pickIso();
            }
        });
        LinearLayout.LayoutParams buttonLp = new LinearLayout.LayoutParams(
            LinearLayout.LayoutParams.WRAP_CONTENT, LinearLayout.LayoutParams.WRAP_CONTENT);
        buttonLp.topMargin = (int) (26 * density);
        root.addView(mPickButton, buttonLp);

        mCancelButton = new Button(this);
        mCancelButton.setText("Cancel");
        mCancelButton.setTextColor(paper);
        mCancelButton.setTextSize(15);
        mCancelButton.setAllCaps(false);
        mCancelButton.setBackgroundColor(Color.TRANSPARENT);
        mCancelButton.setVisibility(View.GONE);
        mCancelButton.setOnClickListener(new View.OnClickListener() {
            @Override
            public void onClick(View v) {
                mCancelled = true;
                mCancelButton.setEnabled(false);
            }
        });
        LinearLayout.LayoutParams cancelLp = new LinearLayout.LayoutParams(
            LinearLayout.LayoutParams.WRAP_CONTENT, LinearLayout.LayoutParams.WRAP_CONTENT);
        cancelLp.topMargin = (int) (10 * density);
        root.addView(mCancelButton, cancelLp);

        // On its side a phone is short: the page scrolls instead of losing
        // its button below the edge.
        ScrollView page = new ScrollView(this);
        page.setFillViewport(true);
        page.setBackgroundColor(ink);
        page.addView(root, new ScrollView.LayoutParams(
            ScrollView.LayoutParams.MATCH_PARENT, ScrollView.LayoutParams.WRAP_CONTENT));
        setContentView(page);

        // Prove the bridge before anything depends on it: if libmain.so
        // or the setup core failed to load, that is the error to show.
        String bootName;
        try {
            bootName = nativeSetupInfo();
        } catch (Throwable t) {
            setBusy(false);
            mPickButton.setEnabled(false);
            setStatus("The setup could not start: " + t + "\n\n"
                + "The game library did not load. Reinstalling the app is the fix to try.");
            return;
        }

        if (isInstalled(mGameDir)) {
            startGame();
            return;
        }
        setStatus("The game files are not set up yet.\n\n"
            + "Pick your own Crash Tag Team Racing (PS2, US, " + bootName + ") disc image. "
            + "It is copied into the app and checked before anything is installed; "
            + "your memory card file is never touched.");
    }

    /** Back while the copy runs would leave it working behind a closed
     *  screen; it asks for the cancel instead, and leaves once it is idle. */
    @Override
    public void onBackPressed() {
        if (mBusy) {
            mCancelled = true;
            return;
        }
        super.onBackPressed();
    }

    @Override
    protected void onDestroy() {
        mCancelled = true;
        mWork.shutdown();
        super.onDestroy();
    }

    private void startGame() {
        startActivity(new Intent(this, CttrActivity.class));
        finish();
    }

    private void pickIso() {
        Intent intent = new Intent(Intent.ACTION_OPEN_DOCUMENT);
        intent.addCategory(Intent.CATEGORY_OPENABLE);
        // A PS2 ISO has no useful MIME type; the setup core identifies
        // the file by its content, so any file may be picked and a
        // wrong one is refused with a reason.
        intent.setType("*/*");
        startActivityForResult(intent, REQ_PICK_ISO);
    }

    @Override
    protected void onActivityResult(int requestCode, int resultCode, Intent data) {
        super.onActivityResult(requestCode, resultCode, data);
        if (requestCode != REQ_PICK_ISO) return;
        if (resultCode != RESULT_OK || data == null || data.getData() == null) return;
        final Uri uri = data.getData();
        mCancelled = false;
        setBusy(true);
        mWork.execute(new Runnable() {
            @Override
            public void run() {
                copyThenInstall(uri);
            }
        });
    }

    // Runs on the work thread: copy the picked document into app
    // storage, then hand its path to the native setup.
    private void copyThenInstall(Uri uri) {
        long size = -1;
        String name = "the picked file";
        Cursor cursor = null;
        try {
            cursor = getContentResolver().query(uri,
                new String[]{OpenableColumns.DISPLAY_NAME, OpenableColumns.SIZE}, null, null, null);
            if (cursor != null && cursor.moveToFirst()) {
                int nameCol = cursor.getColumnIndex(OpenableColumns.DISPLAY_NAME);
                int sizeCol = cursor.getColumnIndex(OpenableColumns.SIZE);
                if (nameCol >= 0 && !cursor.isNull(nameCol)) name = cursor.getString(nameCol);
                if (sizeCol >= 0 && !cursor.isNull(sizeCol)) size = cursor.getLong(sizeCol);
            }
        } catch (Throwable ignored) {
            // The display fields are a courtesy; the copy below is the test.
        } finally {
            if (cursor != null) cursor.close();
        }

        // The image is copied in once: the copy itself becomes the
        // installed disc.iso when it has been checked. An unfinished copy
        // of an earlier try is cleared first, so its room counts too.
        File stagingDir = new File(mBaseDir, "cttr-setup");
        if (!stagingDir.isDirectory() && !stagingDir.mkdirs()) {
            fail("The app could not create its setup folder.");
            return;
        }
        final File staging = new File(stagingDir, "picked.iso");
        if (staging.exists() && !staging.delete()) {
            fail("An earlier setup copy could not be cleared away.");
            return;
        }
        if (size > 0) {
            long free = new StatFs(mBaseDir.getPath()).getAvailableBytes();
            long need = size + (64L << 20);
            if (free < need) {
                fail("Not enough free space for setup.\n\n"
                    + "Setting up needs about " + mb(need) + " free for its copy of the "
                    + "image; this device has " + mb(free) + " free. "
                    + "Free some space, then pick the image again.");
                return;
            }
        }

        showProgress("Copying " + name + "...", size > 0 ? 0 : -1);
        InputStream in = null;
        OutputStream out = null;
        try {
            in = getContentResolver().openInputStream(uri);
            if (in == null) throw new java.io.IOException("the file could not be opened");
            out = new FileOutputStream(staging);
            byte[] buffer = new byte[1 << 20];
            long done = 0;
            int n;
            int shown = -1;
            while (!mCancelled && (n = in.read(buffer)) != -1) {
                out.write(buffer, 0, n);
                done += n;
                int percent = size > 0 ? (int) (done * 100 / size) : 0;
                if (size > 0 && percent != shown) {  // a hundred updates, not one for every megabyte
                    shown = percent;
                    showProgress("Copying " + name + ": " + mb(done) + " / " + mb(size), percent);
                }
            }
            out.flush();
        } catch (Throwable t) {
            staging.delete();
            fail("The picked file could not be copied in: " + t.getMessage()
                + "\n\nNothing was installed. Pick the image again to retry.");
            return;
        } finally {
            try { if (out != null) out.close(); } catch (Throwable ignored) {}
            try { if (in != null) in.close(); } catch (Throwable ignored) {}
        }
        if (mCancelled) {
            staging.delete();
            fail("Setup was cancelled. Nothing was installed.\n\nPick the image again whenever you like.");
            return;
        }
        if (size > 0 && staging.length() != size) {
            staging.delete();
            fail("The copy came out the wrong size, so it was not used. Pick the image again.");
            return;
        }

        showProgress("Checking the disc...", -1);
        showCancel(false);  // the check and the last files take seconds, and are not left half done
        final int rc;
        try {
            rc = nativeInstall(staging.getAbsolutePath(), mGameDir.getAbsolutePath());
        } catch (Throwable t) {
            staging.delete();
            fail("The setup stopped unexpectedly: " + t
                + "\n\nNothing half-written was left behind. Pick the image again to retry.");
            return;
        }
        // The install moved the copy into the game folder; whatever is
        // still here was refused.
        staging.delete();

        if (rc == 0) {
            runOnUiThread(new Runnable() {
                @Override
                public void run() {
                    setStatus("Setup complete. Starting the game...");
                    startGame();
                }
            });
            return;
        }
        String detail = "";
        try {
            String err = nativeLastError();
            if (err != null && !err.isEmpty()) detail = "\n\n(" + err + ")";
        } catch (Throwable ignored) {}
        if (rc >= 1 && rc <= 8) {
            fail(verifyReason(rc) + detail + "\n\nNothing was installed. Pick another image to retry.");
        } else if (rc == 100) {
            fail("Setup failed while writing the game files: " + detail.trim()
                + "\n\nNothing half-written was left behind. Fix the problem, then pick the image again.");
        } else {
            fail("The setup could not run: " + detail.trim()
                + "\n\nNothing was installed. Pick the image again to retry.");
        }
    }

    // The verify refusal codes are VerifyOutcome's values (see
    // jni_import.cpp); the wording mirrors switch/first_run.cpp's.
    private static String verifyReason(int rc) {
        switch (rc) {
            case 1: return "That file cannot be read as a disc image.";
            case 2: return "That is not a PS2 game image.";
            case 3: return "That is the European disc. This build needs the US disc (SLUS-21191).";
            case 4: return "That is not Crash Tag Team Racing.";
            case 5: return "The game program cannot be read from that image.";
            case 6: return "That is not the US disc this build was made from.";
            case 7: return "The game fixes could not be applied to that image.";
            case 8: return "The result does not match this build.";
            default: return "That image cannot be used with this build.";
        }
    }

    private void showProgress(final String text, final int percent) {
        runOnUiThread(new Runnable() {
            @Override
            public void run() {
                setStatus(text);
                if (percent < 0) {
                    mProgress.setIndeterminate(true);
                } else {
                    mProgress.setIndeterminate(false);
                    mProgress.setProgress(percent);
                }
            }
        });
    }

    private void fail(final String message) {
        runOnUiThread(new Runnable() {
            @Override
            public void run() {
                setBusy(false);
                setStatus(message);
            }
        });
    }

    private void setBusy(boolean busy) {
        mBusy = busy;
        mPickButton.setEnabled(!busy);
        mPickButton.setAlpha(busy ? 0.45f : 1f);  // (the amber shape has no disabled state of its own)
        mProgress.setVisibility(busy ? View.VISIBLE : View.GONE);
        if (busy) mProgress.setIndeterminate(true);
        mCancelButton.setVisibility(busy ? View.VISIBLE : View.GONE);
        mCancelButton.setEnabled(busy);
        // The copy takes minutes: a screen that goes dark halfway looks like a crash.
        if (busy) getWindow().addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON);
        else getWindow().clearFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON);
    }

    private void showCancel(final boolean show) {
        runOnUiThread(new Runnable() {
            @Override
            public void run() {
                mCancelButton.setVisibility(show ? View.VISIBLE : View.GONE);
            }
        });
    }

    private void setStatus(String text) {
        mStatus.setText(text);
    }

    private static String mb(long bytes) {
        return (bytes >> 20) + " MB";
    }
}
