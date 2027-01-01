package org.cttrnx.test;

import android.app.Activity;
import android.app.AlertDialog;
import android.content.ActivityNotFoundException;
import android.content.Intent;
import android.net.Uri;
import android.widget.Toast;

import java.io.File;
import java.io.FileInputStream;
import java.io.FileOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.io.OutputStream;

/**
 * The memory card in and out of the app, through the system's own file picker (no storage permission).
 *
 * Out is a plain copy. In never touches the card in use: the game holds that one in memory and writes it back, so the picked file
 * is copied beside it, tested by the runtime's own card test, and takes its place as the game next starts (android_entry.cpp),
 * which keeps the old card under a name of its own.
 */
final class SaveFile {
    private static final long CARD_BYTES = 8650752;  // an 8 MB card with its error-check bytes

    private SaveFile() {}

    private static File gameDir(Activity a) {
        File base = a.getExternalFilesDir(null);
        if (base == null) base = a.getFilesDir();
        return new File(new File(base, "games"), "cttr_us");
    }

    static void pickPlace(Activity a, int request) {
        if (!new File(gameDir(a), "memcard.ps2").isFile()) {
            say(a, "There is no save yet");
            return;
        }
        final Intent i = new Intent(Intent.ACTION_CREATE_DOCUMENT).addCategory(Intent.CATEGORY_OPENABLE)
            .setType("application/octet-stream").putExtra(Intent.EXTRA_TITLE, "cttr-memcard.ps2");
        open(a, i, request);
    }

    static void pickCard(Activity a, int request) {
        open(a, new Intent(Intent.ACTION_OPEN_DOCUMENT).addCategory(Intent.CATEGORY_OPENABLE).setType("*/*"), request);
    }

    private static void open(Activity a, Intent i, int request) {
        try {
            a.startActivityForResult(i, request);
        } catch (ActivityNotFoundException e) {
            say(a, "This phone has no file picker");
        }
    }

    static void copyOut(final Activity a, final Uri to) {
        new Thread(new Runnable() {
            @Override
            public void run() {
                String told = "Save copied out";
                try (InputStream in = new FileInputStream(new File(gameDir(a), "memcard.ps2"));
                     OutputStream out = a.getContentResolver().openOutputStream(to, "w")) {
                    if (out == null) throw new IOException("the place cannot be written to");
                    if (copy(in, out, Long.MAX_VALUE) != CARD_BYTES) throw new IOException("the card file is not whole");
                } catch (IOException | RuntimeException e) {
                    told = "The save was not copied: " + e.getMessage();
                }
                say(a, told);
            }
        }, "save-out").start();
    }

    static void bringIn(final Activity a, final Uri from) {
        new Thread(new Runnable() {
            @Override
            public void run() {
                final File part = new File(gameDir(a), "memcard.brought.part"), ready = new File(gameDir(a), "memcard.brought.ps2");
                String problem;
                try {
                    try (InputStream in = a.getContentResolver().openInputStream(from); FileOutputStream out = new FileOutputStream(part)) {
                        if (in == null) throw new IOException("the file cannot be read");
                        copy(in, out, CARD_BYTES + 1);  // (one byte past a card is enough to know it is not one)
                        out.getFD().sync();
                    }
                    problem = CttrActivity.nativeCardProblem(part.getPath());
                    if (problem.isEmpty() && !part.renameTo(ready)) problem = "it could not be kept";
                } catch (IOException | RuntimeException e) {
                    problem = String.valueOf(e.getMessage());
                }
                if (!problem.isEmpty()) part.delete();
                final String why = problem;
                a.runOnUiThread(new Runnable() {
                    @Override
                    public void run() {
                        if (a.isFinishing()) return;
                        new AlertDialog.Builder(a)
                            .setTitle(why.isEmpty() ? "Save ready" : "This file was not used")
                            .setMessage(why.isEmpty()
                                ? "Quit the game and open it again to play on with it. Until then you are on your old save, which is kept."
                                : "It is not a PS2 memory card this game can use: " + why + ".")
                            .setPositiveButton("OK", null)
                            .show();
                    }
                });
            }
        }, "save-in").start();
    }

    private static long copy(InputStream in, OutputStream out, long most) throws IOException {
        final byte[] buffer = new byte[256 << 10];
        long done = 0;
        for (int n; done < most && (n = in.read(buffer, 0, (int) Math.min(buffer.length, most - done))) > 0; done += n) out.write(buffer, 0, n);
        return done;
    }

    private static void say(final Activity a, final String text) {
        a.runOnUiThread(new Runnable() {
            @Override
            public void run() {
                Toast.makeText(a, text, Toast.LENGTH_LONG).show();
            }
        });
    }
}
