package org.cttrnx.test;

import android.app.Activity;
import android.content.Intent;
import android.os.Bundle;
import android.os.Handler;
import android.os.Looper;
import android.os.Process;

import java.io.File;

/**
 * The menu's Restart the game, second half. It runs in a process of its own (the manifest's android:process), with nothing on the
 * screen: it waits until the game's process is gone, opens the game again and goes too.
 */
public class RestartActivity extends Activity {
    static final String PID = "pid";
    /** The game writes its card and closes its files well inside this. After it, the old process is ended from here. */
    private static final int LONGEST_MS = 5000, STEP_MS = 60;

    private final Handler ui = new Handler(Looper.getMainLooper());
    private int waited;

    @Override
    protected void onCreate(Bundle state) {
        super.onCreate(state);
        final int pid = getIntent().getIntExtra(PID, 0);
        ui.post(new Runnable() {
            @Override
            public void run() {
                final boolean there = pid > 0 && new File("/proc/" + pid).exists();
                if (there && waited < LONGEST_MS) {
                    waited += STEP_MS;
                    ui.postDelayed(this, STEP_MS);
                    return;
                }
                if (there) Process.killProcess(pid);
                startActivity(new Intent(RestartActivity.this, CttrActivity.class)
                    .addFlags(Intent.FLAG_ACTIVITY_NEW_TASK | Intent.FLAG_ACTIVITY_CLEAR_TASK | Intent.FLAG_ACTIVITY_NO_ANIMATION));
                finish();
            }
        });
    }
}
