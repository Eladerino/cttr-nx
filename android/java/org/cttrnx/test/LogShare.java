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
import java.io.FileNotFoundException;
import java.io.IOException;

/**
 * Two zips for the phone's share sheet: the last three runs' logs, and the vector programs the runner recorded for the next library.
 * They are apart because the recordings are pieces of the game and the logs are not (SharedZip.java says what goes in). The provider
 * answers for those two files and nothing else, is not exported, and a share lets the receiver read only what it was handed.
 */
public final class LogShare extends ContentProvider {
    private static final String LOGS = "cttr-logs.zip", RECORDINGS = "cttr-recordings.zip";

    static void share(Activity activity) { share(activity, LOGS, "Share logs", "No logs yet"); }

    static void shareRecordings(Activity activity) { share(activity, RECORDINGS, "Share recordings", "Nothing new was recorded"); }

    private static void share(Activity activity, String name, String title, String none) {
        try {
            File base = activity.getExternalFilesDir(null);
            if (base == null) base = activity.getFilesDir();
            final File zip = zip(activity, name);
            if (name.equals(LOGS) ? !SharedZip.logs(base, zip) : SharedZip.recordings(base, zip) == 0) {
                Toast.makeText(activity, none, Toast.LENGTH_SHORT).show();
                return;
            }
            final Uri uri = new Uri.Builder().scheme("content").authority(activity.getPackageName() + ".logs").appendPath(name).build();
            final Intent send = new Intent(Intent.ACTION_SEND).setType("application/zip")
                .putExtra(Intent.EXTRA_STREAM, uri).addFlags(Intent.FLAG_GRANT_READ_URI_PERMISSION);
            send.setClipData(ClipData.newRawUri(title, uri));
            activity.startActivity(Intent.createChooser(send, title));
        } catch (IOException | ActivityNotFoundException e) {
            Toast.makeText(activity, title + ": " + e.getMessage(), Toast.LENGTH_LONG).show();
        }
    }

    private static File zip(Context context, String name) { return new File(context.getCacheDir(), name); }

    /** The one of the two that `uri` asks for, or null. */
    private static String asked(Uri uri) {
        final String name = uri.getLastPathSegment();
        return LOGS.equals(name) ? LOGS : RECORDINGS.equals(name) ? RECORDINGS : null;
    }

    @Override
    public boolean onCreate() { return true; }

    @Override
    public ParcelFileDescriptor openFile(Uri uri, String mode) throws FileNotFoundException {
        final Context context = getContext();
        final String name = asked(uri);
        if (context == null || !"r".equals(mode) || name == null) throw new FileNotFoundException(String.valueOf(uri));
        return ParcelFileDescriptor.open(zip(context, name), ParcelFileDescriptor.MODE_READ_ONLY);
    }

    /** The name and size, which share targets ask for. */
    @Override
    public Cursor query(Uri uri, String[] columns, String where, String[] args, String order) {
        final MatrixCursor c = new MatrixCursor(new String[] {OpenableColumns.DISPLAY_NAME, OpenableColumns.SIZE});
        final String name = asked(uri);
        if (getContext() != null && name != null) c.addRow(new Object[] {name, zip(getContext(), name).length()});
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
