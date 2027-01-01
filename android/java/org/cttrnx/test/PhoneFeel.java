package org.cttrnx.test;

import android.app.Activity;
import android.content.Context;
import android.hardware.Sensor;
import android.hardware.SensorEvent;
import android.hardware.SensorEventListener;
import android.hardware.SensorManager;
import android.media.AudioAttributes;
import android.os.Handler;
import android.os.HandlerThread;
import android.os.VibrationEffect;
import android.os.Vibrator;
import android.view.Display;

/**
 * The phone as a controller you hold: it shakes when the game shakes the pad, and it can be turned
 * to steer. Both run on a thread of their own, so a slow vibrator never holds up a picture.
 */
final class PhoneFeel implements SensorEventListener {
    interface Tilted {
        void tilt(float turn);
        /** The phone was shaken: once for every shake. On this object's own thread. */
        void shaken();
    }

    private static final AudioAttributes GAME = new AudioAttributes.Builder()
        .setUsage(AudioAttributes.USAGE_GAME).setContentType(AudioAttributes.CONTENT_TYPE_SONIFICATION).build();
    /* A phone whose motor only runs flat out: below this the game's shake is left out. */
    private static final int ONE_SPEED_LEAST = 60;

    private final Activity activity;
    private final Tilted out;
    private final HandlerThread thread = new HandlerThread("phone-feel");
    private final Handler work;
    private final Vibrator vibrator;
    private final boolean graded;
    private final SensorManager sensors;
    private final Sensor accelerometer;
    private final TiltSense sense = new TiltSense();
    private final ShakeSense shake = new ShakeSense();
    private volatile int mode, shakeMode;
    private boolean listening;
    private float last;

    PhoneFeel(Activity activity, Tilted out) {
        this.activity = activity;
        this.out = out;
        thread.start();
        work = new Handler(thread.getLooper());
        vibrator = (Vibrator) activity.getSystemService(Context.VIBRATOR_SERVICE);
        graded = vibrator != null && vibrator.hasAmplitudeControl();
        sensors = (SensorManager) activity.getSystemService(Context.SENSOR_SERVICE);
        accelerometer = sensors != null ? sensors.getDefaultSensor(Sensor.TYPE_ACCELEROMETER) : null;
    }

    /** The game's shake: 1..255 for `ms`, or 0 to stop. Any thread. */
    void rumble(final int strength, final int ms) {
        if (vibrator == null) return;
        work.post(new Runnable() {
            @Override
            public void run() {
                try {
                    if (strength <= 0 || ms <= 0 || (!graded && strength < ONE_SPEED_LEAST)) vibrator.cancel();
                    else vibrator.vibrate(VibrationEffect.createOneShot(ms,
                            graded ? Math.min(255, strength) : VibrationEffect.DEFAULT_AMPLITUDE), GAME);
                } catch (RuntimeException ignored) {
                    // (a phone that refuses: the game plays the same without it)
                }
            }
        });
    }

    /** The Tilt to steer and Shake to clash rows' values, 0 while they have nothing to do (a menu, a controller, the app away). */
    void listen(int tiltMode, int shakes) {
        final boolean level = mode > 0 && tiltMode <= 0;
        mode = tiltMode;
        shakeMode = shakes;
        final boolean want = (tiltMode > 0 || shakes > 0) && accelerometer != null;
        if (level && want) {  // (the sensor stays on for shakes: the last turn must not)
            work.post(new Runnable() {
                @Override
                public void run() {
                    sense.reset();
                    report(0f);
                }
            });
        }
        if (want == listening) return;
        listening = want;
        if (want) {
            sensors.registerListener(this, accelerometer, SensorManager.SENSOR_DELAY_GAME, work);
        } else {
            sensors.unregisterListener(this);
            work.post(new Runnable() {
                @Override
                public void run() {
                    sense.reset();
                    shake.reset();
                    report(0f);
                }
            });
        }
    }

    void close() {
        listen(0, 0);
        rumble(0, 0);
        thread.quitSafely();
    }

    @Override
    public void onSensorChanged(SensorEvent e) {
        final int now = mode, shakes = shakeMode;
        if (shakes > 0 && shake.feel(e.values[0], e.values[1], e.values[2], e.timestamp / 1000000L, shakes)) out.shaken();
        if (now <= 0) return;  // (a reading that was on its way when it was switched off)
        final Display display = activity.getWindowManager().getDefaultDisplay();
        report(sense.feel(e.values[0], e.values[1], display.getRotation(), now));
    }

    private void report(float turn) {
        if (turn == last || (turn != 0f && Math.abs(turn - last) < 0.005f)) return;
        last = turn;
        out.tilt(turn);
    }

    @Override
    public void onAccuracyChanged(Sensor sensor, int accuracy) {}
}
