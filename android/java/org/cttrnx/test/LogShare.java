/*
 * GPL-3.0. From SPM's LogShareProvider, itself JSRF Encore's with a zip in place of its two logs; written here for this port's files.
 */
package org.cttrnx.test;

import android.app.Activity;
import android.content.ActivityNotFoundException;
import android.content.ClipData;
import android.content.ContentProvider;
import android.content.ContentValues;
import android.content.Context;
import android.content.Intent;
import android.database.Cursor;
import android.database.MatrixCursor;
import android.net.Uri;
import android.os.ParcelFileDescriptor;
import android.provider.OpenableColumns;
import android.widget.Toast;

import java.io.File;
import java.io.FileInputStream;
import java.io.FileNotFoundException;
import java.io.FileOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.util.zip.ZipEntry;
import java.util.zip.ZipOutputStream;

/**
 * Share logs: the last three runs' logs in one zip, for the phone's share sheet. The provider answers for that one file and nothing
 * else, is not exported, and a share lets the receiver read only what it was handed.
 */
public final class LogShare extends ContentProvider {
    private static final String NAME = "cttr-logs.zip";
    private static final String[] LOGS = {"stderr.log", "stdout.log", "stderr.1.log", "stdout.1.log", "stderr.2.log", "stdout.2.log"};
    private static final long FILE_MOST = 8 << 20;  // the end of a log that ran away

    static void share(Activity activity) {
        try {
            if (!pack(activity)) {
                Toast.makeText(activity, "No logs yet", Toast.LENGTH_SHORT).show();
                return;
            }
            final Uri uri = new Uri.Builder().scheme("content").authority(activity.getPackageName() + ".logs").appendPath(NAME).build();
            final Intent send = new Intent(Intent.ACTION_SEND).setType("application/zip")
                .putExtra(Intent.EXTRA_STREAM, uri).addFlags(Intent.FLAG_GRANT_READ_URI_PERMISSION);
            send.setClipData(ClipData.newRawUri("logs", uri));
            activity.startActivity(Intent.createChooser(send, "Share logs"));
        } catch (IOException | ActivityNotFoundException e) {
            Toast.makeText(activity, "Could not share the logs: " + e.getMessage(), Toast.LENGTH_LONG).show();
        }
    }

    private static File zip(Context context) { return new File(context.getCacheDir(), NAME); }

    /** Only the files named above: nothing of the game's goes along. */
    private static boolean pack(Context context) throws IOException {
        File base = context.getExternalFilesDir(null);
        if (base == null) base = context.getFilesDir();
        boolean any = false;
        try (ZipOutputStream out = new ZipOutputStream(new FileOutputStream(zip(context)))) {
            final byte[] buffer = new byte[64 << 10];
            for (String name : LOGS) {
                final File file = new File(base, name);
                if (!file.isFile() || file.length() == 0) continue;
                out.putNextEntry(new ZipEntry(name));
                try (InputStream in = new FileInputStream(file)) {
                    long over = file.length() - FILE_MOST;
                    while (over > 0) {
                        final long skipped = in.skip(over);
                        if (skipped <= 0) break;
                        over -= skipped;
                    }
                    for (int n; (n = in.read(buffer)) > 0;) out.write(buffer, 0, n);
                }
                out.closeEntry();
                any = true;
            }
        }
        return any;
    }

    @Override
    public boolean onCreate() { return true; }

    @Override
    public ParcelFileDescriptor openFile(Uri uri, String mode) throws FileNotFoundException {
        final Context context = getContext();
        if (context == null || !"r".equals(mode) || !NAME.equals(uri.getLastPathSegment())) throw new FileNotFoundException(String.valueOf(uri));
        return ParcelFileDescriptor.open(zip(context), ParcelFileDescriptor.MODE_READ_ONLY);
    }

    /** The name and size, which share targets ask for. */
    @Override
    public Cursor query(Uri uri, String[] columns, String where, String[] args, String order) {
        final MatrixCursor c = new MatrixCursor(new String[] {OpenableColumns.DISPLAY_NAME, OpenableColumns.SIZE});
        if (getContext() != null) c.addRow(new Object[] {NAME, zip(getContext()).length()});
        return c;
    }

    @Override
    public String getType(Uri uri) { return "application/zip"; }
    @Override
    public Uri insert(Uri uri, ContentValues values) { return null; }
    @Override
    public int delete(Uri uri, String where, String[] args) { return 0; }
    @Override
    public int update(Uri uri, ContentValues values, String where, String[] args) { return 0; }
}
