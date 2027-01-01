/*
 * GPL-3.0. The shape (one table of settings the native menu owns and the app reads) is SPM's
 * TouchSettings; the settings are this port's.
 */
package org.cttrnx.test;

/**
 * The touch pad's settings, as the native menu keeps them in keys.ini. The names, their order, their first values and how many
 * each has are host/touch_settings.hpp's; scripts/test-android-touch.sh fails when the two differ.
 */
final class TouchSettings {
    static final int SIZE = 0, SWAP = 1, PRESS = 2, STICK = 3, STICK_SIZE = 4, FOLLOW = 5, HIDE = 6, SWIPE_SPEED = 7,
            TILT = 8, REACH = 9, DEAD = 10, CURVE = 11, SHAKE = 12, LOOK = 13, NAMES = 14, RACE = 15, GAS = 16, COUNT = 17;

    static final String[] KEY = {"touch_size", "touch_swap", "touch_press", "touch_stick", "touch_stick_size",
        "touch_follow", "touch_hide", "touch_swipe_speed", "touch_tilt", "touch_reach", "touch_dead", "touch_curve", "touch_shake",
        "touch_look", "touch_names", "touch_race", "touch_gas"};
    static final int[] START = {1, 0, 1, 0, 1, 1, 0, 1, 0, 1, 1, 1, 0, 2, 1, 1, 0};
    static final int[] STEPS = {4, 2, 2, 2, 4, 2, 2, 4, 4, 3, 3, 3, 4, 4, 2, 2, 3};

    /* STICK */
    static final int FLOATING = 0, FIXED = 1;
    /* GAS */
    static final int HOLD = 0, LOCK = 1, AUTOMATIC = 2;

    private final int[] values = START.clone();

    int get(int id) { return values[id]; }

    TouchSettings copy() {
        final TouchSettings t = new TouchSettings();
        System.arraycopy(values, 0, t.values, 0, COUNT);
        return t;
    }

    boolean on(int id) { return values[id] != 0; }

    void set(int id, int value) {
        values[id] = value < 0 || value >= STEPS[id] ? START[id] : value;
    }

    /** The menu's values, in order, from `at` on. True when any of them changed. */
    boolean load(int[] from, int at) {
        boolean moved = false;
        for (int i = 0; i < COUNT && at + i < from.length; ++i) {
            final int was = values[i];
            set(i, from[at + i]);
            moved |= values[i] != was;
        }
        return moved;
    }
}
