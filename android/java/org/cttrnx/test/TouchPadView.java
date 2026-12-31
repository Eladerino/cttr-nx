/*
 * GPL-3.0. The pad's design is Dan's (Phantom Tracks' DsPad), the mechanics JSRF Encore's
 * (TouchPadView), combined as SPM's TouchPadView combines them; this is that view written for
 * CTTR, drawing a PlayStation pad: the face buttons carry their glyphs (a green triangle, a red
 * circle, a blue cross, a pink square), the shoulders their names, and the right side, in Swipe
 * mode, is bare glass that a drag turns into a stick under the thumb.
 */
package org.cttrnx.test;

import android.content.Context;
import android.graphics.Bitmap;
import android.graphics.Canvas;
import android.graphics.Color;
import android.graphics.Paint;
import android.graphics.Path;
import android.graphics.RectF;
import android.os.Build;
import android.os.SystemClock;
import android.os.VibrationEffect;
import android.os.Vibrator;
import android.view.MotionEvent;
import android.view.View;

/** Draws {@link PadModel} and feeds it the screen's touches. */
final class TouchPadView extends View implements PadModel.Out {
    /** What the activity does with the pad. */
    interface Out {
        /** The pad's state changed: its buttons and its sticks, the swipe channel apart. */
        void changed(int buttons, float lx, float ly, float rx, float ry, float sx, float sy, boolean swipeHeld);
        /** The pad's menu button was tapped. */
        void menu();
        /** The menu's finger (PadModel.Out). */
        void pointer(int phase, float x, float y, long ms);
        /** An editor's Done. */
        void editorClosed();
    }

    private static final String[] NAMES = {"Left stick", "D-pad", "Cross", "Circle", "Square", "Triangle",
            "L1", "R1", "L2", "R2", "L3", "R3", "Right stick", "Select", "Start", "Menu", "Walk or race"};
    /* What a button does in the game, on foot and in a race (the menu's Name what they do row); null where there is nothing to say. */
    private static final String[] ON_FOOT = {null, null, "JUMP", "FLOP", "SPIN", "TALK", "LOOK", null,
            null, null, null, null, null, null, null, null, null};
    private static final String[] IN_RACE = {null, null, "GO", "ITEM", "BRAKE", "CLASH", null, "SEATS",
            null, null, null, null, null, null, null, null, null};
    private static final String[] TOOLS = {"Smaller", "Bigger", "Hide", "Race set", "Reset", "Done"};

    private final PadModel model;
    private final Out out;
    private final Paint fill = new Paint(Paint.ANTI_ALIAS_FLAG), line = new Paint(Paint.ANTI_ALIAS_FLAG),
            word = new Paint(Paint.ANTI_ALIAS_FLAG), glyph = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final Path path = new Path();
    private final RectF rect = new RectF();
    private float dp = 1;
    private int opacity = 80;  // (the native menu's Touch opacity row, published by the activity)
    private boolean toolsMeasured;
    private boolean pressBuzz = true, names = true;
    private int look = PadLook.PLAIN;
    private final PadLook painter = new PadLook();
    private final Paint lay = new Paint(Paint.ANTI_ALIAS_FLAG | Paint.FILTER_BITMAP_FLAG);
    /* The styled buttons, painted when first shown: by what is in key(), dropped when a size or the look changes. */
    private final java.util.HashMap<Integer, Bitmap> painted = new java.util.HashMap<>();
    private final Runnable shakeOver = new Runnable() {
        @Override
        public void run() { changed(); }
    };

    TouchPadView(Context context, PadModel.Store store, Out out) {
        super(context);
        this.out = out;
        model = new PadModel(this, store);
        setFocusable(false);
    }

    PadModel model() { return model; }

    /** The pad's opacity, 25..100 (the native menu's row). */
    void setOpacity(int percent) {
        opacity = Math.max(10, Math.min(100, percent));
        invalidate();
    }

    /** Shows or hides the controls (the native menu's Touch controls row). */
    void showControls(boolean show) {
        model.showControls(show);
        changed();
        invalidate();
    }

    /** The game's menu is up: the pad stands aside, and fingers go to it. */
    void setMenu(boolean up) {
        model.setMenu(up);
        changed();
        invalidate();
    }

    /** What the screen's right side does (the native menu's Right side row). */
    void setRightMode(int mode) {
        model.setRightMode(mode);
        changed();
        invalidate();
    }

    /** The menu's other rows for the pad (sizes, sides, the left stick). */
    void settings(TouchSettings s) {
        pressBuzz = s.on(TouchSettings.PRESS);
        names = s.on(TouchSettings.NAMES);
        look = s.get(TouchSettings.LOOK);
        painted.clear();
        model.settings(s);
        changed();
        invalidate();
    }

    /** Opens an editor (PadModel.EDIT_LAYOUT or EDIT_AREA), or closes one (PadModel.PLAY). */
    void edit(int mode) {
        model.edit(mode);
        changed();
        invalidate();
    }

    /** Both sets of buttons as they came (the menu's Reset touch controls). */
    void resetLayouts() {
        model.resetLayouts();
        painted.clear();
        changed();
        invalidate();
    }

    /** The phone was shaken (PhoneFeel): Triangle for a moment. */
    void shaken() {
        model.shaken(SystemClock.uptimeMillis());
        changed();
        postDelayed(shakeOver, PadModel.SHAKE_MS + 10);
    }

    /** Lets go of everything and reports it (the app lost the screen). */
    void release() {
        model.release();
        changed();
        invalidate();
    }

    @Override
    protected void onSizeChanged(int w, int h, int oldW, int oldH) {
        dp = getResources().getDisplayMetrics().density;
        float inL = 0, inR = 0;
        if (Build.VERSION.SDK_INT >= 28 && getRootWindowInsets() != null
                && getRootWindowInsets().getDisplayCutout() != null) {
            inL = getRootWindowInsets().getDisplayCutout().getSafeInsetLeft();
            inR = getRootWindowInsets().getDisplayCutout().getSafeInsetRight();
        }
        model.resize(w, h, dp, inL, inR);
        painted.clear();
        invalidate();
    }

    @Override
    public boolean onTouchEvent(MotionEvent e) {
        final int action = e.getActionMasked(), index = e.getActionIndex();
        switch (action) {
            case MotionEvent.ACTION_DOWN:
            case MotionEvent.ACTION_POINTER_DOWN:
                model.down(e.getPointerId(index), e.getX(index), e.getY(index), e.getEventTime());
                break;
            case MotionEvent.ACTION_MOVE:
                for (int i = 0; i < e.getPointerCount(); ++i)
                    model.move(e.getPointerId(i), e.getX(i), e.getY(i), e.getEventTime());
                break;
            case MotionEvent.ACTION_UP:
            case MotionEvent.ACTION_POINTER_UP:
                model.up(e.getPointerId(index), e.getX(index), e.getY(index), false, e.getEventTime());
                break;
            case MotionEvent.ACTION_CANCEL:
                for (int i = 0; i < e.getPointerCount(); ++i)
                    model.up(e.getPointerId(i), e.getX(i), e.getY(i), true, e.getEventTime());
                break;
            default:
                return super.onTouchEvent(e);
        }
        changed();
        invalidate();
        return true;
    }

    private void changed() {
        out.changed(model.buttons(SystemClock.uptimeMillis()), model.stickX(), model.stickY(), model.rStickX(), model.rStickY(),
                model.swipePosX(), model.swipePosY(), model.swipeHeld());
    }

    // PadModel.Out

    @Override
    public void buzz() {
        if (!pressBuzz) return;
        try {
            final Vibrator v = (Vibrator) getContext().getSystemService(Context.VIBRATOR_SERVICE);
            if (v != null) v.vibrate(VibrationEffect.createOneShot(12, 40));
        } catch (RuntimeException ignored) {
            // (a phone with no vibrator, or one that refuses: the pad works the same)
        }
    }

    @Override
    public void menu() { out.menu(); }

    @Override
    public void pointer(int phase, float x, float y, long ms) { out.pointer(phase, x, y, ms); }

    @Override
    public void editorClosed() { out.editorClosed(); }

    // ---- drawing -----------------------------------------------------------------------------

    private int alpha(float k) { return Math.round(255f * (opacity / 100f) * k); }

    @Override
    protected void onDraw(Canvas cv) {
        final int mode = model.mode();
        if (mode != PadModel.PLAY && !toolsMeasured) {
            word.setTextSize(13 * dp);
            final float[] widths = new float[TOOLS.length];
            for (int t = 0; t < TOOLS.length; ++t) widths[t] = word.measureText(TOOLS[t]) + 26 * dp;
            model.toolSizes(widths, 34 * dp);
            toolsMeasured = true;
        }
        if (mode == PadModel.PLAY && model.menuUp()) return;
        if (mode == PadModel.EDIT_AREA) drawArea(cv);
        else for (int c = 0; c < PadModel.COUNT; ++c) drawControl(cv, c, mode);
        if (mode == PadModel.PLAY && model.swipeHeld() && look != PadLook.PLAIN) styledStick(cv, PadModel.STICK, model.swipeCentreX(), model.swipeCentreY(),
                model.halfW(PadModel.STICK), model.swipeX(), model.swipeY(), true, 0.7f);
        else if (mode == PadModel.PLAY && model.swipeHeld()) drawStick(cv, model.swipeCentreX(), model.swipeCentreY(),
                model.halfW(PadModel.STICK), model.swipeX(), model.swipeY(), true);
        if (mode != PadModel.PLAY) drawTools(cv, mode);
    }

    private void drawArea(Canvas cv) {
        final float[] b = model.areaBox();
        fill.setStyle(Paint.Style.FILL);
        fill.setColor(Color.argb(alpha(0.14f), 255, 255, 255));
        cv.drawRect(b[0], b[1], b[2], b[3], fill);
        line.setStyle(Paint.Style.STROKE);
        line.setStrokeWidth(2 * dp);
        line.setColor(Color.argb(alpha(0.8f), 255, 200, 90));
        cv.drawRect(b[0], b[1], b[2], b[3], line);
        word.setTextAlign(Paint.Align.CENTER);
        word.setTextSize(13 * dp);
        word.setColor(Color.argb(alpha(0.9f), 255, 255, 255));
        cv.drawText("Stick area: drag its sides", (b[0] + b[2]) / 2f, b[1] + 24 * dp, word);
    }

    private void drawTools(Canvas cv, int mode) {
        word.setTextAlign(Paint.Align.CENTER);
        for (int t = 0; t < TOOLS.length; ++t) {
            final float[] r = model.tool(t);
            if (r[0] < 0) continue;
            final boolean held = model.toolHeld() == t;
            final String label = t == PadModel.T_HIDE && model.picked() >= 0 && model.hidden(model.picked()) ? "Show"
                    : t == PadModel.T_OTHER && model.race() ? "Walk set" : TOOLS[t];
            fill.setStyle(Paint.Style.FILL);
            fill.setColor(held ? Color.argb(235, 255, 190, 90) : Color.argb(225, 40, 42, 52));
            rect.set(r[0], r[1], r[2], r[3]);
            cv.drawRoundRect(rect, 8 * dp, 8 * dp, fill);
            word.setTextSize(13 * dp);
            word.setColor(held ? Color.rgb(30, 26, 18) : Color.rgb(238, 238, 242));
            cv.drawText(label, (r[0] + r[2]) / 2f, (r[1] + r[3]) / 2f + 4.5f * dp, word);
        }
    }

    private void drawControl(Canvas cv, int c, int mode) {
        final boolean editing = mode != PadModel.PLAY;
        if (!editing && !model.shown(c)) return;
        if (editing && c == PadModel.RSTICK && model.rightMode() != PadModel.RIGHT_STICK) return;
        final float x = c == PadModel.STICK ? model.stickCentreX() : model.x(c),
                y = c == PadModel.STICK ? model.stickCentreY() : model.y(c),
                hw = model.halfW(c), hh = model.halfH(c);
        final boolean held = model.held(c) || (c == PadModel.CROSSB && model.gasOn());
        final float dim = editing && model.hidden(c) ? 0.35f : 1f;
        final String does = names ? (model.race() ? IN_RACE : ON_FOOT)[c] : null;
        if (look != PadLook.PLAIN) drawStyled(cv, c, x, y, hw, hh, held, dim, does);
        else switch (c) {
            case PadModel.STICK:
                drawStick(cv, x, y, hw, model.stickX(), model.stickY(), held);
                break;
            case PadModel.RSTICK:
                drawStick(cv, x, y, hw, model.rStickX(), model.rStickY(), held);
                break;
            case PadModel.DPAD:
                drawDpad(cv, x, y, hw, model.dpadHeld(), dim);
                break;
            case PadModel.CROSSB:
            case PadModel.CIRCLEB:
            case PadModel.SQUAREB:
            case PadModel.TRIANGLEB:
                if (model.race() && PadLook.pedal(c)) drawPedal(cv, x, y, hw, hh, c, held, dim);
                else drawFace(cv, x, y, hw, c, held, dim);
                break;
            case PadModel.L1B:
            case PadModel.R1B:
            case PadModel.L2B:
            case PadModel.R2B:
                drawPill(cv, x, y, hw, hh, c == PadModel.L1B ? "L1" : c == PadModel.R1B ? "R1" : c == PadModel.L2B ? "L2" : "R2", held, dim);
                break;
            case PadModel.L3B:
            case PadModel.R3B:
                drawPill(cv, x, y, hw, hh, c == PadModel.L3B ? "L3" : "R3", held, dim);
                break;
            case PadModel.SELECTB:
                drawPill(cv, x, y, hw, hh, "SELECT", held, dim);
                break;
            case PadModel.STARTB:
                drawPill(cv, x, y, hw, hh, "START", held, dim);
                break;
            case PadModel.FLIP:
                drawPill(cv, x, y, hw, hh, model.race() ? "WALK" : "RACE", held, dim);
                break;
            default:  // MENU: a pill with three lines, the siblings' way in
                drawPill(cv, x, y, hw, hh, null, held, dim);
                line.setStyle(Paint.Style.STROKE);
                line.setStrokeWidth(Math.max(1.5f, hh * 0.14f));
                line.setColor(Color.argb(alpha(0.9f * dim), 240, 240, 245));
                for (int i = -1; i <= 1; ++i)
                    cv.drawLine(x - hw * 0.7f, y + i * hh * 0.38f, x + hw * 0.7f, y + i * hh * 0.38f, line);
                break;
        }
        if (does != null && look == PadLook.PLAIN) {
            word.setTextAlign(Paint.Align.CENTER);
            word.setTextSize(Math.min(hw, hh * 2f) * 0.3f);
            word.setColor(Color.argb(alpha(0.95f * dim), 240, 240, 245));
            word.setShadowLayer(2 * dp, 0, 0, Color.argb(alpha(0.9f * dim), 0, 0, 0));
            cv.drawText(does, x, y + hh + Math.min(hw, hh * 2f) * 0.3f, word);
            word.clearShadowLayer();
        }
        if (editing) {
            if (model.picked() == c) {
                line.setStyle(Paint.Style.STROKE);
                line.setStrokeWidth(2 * dp);
                line.setColor(Color.argb(255, 255, 200, 90));
                cv.drawCircle(x, y, Math.max(hw, hh) + 6 * dp, line);
            }
            word.setTextAlign(Paint.Align.CENTER);
            word.setTextSize(11 * dp);
            word.setColor(Color.argb(230, 255, 255, 255));
            cv.drawText(NAMES[c], x, y + Math.max(hw, hh) + 18 * dp, word);
        }
    }

    /** A button of the look the player picked: its picture, painted once and laid over the game as solid as the Pad opacity row says. */
    private void drawStyled(Canvas cv, int c, float x, float y, float hw, float hh, boolean held, float dim, String does) {
        if (c == PadModel.STICK || c == PadModel.RSTICK) {
            final float px = c == PadModel.STICK ? model.stickX() : model.rStickX(), py = c == PadModel.STICK ? model.stickY() : model.rStickY();
            styledStick(cv, c, x, y, hw, px, py, held, dim);
            return;
        }
        final String label = c == PadModel.MENU ? null : c == PadModel.FLIP ? (model.race() ? "WALK" : "RACE") : c == PadModel.SELECTB ? "SELECT"
                : c == PadModel.STARTB ? "START" : PadModel.ID[c].toUpperCase(java.util.Locale.ROOT);
        final boolean flat = held && c != PadModel.DPAD;
        lay(cv, picture(c, false, flat, hw, hh, label, does), x, y, dim);
        if (c != PadModel.DPAD || !held) return;
        // the ways held, lit
        final float o = hw * 0.65f;
        glyph.setStyle(Paint.Style.FILL);
        glyph.setColor(Color.argb(alpha(0.55f), 255, 240, 170));
        final int ways = model.dpadHeld();
        if ((ways & PadModel.UP) != 0) cv.drawCircle(x, y - o, hw * 0.3f, glyph);
        if ((ways & PadModel.DOWN) != 0) cv.drawCircle(x, y + o, hw * 0.3f, glyph);
        if ((ways & PadModel.LEFT) != 0) cv.drawCircle(x - o, y, hw * 0.3f, glyph);
        if ((ways & PadModel.RIGHT) != 0) cv.drawCircle(x + o, y, hw * 0.3f, glyph);
    }

    private void styledStick(Canvas cv, int c, float x, float y, float r, float pushX, float pushY, boolean held, float dim) {
        lay(cv, picture(c, false, false, r, r, null, null), x, y, dim * (held ? 0.9f : 0.7f));
        cv.save();
        cv.translate(x + pushX * r * 0.45f, y + pushY * r * 0.45f);
        if (look != PadLook.BOARD) cv.rotate(pushX * 70f);  // (the wheel turns with the car)
        lay(cv, picture(c, true, held, r, r, null, null), 0, 0, dim);
        cv.restore();
    }

    private void lay(Canvas cv, Bitmap b, float x, float y, float dim) {
        lay.setAlpha(alpha(dim));
        cv.drawBitmap(b, x - b.getWidth() / 2f, y - b.getHeight() / 2f, lay);
    }

    private Bitmap picture(int c, boolean knob, boolean held, float hw, float hh, String label, String does) {
        final int key = c | (knob ? 32 : 0) | (held ? 64 : 0) | (model.race() ? 128 : 0);
        Bitmap b = painted.get(key);
        // (sized in the editor: painted again at the new size)
        if (b == null || Math.abs(b.getWidth() - (float) Math.ceil(hw * 2 * PadLook.ROOM)) > 1.5f) {
            b = painter.paint(look, c, model.race(), knob, held, hw, hh, label, does);
            painted.put(key, b);
        }
        return b;
    }

    private void drawPedal(Canvas cv, float x, float y, float hw, float hh, int c, boolean held, float dim) {
        final float corner = Math.min(hw, hh) * 0.28f;
        fill.setStyle(Paint.Style.FILL);
        fill.setColor(Color.argb(alpha((held ? 0.75f : 0.5f) * dim), 22, 24, 32));
        rect.set(x - hw, y - hh, x + hw, y + hh);
        cv.drawRoundRect(rect, corner, corner, fill);
        line.setStyle(Paint.Style.STROKE);
        line.setStrokeWidth(2 * dp);
        line.setColor(Color.argb(alpha(0.8f * dim), 235, 235, 242));
        cv.drawRoundRect(rect, corner, corner, line);
        drawGlyph(cv, x, y, Math.min(hw, hh) * 0.46f, c, dim);
    }

    private void drawStick(Canvas cv, float x, float y, float r, float pushX, float pushY, boolean held) {
        fill.setStyle(Paint.Style.FILL);
        fill.setColor(Color.argb(alpha(held ? 0.38f : 0.26f), 22, 24, 32));
        cv.drawCircle(x, y, r, fill);
        line.setStyle(Paint.Style.STROKE);
        line.setStrokeWidth(2 * dp);
        line.setColor(Color.argb(alpha(0.75f), 235, 235, 242));
        cv.drawCircle(x, y, r, line);
        final float kx = x + pushX * r * 0.45f, ky = y + pushY * r * 0.45f;
        fill.setColor(Color.argb(alpha(held ? 0.85f : 0.6f), 200, 204, 216));
        cv.drawCircle(kx, ky, r * 0.52f, fill);
        line.setColor(Color.argb(alpha(0.5f), 20, 20, 26));
        cv.drawCircle(kx, ky, r * 0.52f, line);
    }

    private void drawDpad(Canvas cv, float x, float y, float hw, int heldBits, float dim) {
        final float a = hw / 3f;  // (each arm a third of the cross)
        path.reset();
        path.moveTo(x - a, y - hw);
        path.lineTo(x + a, y - hw);
        path.lineTo(x + a, y - a);
        path.lineTo(x + hw, y - a);
        path.lineTo(x + hw, y + a);
        path.lineTo(x + a, y + a);
        path.lineTo(x + a, y + hw);
        path.lineTo(x - a, y + hw);
        path.lineTo(x - a, y + a);
        path.lineTo(x - hw, y + a);
        path.lineTo(x - hw, y - a);
        path.lineTo(x - a, y - a);
        path.close();
        fill.setStyle(Paint.Style.FILL);
        fill.setColor(Color.argb(alpha(0.55f * dim), 22, 24, 32));
        cv.drawPath(path, fill);
        line.setStyle(Paint.Style.STROKE);
        line.setStrokeWidth(2 * dp);
        line.setColor(Color.argb(alpha(0.8f * dim), 235, 235, 242));
        cv.drawPath(path, line);
        // The way held, lit: a small triangle in that arm.
        glyph.setStyle(Paint.Style.FILL);
        glyph.setColor(Color.argb(alpha(0.95f * dim), 255, 200, 90));
        final float t = a * 0.62f, o = hw * 0.62f;
        if ((heldBits & PadModel.UP) != 0) tri(cv, x, y - o, 0, -1, t);
        if ((heldBits & PadModel.DOWN) != 0) tri(cv, x, y + o, 0, 1, t);
        if ((heldBits & PadModel.LEFT) != 0) tri(cv, x - o, y, -1, 0, t);
        if ((heldBits & PadModel.RIGHT) != 0) tri(cv, x + o, y, 1, 0, t);
    }

    private void tri(Canvas cv, float x, float y, int dx, int dy, float s) {
        path.reset();
        path.moveTo(x + dx * s, y + dy * s);
        path.lineTo(x - dy * s * 0.7f - dx * s * 0.4f, y - dx * s * 0.7f - dy * s * 0.4f);
        path.lineTo(x + dy * s * 0.7f - dx * s * 0.4f, y + dx * s * 0.7f - dy * s * 0.4f);
        path.close();
        cv.drawPath(path, glyph);
    }

    /* The face buttons: a dark disc, and the PlayStation glyph on it in its own colour. */
    private void drawFace(Canvas cv, float x, float y, float r, int c, boolean held, float dim) {
        fill.setStyle(Paint.Style.FILL);
        fill.setColor(Color.argb(alpha((held ? 0.75f : 0.5f) * dim), 22, 24, 32));
        cv.drawCircle(x, y, r, fill);
        line.setStyle(Paint.Style.STROKE);
        line.setStrokeWidth(2 * dp);
        line.setColor(Color.argb(alpha(0.8f * dim), 235, 235, 242));
        cv.drawCircle(x, y, r, line);
        drawGlyph(cv, x, y, r * 0.52f, c, dim);
    }

    private void drawGlyph(Canvas cv, float x, float y, float s, int c, float dim) {
        glyph.setStyle(Paint.Style.STROKE);
        glyph.setStrokeWidth(Math.max(2f, s * 0.21f));
        glyph.setStrokeJoin(Paint.Join.ROUND);
        switch (c) {
            case PadModel.TRIANGLEB:
                glyph.setColor(Color.argb(alpha(dim), 84, 190, 110));
                path.reset();
                path.moveTo(x, y - s);
                path.lineTo(x + s * 0.87f, y + s * 0.55f);
                path.lineTo(x - s * 0.87f, y + s * 0.55f);
                path.close();
                cv.drawPath(path, glyph);
                break;
            case PadModel.CIRCLEB:
                glyph.setColor(Color.argb(alpha(dim), 226, 92, 92));
                cv.drawCircle(x, y, s * 0.82f, glyph);
                break;
            case PadModel.SQUAREB:
                glyph.setColor(Color.argb(alpha(dim), 224, 130, 190));
                rect.set(x - s * 0.72f, y - s * 0.72f, x + s * 0.72f, y + s * 0.72f);
                cv.drawRect(rect, glyph);
                break;
            default:  // CROSSB: the cross, two strokes
                glyph.setColor(Color.argb(alpha(dim), 122, 144, 230));
                glyph.setStrokeCap(Paint.Cap.ROUND);
                cv.drawLine(x - s * 0.66f, y - s * 0.66f, x + s * 0.66f, y + s * 0.66f, glyph);
                cv.drawLine(x + s * 0.66f, y - s * 0.66f, x - s * 0.66f, y + s * 0.66f, glyph);
                break;
        }
    }

    private void drawPill(Canvas cv, float x, float y, float hw, float hh, String label, boolean held, float dim) {
        fill.setStyle(Paint.Style.FILL);
        fill.setColor(Color.argb(alpha((held ? 0.75f : 0.5f) * dim), 22, 24, 32));
        rect.set(x - hw, y - hh, x + hw, y + hh);
        cv.drawRoundRect(rect, hh, hh, fill);
        line.setStyle(Paint.Style.STROKE);
        line.setStrokeWidth(1.5f * dp);
        line.setColor(Color.argb(alpha(0.8f * dim), 235, 235, 242));
        cv.drawRoundRect(rect, hh, hh, line);
        if (label != null) {
            word.setTextAlign(Paint.Align.CENTER);
            word.setTextSize(hh * 0.95f);
            word.setColor(Color.argb(alpha(0.95f * dim), 240, 240, 245));
            cv.drawText(label, x, y + hh * 0.34f, word);
        }
    }
}
