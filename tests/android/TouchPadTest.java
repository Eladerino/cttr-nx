/*
 * GPL-3.0. The on-screen pad on a computer: scripts/test-android-touch.sh. The shape is SPM's PadModelTest.
 */
package org.cttrnx.test;

import java.util.ArrayList;
import java.util.HashMap;
import java.util.List;
import java.util.Map;

public final class TouchPadTest {
    private static final long NOW = 1000;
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

        /** The race set, or back on foot. */
        Rig race() {
            tap(9, pad.x(PadModel.FLIP), pad.y(PadModel.FLIP));
            return this;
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
            raceSet(s);
            gas(s);
        }
        where = "";
        tilt();
        shake();
        settings();
        try {
            zips();
        } catch (java.io.IOException e) {
            check(false, "zips: " + e);
        }
        System.out.println("touch pad: " + checks + " checks, " + failed + " failed");
        System.exit(failed == 0 ? 0 : 1);
    }

    /** What Share logs and Share recordings hand out: the logs without a byte of the game, the recordings whole and nothing else. */
    private static void zips() throws java.io.IOException {
        final java.nio.file.Path base = java.nio.file.Files.createTempDirectory("zips");
        final java.io.File zip = base.resolve("out.zip").toFile();
        check(!SharedZip.logs(base.toFile(), zip) && SharedZip.recordings(base.toFile(), zip) == 0, "nothing there, nothing to share");
        final java.nio.file.Path vu1 = base.resolve("games/cttr_us/vu1"), vu0 = base.resolve("games/cttr_us/vu0");
        java.nio.file.Files.createDirectories(vu1);
        java.nio.file.Files.createDirectories(vu0);
        final byte[] whole = new byte[16384];
        for (int i = 0; i < whole.length; ++i) whole[i] = (byte) (i * 31);
        java.nio.file.Files.write(vu1.resolve("65204505F5610F0B_38C8.bin"), whole);
        java.nio.file.Files.write(vu0.resolve("65204505F5610F0B_0010.bin"), java.util.Arrays.copyOf(whole, 4096));
        java.nio.file.Files.write(vu1.resolve("7873E5EFA2C0C1B8_21F0.bin"), new byte[100]);  // half written
        java.nio.file.Files.write(vu1.resolve("notes.bin"), whole);
        java.nio.file.Files.write(base.resolve("games/cttr_us/memcard.ps2"), whole);
        java.nio.file.Files.write(base.resolve("stderr.log"), "now".getBytes());
        java.nio.file.Files.write(base.resolve("stderr.1.log"), "before".getBytes());
        java.nio.file.Files.write(base.resolve("config.txt"), "x".getBytes());
        check(SharedZip.recordings(base.toFile(), zip) == 2, "two whole recordings");
        check(names(zip).equals("[cttr_us/vu1/65204505F5610F0B_38C8.bin 16384, cttr_us/vu0/65204505F5610F0B_0010.bin 4096]"), "they alone: " + names(zip));
        check(SharedZip.logs(base.toFile(), zip) && names(zip).equals("[stderr.log 3, stderr.1.log 6]"), "the logs alone: " + names(zip));
    }

    private static String names(java.io.File zip) throws java.io.IOException {
        final List<String> all = new ArrayList<>();
        try (java.util.zip.ZipInputStream in = new java.util.zip.ZipInputStream(new java.io.FileInputStream(zip))) {
            for (java.util.zip.ZipEntry e; (e = in.getNextEntry()) != null;) all.add(e.getName() + " " + in.readAllBytes().length);
        }
        return all.toString();
    }

    /** Every control on the screen, clear of the others, and hit at its middle: every size, either side. */
    private static void layout(float[] s) {
        for (int size = 0; size < 4; ++size)
            for (int swap = 0; swap < 2; ++swap)
                for (int right = 0; right < 2; ++right) for (int race = 0; race < 2; ++race) {
                    final Rig r = new Rig(s).with(TouchSettings.SIZE, size).with(TouchSettings.SWAP, swap);
                    if (race == 1) r.race();
                    check(r.pad.race() == (race == 1), "the set");
                    r.pad.setRightMode(right);
                    for (int c = 0; c < PadModel.COUNT; ++c) {
                        if (c == PadModel.RSTICK && right != PadModel.RIGHT_STICK) continue;
                        final String what = PadModel.ID[c] + " size " + size + " swap " + swap + " right " + right + " race " + race;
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
                        if (c == PadModel.STICK || c == PadModel.DPAD || r.pad.hidden(c)) continue;
                        r.on(1, c);
                        check(r.pad.held(c), what + " is hit at its middle");
                        r.up(1);
                    }
                }
    }

    private static void buttons(float[] s) {
        final Rig r = new Rig(s);
        r.on(1, PadModel.CROSSB);
        check(r.pad.buttons(NOW) == PadModel.CROSS, "Cross");
        r.on(2, PadModel.R1B);
        check(r.pad.buttons(NOW) == (PadModel.CROSS | PadModel.R1), "Cross and R1");
        r.to(1, r.pad.x(PadModel.SQUAREB), r.pad.y(PadModel.SQUAREB));
        check(r.pad.buttons(NOW) == (PadModel.SQUARE | PadModel.R1), "a slide from Cross to Square");
        r.up(1);
        r.up(2);
        check(r.pad.buttons(NOW) == 0, "let go");
        r.down(1, r.pad.x(PadModel.DPAD), r.pad.y(PadModel.DPAD) - r.pad.halfH(PadModel.DPAD) * 0.7f);
        check(r.pad.buttons(NOW) == PadModel.UP, "D-pad up");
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
        check(r.pad.swipeHeld() && r.pad.buttons(NOW) == 0, "a swipe on the right");
        r.to(1, s[0] * 0.6f, s[1] * 0.40f);
        check(Math.abs(r.pad.swipePosX() - s[0] * 0.05f / s[1]) < 0.001f && Math.abs(r.pad.swipePosY() + 0.05f) < 0.001f, "reports how far the finger went, in screen heights both ways");
        check(!r.pad.held(PadModel.STICK) && !r.pad.held(PadModel.RSTICK), "and holds no stick");
        r.up(1);
        check(!r.pad.swipeHeld(), "lifted");

        // All the glass: whatever is under no button and not in the stick's area turns the camera, and nothing else does.
        int camera = 0, stick = 0, left = 0;
        for (int gx = 1; gx < 40; ++gx)
            for (int gy = 1; gy < 20; ++gy) {
                final float x = s[0] * gx / 40f, y = s[1] * gy / 20f;
                r.down(1, x, y);
                boolean control = r.pad.held(PadModel.STICK);
                if (control) ++stick;
                for (int c = 0; c < PadModel.COUNT; ++c) {
                    if (c == PadModel.STICK || c == PadModel.RSTICK || !r.pad.shown(c)) continue;
                    final float rx = Math.max(r.pad.halfW(c) * PadModel.HIT_GROW, PadModel.HIT_LEAST_DP * r.dp), ry = Math.max(r.pad.halfH(c) * PadModel.HIT_GROW, PadModel.HIT_LEAST_DP * r.dp);
                    if (Math.hypot((x - r.pad.x(c)) / rx, (y - r.pad.y(c)) / ry) <= 1.0) control = true;
                }
                check(r.pad.swipeHeld() != control, "the camera or a control, never neither: " + gx + "," + gy);
                if (r.pad.swipeHeld()) {
                    ++camera;
                    if (x < s[0] / 2f) ++left;
                }
                r.up(1);
            }
        check(camera > 0 && left > 0 && stick > 0, "both sides of the screen have some: " + camera + ", " + left + " on the left, the stick " + stick);

        // The stick's area stays the stick's, a second finger there too.
        r.down(1, s[0] * 0.3f, s[1] * 0.62f);
        check(r.pad.held(PadModel.STICK) && !r.pad.swipeHeld(), "the stick");
        r.down(2, s[0] * 0.36f, s[1] * 0.40f);
        check(!r.pad.swipeHeld(), "a second finger by it turns nothing");
        r.down(3, s[0] * 0.5f, s[1] * 0.3f);
        check(r.pad.swipeHeld() && r.pad.held(PadModel.STICK), "walking and looking at once");
        // The newest finger turns; an older one that rests or trembles does not, and has it back when the newer one lifts.
        final float at = r.pad.swipePosX();
        r.down(4, s[0] * 0.55f, s[1] * 0.45f);
        r.to(3, s[0] * 0.52f, s[1] * 0.3f);
        check(r.pad.swipePosX() == at, "the older finger waits");
        r.to(4, s[0] * 0.6f, s[1] * 0.45f);
        check(Math.abs(r.pad.swipePosX() - at - s[0] * 0.05f / s[1]) < 0.001f, "the newest turns, with no jump from the one before");
        r.up(4);
        check(r.pad.swipeHeld(), "the older one has it again");
        r.to(3, s[0] * 0.51f, s[1] * 0.3f);
        check(Math.abs(r.pad.swipePosX() - at - s[0] * 0.04f / s[1]) < 0.001f, "from where it is now");
        r.up(3);
        r.up(2);
        r.up(1);
        check(!r.pad.swipeHeld(), "all lifted");
        r.pad.setRightMode(PadModel.RIGHT_OFF);
        r.down(1, s[0] * 0.55f, s[1] * 0.45f);
        check(!r.pad.swipeHeld(), "Off: nothing");
        r.up(1);
        r.pad.setRightMode(PadModel.RIGHT_STICK);
        r.on(1, PadModel.RSTICK);
        r.to(1, r.pad.x(PadModel.RSTICK) - r.pad.halfW(PadModel.RSTICK), r.pad.y(PadModel.RSTICK));
        check(r.pad.rStickX() < -0.99f, "Stick: pushed left");
        r.up(1);
        r.down(1, s[0] * 0.55f, s[1] * 0.45f);
        check(r.pad.held(PadModel.RSTICK) && Math.abs(r.pad.rStickX()) < 0.01f && Math.abs(r.pad.rStickCentreX() - s[0] * 0.55f) < s[1] * 0.2f, "a stick starts where the thumb lands");
        r.to(1, s[0] * 0.55f + s[1] * 0.3f, s[1] * 0.45f);
        check(r.pad.rStickX() > 0.99f, "and is pushed from there");
        r.up(1);
        check(r.pad.rStickCentreX() == r.pad.x(PadModel.RSTICK), "and goes back to its place");
    }

    private static void menu(float[] s) {
        final Rig r = new Rig(s);
        r.on(1, PadModel.CROSSB);
        r.pad.setMenu(true);
        check(r.pad.buttons(NOW) == 0, "the menu coming up lets go of the pad");
        r.up(1);
        check(r.did.isEmpty(), "and the finger that was on it is spent");
        r.on(1, PadModel.CROSSB);
        r.on(2, PadModel.CIRCLEB);
        r.to(2, 5, 5);
        r.to(1, s[0] / 2, s[1] / 2);
        r.to(1, s[0] / 2, s[1] / 2);
        r.up(2);
        r.up(1);
        check(r.pad.buttons(NOW) == 0 && r.did.equals(java.util.Arrays.asList("menu0", "menu1", "menu2")), "the first finger is the menu's, wherever it lands");
        r.did.clear();
        r.on(1, PadModel.CROSSB);
        r.pad.setMenu(false);
        check(r.did.equals(java.util.Arrays.asList("menu0", "menu3")), "the menu going away takes its finger back");
        r.on(2, PadModel.CROSSB);
        check(r.pad.buttons(NOW) == PadModel.CROSS, "and the pad is back");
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

    /** Two sets of buttons, each with its own places. */
    private static void raceSet(float[] s) {
        final Rig r = new Rig(s);
        check(!r.pad.shown(PadModel.L3B) && !r.pad.shown(PadModel.R3B) && r.pad.shown(PadModel.L1B), "on foot: what the game never asks for is away");
        final float foot = r.pad.x(PadModel.CROSSB), menu = r.pad.x(PadModel.MENU);
        r.race();
        check(r.pad.race() && !r.pad.shown(PadModel.DPAD) && r.pad.shown(PadModel.R1B) && r.pad.x(PadModel.MENU) == menu, "the race set");
        check(r.pad.halfW(PadModel.CROSSB) > r.pad.halfW(PadModel.CIRCLEB) * 1.3f, "its gas is a pedal");
        r.pad.edit(PadModel.EDIT_LAYOUT);
        r.on(1, PadModel.CROSSB);
        r.to(1, r.pad.x(PadModel.CROSSB) - 50, r.pad.y(PadModel.CROSSB));
        r.up(1);
        r.on(1, PadModel.DPAD);
        r.up(1);
        r.tool(PadModel.T_HIDE);
        final float moved = r.pad.x(PadModel.CROSSB);
        r.tool(PadModel.T_OTHER);
        check(!r.pad.race() && Math.abs(r.pad.x(PadModel.CROSSB) - foot) < 1, "moving one set leaves the other");
        r.tool(PadModel.T_DONE);
        r.start();
        r.race();
        check(Math.abs(r.pad.x(PadModel.CROSSB) - moved) < 1 && r.pad.shown(PadModel.DPAD), "a move and a button brought back are kept");
        r.pad.resetLayouts();
        check(r.kept.isEmpty() && r.pad.race() && !r.pad.shown(PadModel.DPAD), "Reset touch controls forgets both");
        r.with(TouchSettings.RACE, 0);
        check(!r.pad.race() && !r.pad.shown(PadModel.FLIP), "Race buttons off: one set");
        r.tap(1, r.pad.x(PadModel.FLIP), r.pad.y(PadModel.FLIP));
        check(!r.pad.race(), "and no way to the other");
    }

    /** What the race set's gas does by itself. */
    private static void gas(float[] s) {
        final Rig r = new Rig(s).race();
        final float gx = r.pad.x(PadModel.CROSSB), gy = r.pad.y(PadModel.CROSSB);
        r.pad.down(1, gx, gy, 1000);
        r.to(1, r.pad.x(PadModel.CIRCLEB), r.pad.y(PadModel.CIRCLEB));
        check(r.pad.buttons(NOW) == (PadModel.CROSS | PadModel.CIRCLE), "a thumb that rolls from the gas to the item keeps driving");
        r.to(1, r.pad.x(PadModel.SQUAREB), r.pad.y(PadModel.SQUAREB));
        check(r.pad.buttons(NOW) == PadModel.SQUARE, "to the brake, it brakes");
        r.up(1);
        check(r.pad.buttons(NOW) == 0, "Hold: let go");

        r.with(TouchSettings.GAS, TouchSettings.LOCK);
        r.pad.down(1, gx, gy, 3000);
        r.pad.up(1, gx, gy, false, 3080);
        check(r.pad.buttons(NOW) == 0, "Lock: one tap is a tap");
        r.pad.down(1, gx, gy, 3200);
        r.pad.up(1, gx, gy, false, 3290);
        check(r.pad.buttons(NOW) == PadModel.CROSS, "two leave it down");
        r.on(2, PadModel.SQUAREB);
        check(r.pad.buttons(NOW) == PadModel.SQUARE, "but not against the brake");
        r.up(2);
        check(r.pad.buttons(NOW) == PadModel.CROSS, "and on again after it");
        r.pad.down(1, gx, gy, 5000);
        r.pad.up(1, gx, gy, false, 5080);
        check(r.pad.buttons(NOW) == 0, "a tap lets it go");

        r.with(TouchSettings.GAS, TouchSettings.AUTOMATIC);
        check(r.pad.buttons(NOW) == PadModel.CROSS && r.pad.gasOn(), "Automatic: it drives");
        r.pad.setMenu(true);
        check(r.pad.buttons(NOW) == 0, "not in the menu");
        r.pad.setMenu(false);
        check(r.pad.buttons(NOW) == PadModel.CROSS, "and on after it");
        r.pad.down(1, gx, gy, 9000);
        r.pad.up(1, gx, gy, false, 9050);
        check(r.pad.buttons(NOW) == 0, "a tap stops it");
        r.race();
        check(r.pad.buttons(NOW) == 0, "on foot nothing is held");
        r.race();
        check(r.pad.buttons(NOW) == PadModel.CROSS, "back in the car it drives");
        r.pad.showControls(false);
        check(r.pad.buttons(NOW) == 0, "with a controller in use the screen drives nothing");
        r.pad.showControls(true);
        r.race();

        r.pad.shaken(20000);
        check(r.pad.buttons(20050) == PadModel.TRIANGLE && r.pad.buttons(20000 + PadModel.SHAKE_MS) == 0, "a shake is a short Triangle");
        for (int reach = 0; reach < 3; ++reach) {
            r.with(TouchSettings.REACH, reach);
            r.down(1, s[0] * 0.3f, s[1] * 0.62f);
            r.to(1, s[0] * 0.3f + r.pad.halfW(PadModel.STICK) * 0.325f, s[1] * 0.62f);
            check(Math.abs(r.pad.stickX() - (reach == 0 ? 0.5f : reach == 1 ? 0.325f : 0.232f)) < 0.02f, "Push distance " + reach);
            r.up(1);
        }
    }

    private static void shake() {
        final ShakeSense sense = new ShakeSense();
        int times = 0;
        long now = 0;
        for (; now < 1000; now += 20) if (sense.feel(0, 9.8f, 0, now, 2)) ++times;
        check(times == 0, "a still phone is not shaken");
        for (; now < 1600; now += 20) if (sense.feel((now / 60) % 2 == 0 ? 22 : -22, 9.8f, 0, now, 2)) ++times;
        check(times == 1, "one shake is one, however long");
        for (; now < 3000; now += 20) if (sense.feel(0, 9.8f, 0, now, 2)) ++times;
        for (; now < 3300; now += 20) if (sense.feel((now / 60) % 2 == 0 ? 22 : -22, 9.8f, 0, now, 2)) ++times;
        check(times == 2, "and the next is another");
        final ShakeSense firm = new ShakeSense(), off = new ShakeSense();
        times = 0;
        for (now = 0; now < 1000; now += 20) {
            final float x = now < 200 ? 0 : (now / 60) % 2 == 0 ? 12 : -12;
            if (firm.feel(x, 9.8f, 0, now, 3)) ++times;
            if (off.feel(x * 9, 9.8f, 0, now, 0)) ++times;
        }
        check(times == 0, "Firm lets a light one pass, Off all of them");
    }

    private static void settings() {
        final TouchSettings t = new TouchSettings();
        final int[] from = {1, 0, 80, 0, 3, 1, 0, 1, 2, 0, 1, 3, 9, 0, 1, 2, 3, 1, 0, 1, 2, 77};
        check(t.load(from, 4), "values read");
        check(t.get(TouchSettings.SIZE) == 3 && t.on(TouchSettings.SWAP) && t.get(TouchSettings.SWIPE_SPEED) == 3, "in their places");
        check(t.get(TouchSettings.TILT) == TouchSettings.START[TouchSettings.TILT], "one that is not a value is the first value");
        check(t.get(TouchSettings.GAS) == TouchSettings.AUTOMATIC && t.get(TouchSettings.SHAKE) == 3, "and the last ones");
        check(!t.load(from, 4), "the same again changes nothing");
    }
}
