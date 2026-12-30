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
 * left stick floats: a thumb landing in its area starts it where it lands. The screen's right
 * side, in Swipe mode, is a second floating stick that is never drawn at rest: a drag there
 * anchors it where the drag starts. Glass that is no control's, in no area and not a swipe goes
 * to {@link Out#tap} while the game's menu is up, and nowhere else.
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
        /** A tap on glass while the game's menu is up, as fractions of the screen. */
        void tap(float x, float y);
        /** A drag on the menu's glass, in row steps (+ walks down the menu, − up). */
        void scroll(int steps);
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
            SELECTB = 13, STARTB = 14, MENU = 15, COUNT = 16;
    static final String[] ID = {"stick", "dpad", "cross", "circle", "square", "triangle", "l1", "r1",
            "l2", "r2", "l3", "r3", "rstick", "select", "start", "menu"};
    private static final int[] BITS = {0, 0, CROSS, CIRCLE, SQUARE, TRIANGLE, L1, R1, L2, R2, L3, R3, 0, SELECT, START, 0};

    /* What the Right side row says (host/keymap.hpp's touch_right, published by the native side). */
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
        {1, .440f, .150f, .052f, .052f},  // R3
        {1, .600f, .240f, .120f, .120f},  // right stick (Stick mode only)
        {3, -.135f, .070f, .062f, .036f}, // select
        {3, .135f, .070f, .062f, .036f},  // start
        {3, 0f, .070f, .055f, .036f},     // menu
    };
    static final float UNIT_MAX_DP = 440f;

    /* A thumb lands off-centre: what it can hit is larger than what is drawn, and never under 24 dp. */
    static final float HIT_GROW = 1.3f, HIT_LEAST_DP = 24f;
    /* The stick's area until the player sets one: this much of the width, below this share of the height. */
    static final float AREA_WIDE = 0.42f, AREA_TOP = 0.3f;

    /* The Button size and Stick size rows: Small, Normal, Large, Largest. */
    static final float[] SIZE = {0.85f, 1f, 1.1f, 1.2f};
    static final float[] STICK_SIZE = {0.8f, 1f, 1.2f, 1.4f};

    /* The editors' buttons. */
    static final int T_SMALLER = 0, T_BIGGER = 1, T_HIDE = 2, T_RESET = 3, T_DONE = 4;
    static final int PLAY = 0, EDIT_LAYOUT = 1, EDIT_AREA = 2;

    private static final int FREE = -1, ON_STICK = -2, ON_RSTICK = -3, ON_SWIPE = -4, ON_DPAD = -5, GLASS = -6, SLID = -7;
    private static final int MAX_FINGERS = 12;

    private final Out out;
    private final Store store;
    private float w = 1, h = 1, dp = 1, inL, inR, unit = 1;
    private boolean controls = true;
    private boolean menuUp;
    private int rightMode = RIGHT_SWIPE;
    private TouchSettings set = new TouchSettings();
    private int mode = PLAY;

    private final float[] cx = new float[COUNT], cy = new float[COUNT], scale = new float[COUNT];
    private final boolean[] hidden = new boolean[COUNT];

    private final int[] finger = new int[MAX_FINGERS], on = new int[MAX_FINGERS];
    private final float[] lastX = new float[MAX_FINGERS], lastY = new float[MAX_FINGERS];
    /* A glass finger while the menu is up: still a tap until it drags (then it scrolls, a step
     * of travel at a time, and the tap is spent). dragLeft is the travel not yet stepped out. */
    private final boolean[] glassTap = new boolean[MAX_FINGERS];
    private final float[] dragLeft = new float[MAX_FINGERS];
    private final TouchStick stick = new TouchStick(), rStick = new TouchStick(), swipe = new TouchStick();
    private int dpadBits;
    private final StickArea area = new StickArea();

    /* The editors: the control picked, the finger dragging it and where on it that took hold, a
     * second finger pinching it, the toolbar's button held, the area's edge held. */
    private int picked = -1, dragFinger = -1, pinchFinger = -1, toolHeld = -1, edge;
    private float grabX, grabY, dragX, dragY, pinchX, pinchY, pinchD0, pinchS0;
    private final float[][] tool = new float[5][4];  // left, top, right, bottom; the area editor has the last two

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
        set = s;
        stick.follow(s.on(TouchSettings.FOLLOW));
        release();
        place();
    }

    boolean floating() { return set.get(TouchSettings.STICK) == TouchSettings.FLOATING; }
    private boolean swapped() { return set.on(TouchSettings.SWAP); }

    /** False: only the menu button shows (the controls are off in the menu's Touch row). */
    void showControls(boolean show) {
        if (show == controls) return;
        controls = show;
        release();
    }

    /** The game's menu is up: glass taps go to it, and the pad stays as its controller. */
    void setMenu(boolean up) { menuUp = up; }

    /** What the screen's right side does (the native menu's Right side row). */
    void setRightMode(int mode) {
        if (mode == rightMode) return;
        rightMode = mode;
        swipe.up();
        rStick.up();
    }

    int rightMode() { return rightMode; }

    private String key(String what, String id) { return what + "_" + TouchLayout.orientation(w, h) + "_" + id; }

    private void place() {
        for (int c = 0; c < COUNT; ++c) {
            final float[] spot = TouchLayout.parse(store.get(key("lay", ID[c])));
            final float[] p = spot != null ? TouchLayout.pointOf(spot, w, h) : startOf(c);
            cx[c] = p[0];
            cy[c] = p[1];
            scale[c] = spot != null ? spot[3] : 1f;
            hidden[c] = c != MENU && store.get(key("hide", ID[c])) != null;
        }
        area.load(store.get(key("stick", "area")));
        area.suit(0f, AREA_WIDE);
    }

    private float[] startOf(int c) {
        final float[] s = HOME[c];
        final float grow = SIZE[set.get(TouchSettings.SIZE)], dx = s[1] * unit * grow;
        float y = h - s[2] * unit * grow;
        // Larger buttons need more height than a phone on its side has: the shoulders stop at the top edge, one above the other.
        final float top = (s[4] * grow + .015f) * unit;
        if (c == L2B || c == R2B) y = Math.max(y, top);
        if (c == L1B || c == R1B) y = Math.max(y, top + (2f * s[4] * grow + .008f) * unit);
        if (s[0] >= 2) return new float[] {w / 2f + dx, y};
        final boolean right = (s[0] == 1) != swapped();
        return new float[] {right ? w - inR - dx : inL + dx, y};
    }

    float x(int c) { return cx[c]; }
    float y(int c) { return cy[c]; }
    /** Half the drawn width and height. */
    float halfW(int c) { return HOME[c][3] * unit * grow(c); }
    float halfH(int c) { return HOME[c][4] * unit * grow(c); }

    private float grow(int c) {
        final float own = c == STICK || c == RSTICK ? STICK_SIZE[set.get(TouchSettings.STICK_SIZE)] : 1f;
        return SIZE[set.get(TouchSettings.SIZE)] * scale[c] * own;
    }

    boolean hidden(int c) { return hidden[c]; }

    /** Whether to draw a control while playing. */
    boolean shown(int c) {
        if (c == MENU) return true;
        if (!controls || hidden[c]) return false;
        if (c == RSTICK) return rightMode == RIGHT_STICK;
        // The left stick is drawn at its centre: where it floats, or at home at rest, if at all then.
        return c != STICK || !floating() || !set.on(TouchSettings.HIDE) || stick.held();
    }

    // ---- what is held ------------------------------------------------------------------------

    int buttons() {
        int bits = dpadBits;
        for (int i = 0; i < MAX_FINGERS; ++i) if (finger[i] != FREE && on[i] >= 0) bits |= BITS[on[i]];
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
    float swipeX() { return swipe.x(); }
    float swipeY() { return swipe.y(); }
    boolean swipeHeld() { return swipe.held(); }
    /* The swipe finger's place, as fractions of the window: the channel the native side reads.
     * The push is made there from how far the place moved, not from the stick's tilt (see
     * swipePos in down/move); the TouchStick above only draws the drag's circle. */
    private float swipeFx, swipeFy;
    float swipePosX() { return swipeFx; }
    float swipePosY() { return swipeFy; }
    float swipeCentreX() { return swipe.centreX(); }
    float swipeCentreY() { return swipe.centreY(); }
    int dpadHeld() { return dpadBits; }

    /** Lets go of everything (the app lost the screen, a menu state changed). */
    void release() {
        java.util.Arrays.fill(finger, FREE);
        java.util.Arrays.fill(glassTap, false);
        java.util.Arrays.fill(dragLeft, 0f);
        stick.up();
        rStick.up();
        swipe.up();
        dpadBits = 0;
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

    void down(int id, float x, float y, long now) {
        if (mode == EDIT_LAYOUT) { editDown(id, x, y); return; }
        if (mode == EDIT_AREA) { areaDown(id, x, y); return; }
        final int slot = slotOf(FREE);
        if (slot < 0 || slotOf(id) >= 0) return;
        int c = controlAt(x, y, false);
        if (c == DPAD) {
            out.buzz();
            c = ON_DPAD;
        } else if (c == STICK && stick.held()) {
            c = SLID;
        } else if (c == STICK) {
            stick.down(cx[STICK], cy[STICK], x, y, halfW(STICK), false, w, h);
            c = ON_STICK;
        } else if (c == RSTICK && rStick.held()) {
            c = SLID;
        } else if (c == RSTICK) {
            rStick.down(cx[RSTICK], cy[RSTICK], x, y, halfW(RSTICK), false, w, h);
            c = ON_RSTICK;
        } else if (c >= 0) {
            out.buzz();
        } else if (menuUp) {
            // The menu is up and the game is held: the stick's area and the swipe's glass are
            // not controls here, they are the menu's own surface. A finger there is the menu's —
            // a tap if it lifts where it landed, a scroll if it drags. Before this, the stick's
            // area claimed most of the docked board's surface (its left 42% under the board's
            // own left-hand rows) and the tap never existed; the pad's real controls above still
            // claim their fingers first, because the pad is also the menu's controller.
            c = GLASS;
        } else if (controls && !hidden[STICK] && floating() && !stick.held() && inArea(x, y)) {
            stick.down(cx[STICK], cy[STICK], x, y, halfW(STICK), true, w, h);
            c = ON_STICK;
        } else if (controls && rightMode == RIGHT_SWIPE && cameraSide(x) && !swipe.held()) {
            // The right side's drag: a floating stick anchored where the drag starts, drawn only
            // while it is held. What crosses to the game is the finger's place (swipeFx/swipeFy):
            // the native side makes the camera's push from the place's movement, so the drag is a
            // swipe — it looks while it moves and stops when it stops — and not a stick, whose
            // held tilt would keep turning.
            swipe.down(x, y, x, y, halfW(STICK), true, w, h);
            swipeFx = x / w;
            swipeFy = y / h;
            c = ON_SWIPE;
        } else {
            c = GLASS;
        }
        finger[slot] = id;
        on[slot] = c;
        lastX[slot] = x;
        lastY[slot] = y;
        if (c == GLASS && menuUp) {
            glassTap[slot] = true;  // the tap is posted at the lift, if the finger never drags
            dragLeft[slot] = 0f;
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
        final int i = slotOf(id);
        if (i < 0) return;
        final float dy = y - lastY[i];
        lastX[i] = x;
        lastY[i] = y;
        if (on[i] == GLASS && glassTap[i]) {
            // A drag on the menu's glass scrolls it: a step of travel at a time, the finger's
            // way (drag up walks the highlight down the rows, as the content follows the finger).
            // The first step spends the tap: a drag never also chooses what it started on.
            final float step = 40f * dp;
            dragLeft[i] += dy;
            while (dragLeft[i] <= -step) {
                out.scroll(1);
                dragLeft[i] += step;
                glassTap[i] = false;
            }
            while (dragLeft[i] >= step) {
                out.scroll(-1);
                dragLeft[i] -= step;
                glassTap[i] = false;
            }
        } else if (on[i] == ON_STICK) {
            stick.move(x, y);
        } else if (on[i] == ON_RSTICK) {
            rStick.move(x, y);
        } else if (on[i] == ON_SWIPE) {
            swipe.move(x, y);
            swipeFx = x / w;
            swipeFy = y / h;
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

    void up(int id, float x, float y, boolean cancelled) {
        if (mode == EDIT_LAYOUT) { editUp(id, x, y, cancelled); return; }
        if (mode == EDIT_AREA) { areaUp(id, x, y, cancelled); return; }
        final int i = slotOf(id);
        if (i < 0) return;
        final int was = on[i];
        finger[i] = FREE;
        if (was == GLASS && glassTap[i]) {
            glassTap[i] = false;
            if (!cancelled) out.tap(x / w, y / h);  // it never dragged: the tap, at the lift's place
        }
        if (was == ON_STICK) {
            stick.up();
        } else if (was == ON_RSTICK) {
            rStick.up();
        } else if (was == ON_SWIPE) {
            swipe.up();
        } else if (was == ON_DPAD) {
            dpadBits = 0;
        } else if (was == MENU && !cancelled && controlAt(x, y, false) == MENU) {
            out.menu();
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
    private final float[] toolW = {90, 90, 110, 100, 80};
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
        for (int t = first; t < tool.length; ++t) total += toolW[t] + gap;
        final float fit = Math.min(1f, (w - inL - inR - 24 * dp) / total);
        float x = (w - total * fit) / 2f;
        final float top = 0.15f * h;
        for (int t = 0; t < tool.length; ++t) {
            if (t < first) {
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

    private int toolAt(float x, float y, float slack) {
        for (int t = mode == EDIT_AREA ? T_RESET : 0; t < tool.length; ++t) {
            final float[] r = tool[t];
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
        store.put(key("lay", ID[c]), TouchLayout.format(TouchLayout.spotOf(cx[c], cy[c], w, h, scale[c])));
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
                if (picked < 0 || picked == MENU) return;
                hidden[picked] = !hidden[picked];
                store.put(key("hide", ID[picked]), hidden[picked] ? "1" : null);
                return;
            case T_RESET:
                for (String id : ID) {
                    store.put(key("lay", id), null);
                    store.put(key("hide", id), null);
                }
                store.put(key("stick", "area"), null);
                picked = -1;
                place();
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
