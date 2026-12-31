/*
 * GPL-3.0. The arithmetic is SPM's (ShakeSense), with one difference this game needs: clash and unclash are the same button, so one
 * shake of the phone, however long, is one press.
 */
package org.cttrnx.test;

/** When a moving phone is being shaken. No Android here, so it can be tested on a computer. */
final class ShakeSense {
    /** m/s^2 beyond gravity, by the Shake to clash row: Off, Light, Normal, Firm. A tap on the glass stays under 5. */
    private static final float[] NEEDS = {Float.MAX_VALUE, 8f, 13f, 20f};
    private static final float LOW_PASS = 0.15f;  // the share of each reading that enters gravity
    /** The phone has to have been still this long before the next shake counts. */
    static final long QUIET_MS = 350;

    private final float[] gravity = new float[3];
    private boolean settled, shaken;
    private long last;

    void reset() { settled = shaken = false; }

    /** One reading of the accelerometer. True once for every shake: as it starts. */
    boolean feel(float x, float y, float z, long now, int strength) {
        final float[] v = {x, y, z};
        if (!settled) {
            System.arraycopy(v, 0, gravity, 0, 3);
            settled = true;
            return false;
        }
        float sum = 0;
        for (int i = 0; i < 3; ++i) {
            gravity[i] += (v[i] - gravity[i]) * LOW_PASS;
            sum += (v[i] - gravity[i]) * (v[i] - gravity[i]);
        }
        final double jolt = Math.sqrt(sum);
        final float need = NEEDS[Math.max(0, Math.min(NEEDS.length - 1, strength))];
        // While a shake goes on it dips under the limit at each turn: half of it still counts as moving.
        if (shaken) {
            if (jolt > need / 2) last = now;
            else if (now - last > QUIET_MS) shaken = false;
            return false;
        }
        if (jolt <= need) return false;
        shaken = true;
        last = now;
        return true;
    }
}
