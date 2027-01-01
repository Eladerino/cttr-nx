/*
 * GPL-3.0. The tilt arithmetic is SPM's (MotionInput), written here without Android so that it can be tested on a computer.
 */
package org.cttrnx.test;

/** How far a phone held sideways is turned like a steering wheel, from its accelerometer. */
final class TiltSense {
    /* The turn that is a full push, by the Tilt to steer row: Off, Gentle, Normal, Quick. */
    private static final float[] FULL_DEG = {0f, 45f, 32f, 22f};
    private static final float DEAD_DEG = 4f;    // a slightly crooked grip does nothing
    private static final float MIN_IN_PLANE = 3f;  // m/s^2; less means the phone lies flat
    private static final float KEEP = 0.75f;     // of the last reading: evens out a shaking hand, about 60 ms behind it

    private float gx, gy;
    private boolean felt;

    void reset() { felt = false; }

    /**
     * One reading: `x`, `y` in the phone's own axes, `quarter` how the screen is turned (Surface.ROTATION_*: 0 to 3),
     * `mode` the row's value. -1 (turned left) to 1 (turned right).
     */
    float feel(float x, float y, int quarter, int mode) {
        if (felt) {
            gx = gx * KEEP + x * (1f - KEEP);
            gy = gy * KEEP + y * (1f - KEEP);
        } else {
            gx = x;
            gy = y;
            felt = true;
        }
        if (mode <= 0 || mode >= FULL_DEG.length) return 0f;
        float sx = gx, sy = gy;  // "up" in the screen's own axes, y up
        switch (quarter) {
            case 1: sx = -gy; sy = gx; break;
            case 2: sx = -gx; sy = -gy; break;
            case 3: sx = gy; sy = -gx; break;
            default: break;
        }
        if (Math.hypot(sx, sy) < MIN_IN_PLANE) return 0f;
        // Turning the phone clockwise moves "up" counter-clockwise on the screen.
        final float deg = (float) Math.toDegrees(Math.atan2(-sx, sy));
        final float past = Math.max(0f, Math.abs(deg) - DEAD_DEG);
        return Math.min(1f, past / (FULL_DEG[mode] - DEAD_DEG)) * Math.signum(deg);
    }
}
