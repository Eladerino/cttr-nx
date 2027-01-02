/*
 * GPL-3.0. What goes into the two zips of LogShare.java. No Android here, so it can be tested on a computer (TouchPadTest.java).
 */
package org.cttrnx.test;

import java.io.File;
import java.io.FileInputStream;
import java.io.FileOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.util.Arrays;
import java.util.zip.ZipEntry;
import java.util.zip.ZipOutputStream;

final class SharedZip {
    private static final String[] LOGS = {"stderr.log", "stdout.log", "stderr.1.log", "stdout.1.log", "stderr.2.log", "stdout.2.log"};
    private static final long FILE_MOST = 8 << 20;  // the end of a log that ran away
    private static final String RECORDING = "[0-9A-Fa-f]{16}_[0-9A-Fa-f]{4}\\.bin";
    private static final int[] RECORDING_BYTES = {4096, 16384};  // what a whole VU0 and a whole VU1 recording hold

    private SharedZip() {}

    /** The last three runs' logs, only the files named above: nothing of the game's goes along. False when there are none. */
    static boolean logs(File base, File zip) throws IOException {
        boolean any = false;
        try (ZipOutputStream out = new ZipOutputStream(new FileOutputStream(zip))) {
            for (String name : LOGS) {
                final File file = new File(base, name);
                if (!file.isFile() || file.length() == 0) continue;
                add(out, name, file, FILE_MOST);
                any = true;
            }
        }
        return any;
    }

    /**
     * The vector programs the runner recorded because the library lacks them, in the folders scripts/vu/library.py takes: vu1 and vu0. They
     * are pieces of the game itself, so they are never in the logs' zip. Half-written files stay out. Says how many there are.
     */
    static int recordings(File base, File zip) throws IOException {
        int count = 0;
        final File[] games = new File(base, "games").listFiles(File::isDirectory);
        try (ZipOutputStream out = new ZipOutputStream(new FileOutputStream(zip))) {
            if (games == null) return 0;
            Arrays.sort(games);
            for (File game : games) {
                for (int unit = 1; unit >= 0; --unit) {
                    final File[] files = new File(game, "vu" + unit).listFiles();
                    if (files == null) continue;
                    Arrays.sort(files);
                    for (File file : files) {
                        if (!file.isFile() || !file.getName().matches(RECORDING) || file.length() != RECORDING_BYTES[unit]) continue;
                        add(out, game.getName() + "/vu" + unit + "/" + file.getName(), file, FILE_MOST);
                        ++count;
                    }
                }
            }
        }
        return count;
    }

    private static void add(ZipOutputStream out, String name, File file, long most) throws IOException {
        final byte[] buffer = new byte[64 << 10];
        out.putNextEntry(new ZipEntry(name));
        try (InputStream in = new FileInputStream(file)) {
            long over = file.length() - most;
            while (over > 0) {
                final long skipped = in.skip(over);
                if (skipped <= 0) break;
                over -= skipped;
            }
            for (int n; (n = in.read(buffer)) > 0;) out.write(buffer, 0, n);
        }
        out.closeEntry();
    }
}
