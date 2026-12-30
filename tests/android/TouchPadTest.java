/*
 * GPL-3.0. The on-screen pad on a computer: scripts/test-android-touch.sh. The shape is SPM's PadModelTest.
 */
package org.cttrnx.test;

import java.util.ArrayList;
import java.util.HashMap;
import java.util.List;
import java.util.Map;

public final class TouchPadTest {
    private static int checks, failed;
    private static String where = "";

    private static void check(boolean ok, String what) {
        ++checks;
        if (ok) return;
        ++failed;
        System.out.println("FAIL " + what + " (" + where + ")");
    }

    private static final class Rig implements PadModel.Out, PadModel.Store {
        final Map<String, String> kept = new HashMap<>();
        final List<String> did = new ArrayList<>();
        final TouchSettings set = new TouchSettings();
        final float w, h, dp;
        PadModel pad;

        Rig(float[] s) {
            w = s[0];
            h = s[1];
            dp = s[2];
            start();
        }

        void start() {
            pad = new PadModel(this, this);
            pad.settings(set);
            pad.resize(w, h, dp, 0, 0);
        }

        Rig with(int id, int value) {
            set.set(id, value);
            pad.settings(set);
            return this;
        }

        @Override public void buzz() {}
        @Override public void menu() { did.add("menu"); }
        @Override public void pointer(int phase, float x, float y, long ms) { did.add("menu" + phase); }
        @Override public void editorClosed() { did.add("closed"); }
        @Override public String get(String key) { return kept.get(key); }
        @Override public void put(String key, String value) {
            if (value == null) kept.remove(key);
            else kept.put(key, value);
        }

        void down(int id, float x, float y) { pad.down(id, x, y, 1000); }
        void on(int id, int c) { down(id, pad.x(c), pad.y(c)); }
        void to(int id, float x, float y) { pad.move(id, x, y, 1000); }
        void up(int id) { pad.up(id, -999, -999, false, 1000); }
        void tap(int id, float x, float y) { down(id, x, y); pad.up(id, x, y, false, 1000); }
        void tool(int t) { tap(9, (pad.tool(t)[0] + pad.tool(t)[2]) / 2, (pad.tool(t)[1] + pad.tool(t)[3]) / 2); }
    }

    /* A phone (the Galaxy S25's shape), a 16:9 phone, a small phone, a tablet, a foldable's inside. */
    private static final float[][] SCREENS = {
        {2340, 1080, 2.8f}, {1920, 1080, 3f}, {1280, 720, 2f}, {2560, 1600, 2f}, {2176, 1812, 2.6f},
    };

    public static void main(String[] args) {
        if (args.length > 0 && args[0].equals("table")) {
            for (int i = 0; i < TouchSettings.COUNT; ++i)
                System.out.println(TouchSettings.KEY[i] + " " + TouchSettings.START[i] + " " + TouchSettings.STEPS[i]);
            return;
        }
        for (float[] s : SCREENS) {
            where = (int) s[0] + "x" + (int) s[1];
            layout(s);
            buttons(s);
            leftStick(s);
            camera(s);
            menu(s);
            editor(s);
            areaEditor(s);
        }
        where = "";
        tilt();
        settings();
        System.out.println("touch pad: " + checks + " checks, " + failed + " failed");
        System.exit(failed == 0 ? 0 : 1);
    }

    /** Every control on the screen, clear of the others, and hit at its middle: every size, either side. */
    private static void layout(float[] s) {
        for (int size = 0; size < 4; ++size)
            for (int swap = 0; swap < 2; ++swap)
                for (int right = 0; right < 2; ++right) {
                    final Rig r = new Rig(s).with(TouchSettings.SIZE, size).with(TouchSettings.SWAP, swap);
                    r.pad.setRightMode(right);
                    for (int c = 0; c < PadModel.COUNT; ++c) {
                        if (c == PadModel.RSTICK && right != PadModel.RIGHT_STICK) continue;
                        final String what = PadModel.ID[c] + " size " + size + " swap " + swap + " right " + right;
                        check(r.pad.x(c) - r.pad.halfW(c) >= 0 && r.pad.x(c) + r.pad.halfW(c) <= s[0]
                                && r.pad.y(c) - r.pad.halfH(c) >= 0 && r.pad.y(c) + r.pad.halfH(c) <= s[1], what + " on the screen");
                        for (int d = 0; d < c; ++d) {
                            if (d == PadModel.RSTICK && right != PadModel.RIGHT_STICK) continue;
                            final float gapX = Math.abs(r.pad.x(c) - r.pad.x(d)) - r.pad.halfW(c) - r.pad.halfW(d),
                                    gapY = Math.abs(r.pad.y(c) - r.pad.y(d)) - r.pad.halfH(c) - r.pad.halfH(d);
                            final double round = Math.hypot(r.pad.x(c) - r.pad.x(d), r.pad.y(c) - r.pad.y(d))
                                    - r.pad.halfW(c) - r.pad.halfW(d);
                            check(gapX >= 0 || gapY >= 0 || round >= 0, what + " clear of " + PadModel.ID[d]);
                        }
                        if (c == PadModel.STICK || c == PadModel.DPAD) continue;
                        r.on(1, c);
                        check(r.pad.held(c), what + " is hit at its middle");
                        r.up(1);
                    }
                }
    }

    private static void buttons(float[] s) {
        final Rig r = new Rig(s);
        r.on(1, PadModel.CROSSB);
        check(r.pad.buttons() == PadModel.CROSS, "Cross");
        r.on(2, PadModel.R1B);
        check(r.pad.buttons() == (PadModel.CROSS | PadModel.R1), "Cross and R1");
        r.to(1, r.pad.x(PadModel.SQUAREB), r.pad.y(PadModel.SQUAREB));
        check(r.pad.buttons() == (PadModel.SQUARE | PadModel.R1), "a slide from Cross to Square");
        r.up(1);
        r.up(2);
        check(r.pad.buttons() == 0, "let go");
        r.down(1, r.pad.x(PadModel.DPAD), r.pad.y(PadModel.DPAD) - r.pad.halfH(PadModel.DPAD) * 0.7f);
        check(r.pad.buttons() == PadModel.UP, "D-pad up");
        r.up(1);
        r.pad.showControls(false);
        for (int c = 0; c < PadModel.COUNT; ++c) check(r.pad.shown(c) == (c == PadModel.MENU), "away: only the menu button");
        r.tap(1, r.pad.x(PadModel.MENU), r.pad.y(PadModel.MENU));
        check(r.did.equals(java.util.Arrays.asList("menu")), "away: the menu button works");
    }

    private static void leftStick(float[] s) {
        final float x = s[0] * 0.3f, y = s[1] * 0.62f;
        final Rig r = new Rig(s);
        final float reach = r.pad.halfW(PadModel.STICK);
        r.down(1, x, y);
        check(r.pad.held(PadModel.STICK) && r.pad.stickX() == 0 && r.pad.stickY() == 0, "a thumb landing does not steer");
        r.to(1, x + reach / 2, y);
        check(Math.abs(r.pad.stickX() - 0.5f) < 0.01f, "half the way is half a push");
        r.to(1, x + reach * 3, y);
        check(r.pad.stickX() > 0.99f && r.pad.stickCentreX() > x + reach, "past the rim it is full, and the stick follows");
        r.up(1);
        check(r.pad.stickX() == 0, "let go, it rests");

        r.with(TouchSettings.FOLLOW, 0);
        r.down(1, x, y);
        r.to(1, x + reach * 3, y);
        check(Math.abs(r.pad.stickCentreX() - x) < 1, "without Follow it stays where it landed");
        r.up(1);

        r.with(TouchSettings.HIDE, 1);
        check(!r.pad.shown(PadModel.STICK), "hidden until touched");
        r.down(1, x, y);
        check(r.pad.shown(PadModel.STICK), "then drawn");
        r.up(1);

        r.with(TouchSettings.STICK, TouchSettings.FIXED);
        check(r.pad.shown(PadModel.STICK), "a fixed stick is always drawn");
        r.down(1, r.pad.x(PadModel.STICK) + reach * 0.8f, r.pad.y(PadModel.STICK));
        check(Math.abs(r.pad.stickX() - 0.8f) < 0.01f, "and is pushed from its own middle");
        r.on(2, PadModel.STICK);
        check(Math.abs(r.pad.stickX() - 0.8f) < 0.01f, "a second finger on it changes nothing");
        r.up(2);
        check(Math.abs(r.pad.stickX() - 0.8f) < 0.01f, "nor does its leaving");
        r.up(1);
        r.down(1, s[0] * 0.4f, s[1] * 0.5f);
        check(!r.pad.held(PadModel.STICK), "a fixed stick has no area");
        r.up(1);

        final Rig big = new Rig(s).with(TouchSettings.STICK_SIZE, 3);
        check(Math.abs(big.pad.halfW(PadModel.STICK) / reach - 1.4f) < 0.01f, "the stick's own size");
        check(big.pad.halfW(PadModel.CROSSB) == r.pad.halfW(PadModel.CROSSB), "is the stick's alone");

        final Rig left = new Rig(s).with(TouchSettings.SWAP, 1);
        left.down(1, s[0] - x, y);
        check(left.pad.held(PadModel.STICK), "swapped: the stick is on the right");
        left.up(1);
        left.down(1, s[0] * 0.45f, s[1] * 0.45f);
        check(left.pad.swipeHeld(), "swapped: the camera is on the left");
        left.up(1);
    }

    private static void camera(float[] s) {
        final Rig r = new Rig(s);
        r.down(1, s[0] * 0.55f, s[1] * 0.45f);
        check(r.pad.swipeHeld() && r.pad.buttons() == 0, "a swipe on the right");
        r.to(1, s[0] * 0.6f, s[1] * 0.45f);
        check(Math.abs(r.pad.swipePosX() - 0.6f) < 0.001f, "reports where the finger is");
        r.up(1);
        r.pad.setRightMode(PadModel.RIGHT_OFF);
        r.down(1, s[0] * 0.55f, s[1] * 0.45f);
        check(!r.pad.swipeHeld(), "Off: nothing");
        r.up(1);
        r.pad.setRightMode(PadModel.RIGHT_STICK);
        r.on(1, PadModel.RSTICK);
        r.to(1, r.pad.x(PadModel.RSTICK) - r.pad.halfW(PadModel.RSTICK), r.pad.y(PadModel.RSTICK));
        check(r.pad.rStickX() < -0.99f, "Stick: pushed left");
        r.up(1);
    }

    private static void menu(float[] s) {
        final Rig r = new Rig(s);
        r.on(1, PadModel.CROSSB);
        r.pad.setMenu(true);
        check(r.pad.buttons() == 0, "the menu coming up lets go of the pad");
        r.up(1);
        check(r.did.isEmpty(), "and the finger that was on it is spent");
        r.on(1, PadModel.CROSSB);
        r.on(2, PadModel.CIRCLEB);
        r.to(2, 5, 5);
        r.to(1, s[0] / 2, s[1] / 2);
        r.to(1, s[0] / 2, s[1] / 2);
        r.up(2);
        r.up(1);
        check(r.pad.buttons() == 0 && r.did.equals(java.util.Arrays.asList("menu0", "menu1", "menu2")), "the first finger is the menu's, wherever it lands");
        r.did.clear();
        r.on(1, PadModel.CROSSB);
        r.pad.setMenu(false);
        check(r.did.equals(java.util.Arrays.asList("menu0", "menu3")), "the menu going away takes its finger back");
        r.on(2, PadModel.CROSSB);
        check(r.pad.buttons() == PadModel.CROSS, "and the pad is back");
    }

    private static void editor(float[] s) {
        final Rig r = new Rig(s);
        r.pad.edit(PadModel.EDIT_LAYOUT);
        final float x = r.pad.x(PadModel.CROSSB), y = r.pad.y(PadModel.CROSSB), was = r.pad.halfW(PadModel.CROSSB);
        r.on(1, PadModel.CROSSB);
        r.to(1, x - 60, y - 40);
        r.up(1);
        r.tool(PadModel.T_BIGGER);
        check(Math.abs(r.pad.x(PadModel.CROSSB) - (x - 60)) < 1 && Math.abs(r.pad.halfW(PadModel.CROSSB) / was - 1.1f) < 0.01f, "moved and a step bigger");
        r.start();
        check(Math.abs(r.pad.x(PadModel.CROSSB) - (x - 60)) < 1 && Math.abs(r.pad.halfW(PadModel.CROSSB) / was - 1.1f) < 0.01f, "and kept");
        r.with(TouchSettings.SWAP, 1);
        check(Math.abs(r.pad.x(PadModel.CROSSB) - (x - 60)) < 1, "a moved button stays when the sides are swapped");
        r.with(TouchSettings.SWAP, 0);
        r.pad.edit(PadModel.EDIT_LAYOUT);
        r.tool(PadModel.T_RESET);
        check(r.kept.isEmpty() && Math.abs(r.pad.x(PadModel.CROSSB) - x) < 1, "Reset puts it back");
        r.tool(PadModel.T_DONE);
        check(r.pad.mode() == PadModel.PLAY && r.did.contains("closed"), "Done");
    }

    private static void areaEditor(float[] s) {
        for (int swap = 0; swap < 2; ++swap) {
            final Rig r = new Rig(s).with(TouchSettings.SWAP, swap);
            r.pad.edit(PadModel.EDIT_AREA);
            final float inner = swap == 0 ? r.pad.areaBox()[2] : r.pad.areaBox()[0];
            final float want = swap == 0 ? s[0] * 0.6f : s[0] * 0.4f;
            r.down(1, inner, s[1] * 0.7f);
            r.to(1, want, s[1] * 0.7f);
            r.up(1);
            check(Math.abs((swap == 0 ? r.pad.areaBox()[2] : r.pad.areaBox()[0]) - want) < 2, "the edge follows, swap " + swap);
            r.tool(PadModel.T_DONE);
            r.start();
            r.down(1, s[0] / 2, s[1] * 0.55f);
            check(r.pad.held(PadModel.STICK), "a wider area takes the middle, swap " + swap);
            r.up(1);
            r.pad.edit(PadModel.EDIT_AREA);
            r.tool(PadModel.T_RESET);
            r.tool(PadModel.T_DONE);
            check(r.kept.isEmpty(), "Reset forgets it, swap " + swap);
        }
    }

    /** The phone's axes, by hand: held with its left side down (ROTATION_90), "up" is its own +x. */
    private static float turned(double deg, int quarter, int mode) {
        final double a = Math.toRadians(deg), g = 9.81;
        final double sx = -Math.sin(a) * g, sy = Math.cos(a) * g;  // "up" on the screen after a clockwise turn
        float x = (float) sx, y = (float) sy;
        if (quarter == 1) { x = (float) sy; y = (float) -sx; }
        if (quarter == 3) { x = (float) -sy; y = (float) sx; }
        return new TiltSense().feel(x, y, quarter, mode);
    }

    private static void tilt() {
        for (int quarter = 1; quarter <= 3; quarter += 2) {
            check(turned(0, quarter, 2) == 0 && turned(3, quarter, 2) == 0, "held level, or nearly, it does nothing");
            check(turned(60, quarter, 2) == 1f, "turned right is right");
            check(turned(-60, quarter, 2) == -1f, "turned left is left");
            final float gentle = turned(15, quarter, 1), normal = turned(15, quarter, 2), quick = turned(15, quarter, 3);
            check(0 < gentle && gentle < normal && normal < quick && quick < 1, "Gentle, Normal, Quick");
            check(turned(30, quarter, 0) == 0, "Off");
        }
        check(new TiltSense().feel(0.5f, 0.5f, 1, 3) == 0, "a phone lying flat does nothing");
    }

    private static void settings() {
        final TouchSettings t = new TouchSettings();
        final int[] from = {1, 0, 80, 0, 3, 1, 0, 1, 2, 0, 1, 3, 9, 77};
        check(t.load(from, 4), "values read");
        check(t.get(TouchSettings.SIZE) == 3 && t.on(TouchSettings.SWAP) && t.get(TouchSettings.SWIPE_SPEED) == 3, "in their places");
        check(t.get(TouchSettings.TILT) == TouchSettings.START[TouchSettings.TILT], "one that is not a value is the first value");
        check(!t.load(from, 4), "the same again changes nothing");
    }
}
