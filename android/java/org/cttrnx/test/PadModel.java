/*
 * GPL-3.0. The layout editor (its tools, its per-orientation layout, hiding) and the floating
 * joystick with its area are Dan's design, from Phantom Tracks' on-screen controls (DsPad.java),
 * used with his leave and credited in the README. Sliding between buttons, the hit areas and the
 * pinch are JSRF Encore's (TouchPadView.java). SPM combined the two into this model/view shape;
 * this is the same shape written for CTTR's PlayStation pad, with the differences that pad
 * forces: a real D-pad beside the stick (CTTR reads both), PlayStation glyphs, and a right side
 * that is a swipe or a second stick.
 */
package org.cttrnx.test;

/**
 * The on-screen PlayStation pad: where every control is, what each finger is on, what that holds
 * down, and the two editors. No Android here, so the arithmetic can be tested on a computer;
 * TouchPadView draws it and feeds it.
 *
 * <p>Every button is a control of its own: it has its own place, its own size (half to two and a
 * half times) and can be hidden, except the menu button, which can only be moved and sized. The
 * left stick floats: a thumb landing in its area starts it where it lands. In Swipe mode all the
 * other glass is the camera's: a finger that lands on no button and not in the stick's area turns
 * it by its travel, and nothing is drawn. In Stick mode the right stick starts where a thumb lands
 * on the screen's right side, and glass that is no control's goes nowhere. While the game's menu is up the whole pad stands aside and the first finger down is the menu's
 * ({@link Out#pointer}).
 *
 * <p>There are two sets of buttons, one for going on foot and one for driving, each with places of its own; a small button beside
 * Start turns from one to the other (the menu's Race buttons row). On the race set Cross is a pedal that can stay down by itself.
 *
 * <p>Buttons are reported in the host's own mask (host/window.cpp's Button bits), because the
 * pad's glyphs are the PS2 buttons themselves: the native seam merges this mask into the pad
 * poll unchanged, so the touch pad resolves through the normal pad path like SPM's does.
 */
final class PadModel {
    /** What the pad does besides holding buttons. */
    interface Out {
        void buzz();
        void menu();
        /** The menu's finger while the game's menu is up: DOWN, MOVE, UP or CANCEL, as fractions of the screen, and when. */
        void pointer(int phase, float x, float y, long ms);
        /** An editor's Done. */
        void editorClosed();
    }

    /** Where layouts are kept (SharedPreferences "touch_layout"); null removes. */
    interface Store {
        String get(String key);
        void put(String key, String value);
    }

    /* host/window.cpp's Button bits (kSelect = 1<<0 .. kSquare = 1<<15). */
    static final int SELECT = 1 << 0, L3 = 1 << 1, R3 = 1 << 2, START = 1 << 3,
            UP = 1 << 4, RIGHT = 1 << 5, DOWN = 1 << 6, LEFT = 1 << 7,
            L2 = 1 << 8, R2 = 1 << 9, L1 = 1 << 10, R1 = 1 << 11,
            TRIANGLE = 1 << 12, CIRCLE = 1 << 13, CROSS = 1 << 14, SQUARE = 1 << 15;

    static final int STICK = 0, DPAD = 1, CROSSB = 2, CIRCLEB = 3, SQUAREB = 4, TRIANGLEB = 5,
            L1B = 6, R1B = 7, L2B = 8, R2B = 9, L3B = 10, R3B = 11, RSTICK = 12,
            SELECTB = 13, STARTB = 14, MENU = 15, FLIP = 16, COUNT = 17;
    static final String[] ID = {"stick", "dpad", "cross", "circle", "square", "triangle", "l1", "r1",
            "l2", "r2", "l3", "r3", "rstick", "select", "start", "menu", "flip"};
    private static final int[] BITS = {0, 0, CROSS, CIRCLE, SQUARE, TRIANGLE, L1, R1, L2, R2, L3, R3, 0, SELECT, START, 0, 0};

    /* What the Touch camera row says (host/keymap.hpp's touch_right, published by the native side). */
    static final int RIGHT_SWIPE = 0, RIGHT_STICK = 1, RIGHT_OFF = 2;

    /*
     * Where each starts: how far from its side (0 left, 1 right, 2 the middle, 3 the middle but
     * unmoved by any side swap; every one grows with the Button size row) and from the bottom, its half width and half height. In units: the
     * screen's height, or UNIT_MAX_DP where that is less, so a tablet's buttons stay by the thumbs.
     */
    private static final float[][] HOME = {
        {0, .300f, .270f, .150f, .150f},  // stick (its home; it floats from its area)
        {0, .155f, .515f, .105f, .105f},  // d-pad
        {1, .230f, .235f, .088f, .088f},  // cross, the cluster's bottom
        {1, .105f, .360f, .088f, .088f},  // circle, its right
        {1, .355f, .360f, .088f, .088f},  // square, its left
        {1, .230f, .485f, .088f, .088f},  // triangle, its top
        {0, .150f, .800f, .095f, .048f},  // L1
        {1, .150f, .800f, .095f, .048f},  // R1
        {0, .150f, .905f, .095f, .048f},  // L2
        {1, .150f, .905f, .095f, .048f},  // R2
        {0, .505f, .170f, .052f, .052f},  // L3
        {1, .440f, .175f, .052f, .052f},  // R3
        {1, .600f, .240f, .120f, .120f},  // right stick (Stick mode only)
        {3, -.135f, .070f, .062f, .036f}, // select
        {3, .135f, .070f, .062f, .036f},  // start
        {3, 0f, .070f, .055f, .036f},     // menu
        {3, .270f, .070f, .062f, .036f},  // from one set of buttons to the other
    };
    /*
     * The race set: Cross and Square are the gas and the brake, as large as pedals, under the right thumb, and what a driver
     * reaches for now and then stands round them. The rest keeps its foot place, for a player who brings it back in the editor.
     */
    private static final float[][] RACE_HOME = HOME.clone();
    static {
        RACE_HOME[CROSSB] = new float[] {1, .150f, .260f, .130f, .145f};
        RACE_HOME[SQUAREB] = new float[] {1, .395f, .225f, .100f, .105f};
        RACE_HOME[CIRCLEB] = new float[] {1, .150f, .505f, .088f, .088f};
        RACE_HOME[TRIANGLEB] = new float[] {1, .350f, .440f, .088f, .088f};
        RACE_HOME[R1B] = new float[] {1, .150f, .662f, .095f, .055f};
        RACE_HOME[R3B] = new float[] {1, .600f, .560f, .052f, .052f};
        RACE_HOME[RSTICK] = new float[] {1, .625f, .300f, .120f, .120f};
    }
    /* What the game never asks for on that set stays off the screen until the player brings it back in the editor. */
    private static final int AWAY_ON_FOOT = 1 << L3B | 1 << R3B,
            AWAY_IN_RACE = 1 << DPAD | 1 << L1B | 1 << L2B | 1 << R2B | 1 << L3B | 1 << R3B;
    /* Two presses of the gas this close are the Gas row's two quick taps; a press no longer than TAP_MS is a tap. */
    private static final long TWICE_MS = 320, TAP_MS = 260;
    /* How long a shake of the phone holds Triangle: several of the game's looks at the pad. */
    static final long SHAKE_MS = 130;
    static final float UNIT_MAX_DP = 440f;

    /* A thumb lands off-centre: what it can hit is larger than what is drawn, and never under 24 dp. */
    static final float HIT_GROW = 1.3f, HIT_LEAST_DP = 24f;
    /* The stick's area until the player sets one: this much of the width, below this share of the height. */
    static final float AREA_WIDE = 0.42f, AREA_TOP = 0.3f;

    /* The Push distance row: Short, Normal, Long, of the drawn stick's half width. */
    static final float[] REACH = {0.65f, 1f, 1.4f};

    /* The Button size and Stick size rows: Small, Normal, Large, Largest. */
    static final float[] SIZE = {0.85f, 1f, 1.1f, 1.2f};
    static final float[] STICK_SIZE = {0.8f, 1f, 1.2f, 1.4f};

    /* The editors' buttons. */
    static final int T_SMALLER = 0, T_BIGGER = 1, T_HIDE = 2, T_OTHER = 3, T_RESET = 4, T_DONE = 5, TOOLS = 6;
    /* What the menu's finger did (android_touch::Pointer::Phase). */
    static final int PRESS = 0, MOVE = 1, LIFT = 2, CANCEL = 3;
    static final int PLAY = 0, EDIT_LAYOUT = 1, EDIT_AREA = 2;

    private static final int FREE = -1, ON_STICK = -2, ON_RSTICK = -3, ON_SWIPE = -4, ON_DPAD = -5, GLASS = -6, SLID = -7;
    private static final int MAX_FINGERS = 12;

    private final Out out;
    private final Store store;
    private float w = 1, h = 1, dp = 1, inL, inR, unit = 1;
    private boolean controls = true;
    private boolean menuUp;
    private int menuFinger = -1;
    private int rightMode = RIGHT_SWIPE;
    private TouchSettings set = new TouchSettings();
    private int mode = PLAY;

    private final float[] cx = new float[COUNT], cy = new float[COUNT], scale = new float[COUNT];
    private final boolean[] hidden = new boolean[COUNT];

    private boolean race;        // the race set is up
    private boolean gasOn;       // the gas stays down by itself (the Gas row)
    private long gasDownAt, shakenAt = Long.MIN_VALUE / 2;

    private final int[] finger = new int[MAX_FINGERS], on = new int[MAX_FINGERS];
    private final float[] lastX = new float[MAX_FINGERS], lastY = new float[MAX_FINGERS];  // where a swiping finger was last
    private final boolean[] onGas = new boolean[MAX_FINGERS];  // the finger came down on the race set's gas
    private float menuX, menuY;  // where the menu's finger was last reported
    private final TouchStick stick = new TouchStick(), rStick = new TouchStick();
    private int dpadBits;
    private final StickArea area = new StickArea();

    /* The editors: the control picked, the finger dragging it and where on it that took hold, a
     * second finger pinching it, the toolbar's button held, the area's edge held. */
    private int picked = -1, dragFinger = -1, pinchFinger = -1, toolHeld = -1, edge;
    private float grabX, grabY, dragX, dragY, pinchX, pinchY, pinchD0, pinchS0;
    private final float[][] tool = new float[TOOLS][4];  // left, top, right, bottom; the area editor has the last two

    PadModel(Out out, Store store) {
        this.out = out;
        this.store = store;
        java.util.Arrays.fill(finger, FREE);
    }

    // ---- layout ------------------------------------------------------------------------------

    /** The screen in pixels, its density, and how far a camera cutout reaches in from each side. */
    void resize(float w, float h, float dp, float insetLeft, float insetRight) {
        this.w = Math.max(1f, w);
        this.h = Math.max(1f, h);
        this.dp = dp;
        inL = insetLeft;
        inR = insetRight;
        unit = Math.min(Math.min(this.w, this.h), UNIT_MAX_DP * dp);
        release();
        place();
    }

    /** The menu's rows for the pad changed. */
    void settings(TouchSettings s) {
        final int gas = set.get(TouchSettings.GAS);
        set = s.copy();
        stick.follow(s.on(TouchSettings.FOLLOW));
        release();
        if (!s.on(TouchSettings.RACE)) race = false;
        if (gas != set.get(TouchSettings.GAS)) gasOn = race && automatic();
        place();
    }

    private boolean automatic() { return set.get(TouchSettings.GAS) == TouchSettings.AUTOMATIC; }

    /** Whether the race set is up (else the one for going on foot). */
    boolean race() { return race; }

    /** Turns to the other set. */
    void flip() {
        release();
        race = !race && set.on(TouchSettings.RACE);
        gasOn = race && automatic();
        picked = -1;
        place();
    }

    /** The gas is down without a finger on it. */
    boolean gasOn() { return race && gasOn; }

    /** The phone was shaken: Triangle for SHAKE_MS. */
    void shaken(long now) { if (controls && !menuUp && mode == PLAY) shakenAt = now; }

    boolean floating() { return set.get(TouchSettings.STICK) == TouchSettings.FLOATING; }
    private boolean swapped() { return set.on(TouchSettings.SWAP); }

    /** False: only the menu button shows (the controls are off in the menu's Touch row). */
    void showControls(boolean show) {
        if (show == controls) return;
        controls = show;
        release();
    }

    /** The game's menu is up: the pad lets go and stands aside, and the fingers are the menu's. */
    void setMenu(boolean up) {
        if (up == menuUp) return;
        release();
        menuUp = up;
    }

    boolean menuUp() { return menuUp; }

    /** What the screen's right side does (the native menu's Touch camera row). */
    void setRightMode(int mode) {
        if (mode == rightMode) return;
        rightMode = mode;
        for (int i = 0; i < MAX_FINGERS; ++i) if (on[i] == ON_SWIPE) on[i] = GLASS;
        swiper = -1;
        rStick.up();
    }

    int rightMode() { return rightMode; }

    private String key(String what, String id) { return what + "_" + TouchLayout.orientation(w, h) + "_" + id; }

    /* The menu button and the one that turns the sets are in the same place on both. */
    private String key(String what, int c) { return key(race && c != MENU && c != FLIP ? what + "_race" : what, ID[c]); }

    private boolean startsAway(int c) { return ((race ? AWAY_IN_RACE : AWAY_ON_FOOT) >> c & 1) != 0; }

    private float[] home(int c) { return (race ? RACE_HOME : HOME)[c]; }

    private void place() {
        for (int c = 0; c < COUNT; ++c) {
            final float[] spot = TouchLayout.parse(store.get(key("lay", c)));
            final float[] p = spot != null ? TouchLayout.pointOf(spot, w, h) : startOf(c);
            cx[c] = p[0];
            cy[c] = p[1];
            scale[c] = spot != null ? spot[3] : 1f;
            final String away = store.get(key("hide", c));  // "1" put away, "0" brought back, none as it came
            hidden[c] = c != MENU && c != FLIP && (away != null ? !away.equals("0") : startsAway(c));
        }
        area.load(store.get(key("stick", "area")));
        area.suit(0f, AREA_WIDE);
    }

    private float[] startOf(int c) {
        final float[] s = home(c);
        final float grow = SIZE[set.get(TouchSettings.SIZE)], dx = s[1] * unit * grow;
        float y = h - s[2] * unit * grow;
        // Larger buttons need more height than a phone on its side has: the shoulders stop at the top edge, one above the other.
        final float top = (s[4] * grow + .015f) * unit;
        if (c == L2B || c == R2B) y = Math.max(y, top);
        if (c == L1B || (c == R1B && !race)) y = Math.max(y, top + (2f * s[4] * grow + .008f) * unit);
        if (s[0] >= 2) return new float[] {w / 2f + dx, y};
        final boolean right = (s[0] == 1) != swapped();
        return new float[] {right ? w - inR - dx : inL + dx, y};
    }

    float x(int c) { return cx[c]; }
    float y(int c) { return cy[c]; }
    /** Half the drawn width and height. */
    float halfW(int c) { return home(c)[3] * unit * grow(c); }
    float halfH(int c) { return home(c)[4] * unit * grow(c); }

    /** How far a thumb travels for a full push. */
    private float reach(int c) { return halfW(c) * REACH[set.get(TouchSettings.REACH)]; }

    private float grow(int c) {
        final float own = c == STICK || c == RSTICK ? STICK_SIZE[set.get(TouchSettings.STICK_SIZE)] : 1f;
        return SIZE[set.get(TouchSettings.SIZE)] * scale[c] * own;
    }

    boolean hidden(int c) { return hidden[c]; }

    /** Whether to draw a control while playing. */
    boolean shown(int c) {
        if (c == MENU) return true;
        if (!controls || hidden[c]) return false;
        if (c == FLIP) return set.on(TouchSettings.RACE);
        if (c == RSTICK) return rightMode == RIGHT_STICK;
        // The left stick is drawn at its centre: where it floats, or at home at rest, if at all then.
        return c != STICK || !floating() || !set.on(TouchSettings.HIDE) || stick.held();
    }

    // ---- what is held ------------------------------------------------------------------------

    int buttons(long now) {
        int bits = dpadBits;
        for (int i = 0; i < MAX_FINGERS; ++i) {
            if (finger[i] == FREE) continue;
            if (on[i] >= 0) bits |= BITS[on[i]];
        }
        // A thumb that rolls off the gas to throw something keeps driving, as does a gas that stays down by itself: only the brake
        // takes the foot off either. (A finger on each pedal is both of them, as on a pad.)
        if (race && controls && !menuUp && mode == PLAY && (bits & SQUARE) == 0) {
            if (gasOn) bits |= CROSS;
            for (int i = 0; i < MAX_FINGERS; ++i) if (finger[i] != FREE && onGas[i]) bits |= CROSS;
        }
        if (now - shakenAt >= 0 && now - shakenAt < SHAKE_MS) bits |= TRIANGLE;
        return bits;
    }

    boolean held(int c) {
        if (c == STICK) return stick.held();
        if (c == RSTICK) return rStick.held();
        if (c == DPAD) return dpadBits != 0;
        for (int i = 0; i < MAX_FINGERS; ++i) if (finger[i] != FREE && on[i] == c) return true;
        return false;
    }

    float stickX() { return stick.x(); }
    float stickY() { return stick.y(); }
    float stickCentreX() { return stick.held() ? stick.centreX() : cx[STICK]; }
    float stickCentreY() { return stick.held() ? stick.centreY() : cy[STICK]; }
    float rStickX() { return rStick.x(); }
    float rStickY() { return rStick.y(); }
    float rStickCentreX() { return rStick.held() ? rStick.centreX() : cx[RSTICK]; }
    float rStickCentreY() { return rStick.held() ? rStick.centreY() : cy[RSTICK]; }
    /* The swipe: which finger is turning the camera (its slot, or none), and all the travel so far in
     * screen heights both ways, so that a swipe across counts the same as one up or down. The newest
     * finger on the camera's glass has it, so one resting on the edge of the screen never keeps the
     * camera from the thumb that means it; lifting gives it back to one still there. The native side
     * turns the camera by the travel (host/swipe_turn.hpp). */
    private int swiper = -1;
    private float swipeAtX, swipeAtY;
    boolean swipeHeld() { return swiper >= 0; }
    float swipePosX() { return swipeAtX; }
    float swipePosY() { return swipeAtY; }
    int dpadHeld() { return dpadBits; }

    /** Lets go of everything (the app lost the screen, a menu state changed). */
    void release() {
        java.util.Arrays.fill(finger, FREE);
        if (menuFinger >= 0) out.pointer(CANCEL, 0f, 0f, 0);
        menuFinger = -1;
        stick.up();
        rStick.up();
        swiper = -1;
        dpadBits = 0;
        java.util.Arrays.fill(onGas, false);
        if (!automatic()) gasOn = false;
        dragFinger = pinchFinger = toolHeld = -1;
    }

    // ---- fingers -----------------------------------------------------------------------------

    private int slotOf(int id) {
        for (int i = 0; i < MAX_FINGERS; ++i) if (finger[i] == id) return i;
        return -1;
    }

    private static boolean slides(int c) { return c == CROSSB || c == CIRCLEB || c == SQUAREB || c == TRIANGLEB; }

    /** The control under a finger, the nearest where two reach it. */
    private int controlAt(float x, float y, boolean editing) {
        int best = -1;
        float bestD = Float.MAX_VALUE;
        for (int c = 0; c < COUNT; ++c) {
            if (!editing && (hidden[c] || (!controls && c != MENU))) continue;
            if (c == FLIP && !set.on(TouchSettings.RACE)) continue;
            if (!editing && c == RSTICK && rightMode != RIGHT_STICK) continue;
            if (c == STICK && !editing && floating()) continue;  // (its area is the control, as in the siblings)
            final float rx = Math.max(halfW(c) * HIT_GROW, HIT_LEAST_DP * dp),
                    ry = Math.max(halfH(c) * HIT_GROW, HIT_LEAST_DP * dp);
            final float d = (float) Math.hypot((x - cx[c]) / rx, (y - cy[c]) / ry);
            // The sticks are the largest: a button drawn over one wins.
            final float rank = c == RSTICK || c == STICK ? d + 10f : d;
            if (d <= 1f && rank < bestD) {
                best = c;
                bestD = rank;
            }
        }
        return best;
    }

    private boolean inArea(float x, float y) {
        return area.contains(areaX(x)) && y >= AREA_TOP * h;
    }

    /** Whether `x` is on the camera's half: the right, or the left with the sides swapped. */
    private boolean cameraSide(float x) { return swapped() ? x < w / 2f : x > w / 2f; }

    /** Whether a finger on no control turns the camera: anywhere but in the stick's area, which stays the stick's while it is held. */
    private boolean cameraGlass(float x, float y) {
        return cameraSide(x) || hidden[STICK] || !floating() || !inArea(x, y);
    }

    void down(int id, float x, float y, long now) {
        if (mode == EDIT_LAYOUT) { editDown(id, x, y); return; }
        if (mode == EDIT_AREA) { areaDown(id, x, y); return; }
        if (menuUp) {
            if (menuFinger >= 0) return;  // (one finger works the menu)
            menuFinger = id;
            out.pointer(PRESS, x / w, y / h, now);
            return;
        }
        final int slot = slotOf(FREE);
        if (slot < 0 || slotOf(id) >= 0) return;
        int c = controlAt(x, y, false);
        if (c == DPAD) {
            out.buzz();
            c = ON_DPAD;
        } else if (c == STICK && stick.held()) {
            c = SLID;
        } else if (c == STICK) {
            stick.down(cx[STICK], cy[STICK], x, y, reach(STICK), false, w, h);
            c = ON_STICK;
        } else if (c == RSTICK && rStick.held()) {
            c = SLID;
        } else if (c == RSTICK) {
            rStick.down(cx[RSTICK], cy[RSTICK], x, y, reach(RSTICK), false, w, h);
            c = ON_RSTICK;
        } else if (c >= 0) {
            out.buzz();
        } else if (controls && !hidden[STICK] && floating() && !stick.held() && inArea(x, y)) {
            stick.down(cx[STICK], cy[STICK], x, y, reach(STICK), true, w, h);
            c = ON_STICK;
        } else if (controls && rightMode == RIGHT_SWIPE && cameraGlass(x, y)) {
            swiper = slot;
            lastX[slot] = x;
            lastY[slot] = y;
            c = ON_SWIPE;
        } else if (controls && rightMode == RIGHT_STICK && !hidden[RSTICK] && cameraSide(x) && !rStick.held()) {
            rStick.down(cx[RSTICK], cy[RSTICK], x, y, reach(RSTICK), true, w, h);
            c = ON_RSTICK;
        } else {
            c = GLASS;
        }
        finger[slot] = id;
        on[slot] = c;
        onGas[slot] = race && c == CROSSB;
        if (onGas[slot]) {
            // Lock: the second of two quick taps leaves the gas down, and the next one lets it go.
            if (set.get(TouchSettings.GAS) == TouchSettings.LOCK) gasOn = !gasOn && now - gasDownAt < TWICE_MS;
            gasDownAt = now;
        }
        if (c == ON_DPAD) dpadBits = dpadAt(x, y);
    }

    private int dpadAt(float x, float y) {
        final float dx = x - cx[DPAD], dy = y - cy[DPAD];
        return Math.hypot(dx, dy) < halfW(DPAD) * 0.22f ? 0 : bitsAt(dx, dy, 45);
    }

    /** `along`: how many degrees round each of the four ways are that way alone. */
    private static int bitsAt(float dx, float dy, double along) {
        final double a = Math.toDegrees(Math.atan2(dy, dx)), reach = 90 - along / 2;  // 0 right, 90 down
        int bits = 0;
        if (Math.abs(a) < reach) bits |= RIGHT;
        if (Math.abs(a) > 180 - reach) bits |= LEFT;
        if (a > 90 - reach && a < 90 + reach) bits |= DOWN;
        if (a < -90 + reach && a > -90 - reach) bits |= UP;
        return bits;
    }

    void move(int id, float x, float y, long now) {
        if (mode == EDIT_LAYOUT) { editMove(id, x, y); return; }
        if (mode == EDIT_AREA) { areaMove(id, x); return; }
        if (menuUp) {
            if (id == menuFinger && (x != menuX || y != menuY)) out.pointer(MOVE, (menuX = x) / w, (menuY = y) / h, now);
            return;
        }
        final int i = slotOf(id);
        if (i < 0) return;
        if (on[i] == ON_STICK) {
            stick.move(x, y);
        } else if (on[i] == ON_RSTICK) {
            rStick.move(x, y);
        } else if (on[i] == ON_SWIPE) {
            if (i == swiper) {
                swipeAtX += (x - lastX[i]) / h;
                swipeAtY += (y - lastY[i]) / h;
            }
            lastX[i] = x;
            lastY[i] = y;
        } else if (on[i] == ON_DPAD) {
            dpadBits = dpadAt(x, y);
        } else if (on[i] == SLID || (on[i] >= 0 && slides(on[i]))) {
            // From one face button to the next without lifting; off them all, it holds nothing.
            final int c = controlAt(x, y, false);
            final int to = c >= 0 && slides(c) ? c : SLID;
            if (to != on[i]) {
                on[i] = to;
                if (to >= 0) out.buzz();
            }
        }
    }

    void up(int id, float x, float y, boolean cancelled, long now) {
        if (mode == EDIT_LAYOUT) { editUp(id, x, y, cancelled); return; }
        if (mode == EDIT_AREA) { areaUp(id, x, y, cancelled); return; }
        if (menuUp) {
            if (id != menuFinger) return;
            menuFinger = -1;
            out.pointer(cancelled ? CANCEL : LIFT, x / w, y / h, now);
            return;
        }
        final int i = slotOf(id);
        if (i < 0) return;
        final int was = on[i];
        finger[i] = FREE;
        if (onGas[i] && automatic() && !cancelled && now - gasDownAt < TAP_MS) gasOn = !gasOn;
        onGas[i] = false;
        if (was == ON_STICK) {
            stick.up();
        } else if (was == ON_RSTICK) {
            rStick.up();
        } else if (was == ON_SWIPE) {
            if (i == swiper) {
                swiper = -1;
                for (int k = 0; k < MAX_FINGERS; ++k) if (finger[k] != FREE && on[k] == ON_SWIPE) swiper = k;
            }
        } else if (was == ON_DPAD) {
            dpadBits = 0;
        } else if (was == MENU && !cancelled && controlAt(x, y, false) == MENU) {
            out.menu();
        } else if (was == FLIP && !cancelled && controlAt(x, y, false) == FLIP) {
            out.buzz();
            flip();
        }
    }

    // ---- the layout editor -------------------------------------------------------------------

    int mode() { return mode; }
    int picked() { return picked; }
    int toolHeld() { return toolHeld; }
    /** An editor's button: {left, top, right, bottom}. */
    float[] tool(int t) { return tool[t]; }
    boolean dragging() { return dragFinger >= 0 && picked >= 0; }

    void edit(int newMode) {
        release();
        mode = newMode;
        picked = -1;
        edge = 0;
        placeTools();
    }

    /** The view measured its words: how wide each button is, and how tall they all are. */
    private final float[] toolW = {90, 90, 110, 110, 100, 80};
    private float toolH = 48;
    void toolSizes(float[] widths, float height) {
        System.arraycopy(widths, 0, toolW, 0, toolW.length);
        toolH = height;
        placeTools();
    }

    /* Across the top, over the game's own counters: nothing starts there. */
    private void placeTools() {
        final int first = mode == EDIT_AREA ? T_RESET : 0;
        final float gap = 8 * dp;
        float total = -gap;
        for (int t = first; t < tool.length; ++t) if (has(t)) total += toolW[t] + gap;
        final float fit = Math.min(1f, (w - inL - inR - 24 * dp) / total);
        float x = (w - total * fit) / 2f;
        final float top = 0.15f * h;
        for (int t = 0; t < tool.length; ++t) {
            if (t < first || !has(t)) {
                java.util.Arrays.fill(tool[t], -1f);
                continue;
            }
            tool[t][0] = x;
            tool[t][1] = top;
            tool[t][2] = x + toolW[t] * fit;
            tool[t][3] = top + toolH;
            x += (toolW[t] + gap) * fit;
        }
    }

    private boolean has(int t) { return t != T_OTHER || set.on(TouchSettings.RACE); }

    private int toolAt(float x, float y, float slack) {
        for (int t = mode == EDIT_AREA ? T_RESET : 0; t < tool.length; ++t) {
            final float[] r = tool[t];
            if (r[0] < 0) continue;
            if (x >= r[0] - slack && x <= r[2] + slack && y >= r[1] - slack && y <= r[3] + slack) return t;
        }
        return -1;
    }

    private void editDown(int id, float x, float y) {
        if (dragFinger >= 0) {  // a second finger, anywhere: the pinch
            if (pinchFinger < 0 && picked >= 0) {
                pinchFinger = id;
                pinchX = x;
                pinchY = y;
                pinchD0 = Math.max(1f, (float) Math.hypot(x - dragX, y - dragY));
                pinchS0 = scale[picked];
            }
            return;
        }
        if (toolHeld >= 0) return;
        toolHeld = toolAt(x, y, 4 * dp);
        if (toolHeld >= 0) return;
        // A finger on empty glass keeps the control picked, so a small one can be pinched from beside it.
        final int c = controlAt(x, y, true);
        if (c >= 0) {
            picked = c;
            out.buzz();
        }
        dragFinger = id;
        dragX = x;
        dragY = y;
        moving = c >= 0;
        if (picked >= 0) grab();
    }

    private boolean moving;

    private void grab() {
        grabX = cx[picked] - dragX;
        grabY = cy[picked] - dragY;
    }

    private void editMove(int id, float x, float y) {
        if (id == dragFinger) {
            dragX = x;
            dragY = y;
        } else if (id == pinchFinger) {
            pinchX = x;
            pinchY = y;
        } else {
            return;
        }
        if (picked < 0) return;
        if (pinchFinger >= 0) {
            scale[picked] = TouchLayout.clampScale(pinchS0 * (float) Math.hypot(pinchX - dragX, pinchY - dragY) / pinchD0);
        } else if (moving) {
            cx[picked] = Math.max(0, Math.min(w, x + grabX));
            cy[picked] = Math.max(0, Math.min(h, y + grabY));
        }
    }

    private void editUp(int id, float x, float y, boolean cancelled) {
        if (toolHeld >= 0) {
            final int t = toolHeld;
            toolHeld = -1;
            if (!cancelled && toolAt(x, y, 16 * dp) == t) useTool(t);
            return;
        }
        if (id != dragFinger && id != pinchFinger) return;
        if (picked >= 0 && (moving || pinchFinger >= 0)) save(picked);
        if (pinchFinger >= 0) {  // the finger left holds on where it is, without a jump
            if (id == dragFinger) {
                dragFinger = pinchFinger;
                dragX = pinchX;
                dragY = pinchY;
            }
            pinchFinger = -1;
            moving = false;  // (sizing is done: the other finger lifting must not nudge it)
            return;
        }
        dragFinger = -1;
    }

    private void save(int c) {
        store.put(key("lay", c), TouchLayout.format(TouchLayout.spotOf(cx[c], cy[c], w, h, scale[c])));
    }

    /** This set as it came. */
    private void forget() {
        for (int c = 0; c < COUNT; ++c) {
            store.put(key("lay", c), null);
            store.put(key("hide", c), null);
        }
        store.put(key("stick", "area"), null);
        picked = -1;
        place();
    }

    /** Both sets as they came (the menu's Reset touch controls). */
    void resetLayouts() {
        release();
        final boolean was = race;
        race = true;
        forget();
        race = false;
        forget();
        race = was;
        place();
    }

    private void useTool(int t) {
        out.buzz();
        switch (t) {
            case T_SMALLER:
            case T_BIGGER:
                if (picked < 0) return;
                scale[picked] = TouchLayout.step(scale[picked], t == T_BIGGER);
                save(picked);
                return;
            case T_HIDE:
                if (picked < 0 || picked == MENU || picked == FLIP) return;
                hidden[picked] = !hidden[picked];
                store.put(key("hide", picked), hidden[picked] == startsAway(picked) ? null : hidden[picked] ? "1" : "0");
                return;
            case T_OTHER:
                flip();
                return;
            case T_RESET:
                forget();
                return;
            default:
                edit(PLAY);
                out.editorClosed();
        }
    }

    // ---- the stick's area --------------------------------------------------------------------

    /** The area as the screen shows it: {left, top, right, bottom}. */
    float[] areaBox() {
        return new float[] {(swapped() ? 1f - area.right() : area.left()) * w, AREA_TOP * h,
                (swapped() ? 1f - area.left() : area.right()) * w, h};
    }

    /* The area is kept as if the sides were not swapped, so swapping them takes it along. */
    private float areaX(float x) { return swapped() ? 1f - x / w : x / w; }

    private void areaDown(int id, float x, float y) {
        if (dragFinger >= 0 || toolHeld >= 0) return;
        toolHeld = toolAt(x, y, 4 * dp);
        if (toolHeld >= 0) return;
        dragFinger = id;
        edge = area.edgeAt(areaX(x));
        grabX = (edge == StickArea.LEFT ? area.left() : area.right()) - areaX(x);
    }

    private void areaMove(int id, float x) {
        if (id == dragFinger) area.drag(edge, areaX(x) + grabX);
    }

    private void areaUp(int id, float x, float y, boolean cancelled) {
        if (toolHeld >= 0) {
            final int t = toolHeld;
            toolHeld = -1;
            if (cancelled || toolAt(x, y, 16 * dp) != t) return;
            out.buzz();
            if (t == T_RESET) {
                area.reset();
                area.suit(0f, AREA_WIDE);
                store.put(key("stick", "area"), null);
            } else {
                edit(PLAY);
                out.editorClosed();
            }
        } else if (id == dragFinger) {
            dragFinger = -1;
            store.put(key("stick", "area"), area.text());
        }
    }
}
