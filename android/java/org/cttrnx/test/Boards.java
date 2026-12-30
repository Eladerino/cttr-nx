package org.cttrnx.test;

import android.graphics.Canvas;
import android.graphics.Color;
import android.graphics.ColorFilter;
import android.graphics.LinearGradient;
import android.graphics.Paint;
import android.graphics.Path;
import android.graphics.PixelFormat;
import android.graphics.PorterDuff;
import android.graphics.PorterDuffXfermode;
import android.graphics.Rect;
import android.graphics.Shader;
import android.graphics.drawable.Drawable;

import java.util.Random;

/**
 * What the setup page is made of: the painted boards, parchment and gold
 * of the game's own menu (host/touchboard.inl and the Signboard pieces in
 * host/quickmenu.cpp), drawn here with Android's canvas because the page
 * comes before the game does. The colours are that menu's.
 */
final class Boards extends Drawable {
    static final int INK = Color.rgb(38, 16, 10), CREAM = Color.rgb(255, 240, 205),
        PARCH_INK = Color.rgb(92, 50, 22), HEAD_INK = Color.rgb(62, 28, 16),
        RED = Color.rgb(214, 46, 30), GREEN = Color.rgb(58, 148, 52), GOLD = Color.rgb(255, 226, 70),
        GOLD_LOW = Color.rgb(250, 168, 0), WHITE = Color.rgb(245, 240, 225);
    private static final int PARCH = Color.rgb(246, 226, 178), PARCH_LOW = Color.rgb(236, 210, 156),
        SEAM = Color.rgb(98, 33, 20), SEAM_LIT = Color.argb(120, 196, 108, 58), GRAIN = Color.argb(150, 174, 99, 40),
        NAIL = Color.rgb(205, 190, 160), CYAN = Color.rgb(90, 214, 246), BLACK = Color.rgb(24, 20, 18);
    private static final int[] WOOD = {
        Color.rgb(148, 54, 34), Color.rgb(140, 50, 31), Color.rgb(156, 60, 36), Color.rgb(135, 46, 30)};

    private enum Kind { WALL, PARCHMENT, BUTTON, DISC, LOGO, CHECKER }

    private final Kind kind;
    private final float dp;
    private final int top, low, seed;
    private final Paint paint = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final Path path = new Path();
    private boolean down, lit;

    private Boards(Kind kind, float dp, int top, int low, int seed) {
        this.kind = kind;
        this.dp = dp;
        this.top = top;
        this.low = low;
        this.seed = seed;
        paint.setStrokeCap(Paint.Cap.ROUND);
        paint.setStrokeJoin(Paint.Join.ROUND);
    }

    /** The wall of boards behind everything. */
    static Boards wall(float dp) { return new Boards(Kind.WALL, dp, 0, 0, 7); }
    /** A torn sheet nailed to it. */
    static Boards parchment(float dp, int seed) { return new Boards(Kind.PARCHMENT, dp, PARCH, PARCH_LOW, seed); }
    /** A button: it goes down onto its shadow while pressed, and wears a white rim while a pad is on it. */
    static Boards gold(float dp) { return new Boards(Kind.BUTTON, dp, GOLD, GOLD_LOW, 0); }
    static Boards board(float dp) { return new Boards(Kind.BUTTON, dp, Color.rgb(128, 48, 30), Color.rgb(98, 34, 22), 0); }
    /** A step's round number plate. */
    static Boards disc(float dp, int top, int low) { return new Boards(Kind.DISC, dp, top, low, 0); }
    /** The menu's CTTR lettering. */
    static Boards logo(float dp) { return new Boards(Kind.LOGO, dp, GOLD, GOLD_LOW, 0); }
    static Boards checker(float dp) { return new Boards(Kind.CHECKER, dp, 0, 0, 0); }

    @Override
    public void draw(Canvas c) {
        final Rect b = getBounds();
        switch (kind) {
            case WALL: wall(c, b); break;
            case PARCHMENT: parchment(c, b); break;
            case BUTTON: button(c, b); break;
            case DISC: disc(c, b); break;
            case LOGO: logo(c, b); break;
            case CHECKER: checker(c, b); break;
        }
    }

    private Paint fill(int colour) {
        paint.setStyle(Paint.Style.FILL);
        paint.setShader(null);
        paint.setColor(colour);
        return paint;
    }

    private Paint line(int colour, float width) {
        fill(colour);
        paint.setStyle(Paint.Style.STROKE);
        paint.setStrokeWidth(width);
        return paint;
    }

    private Paint blend(int from, int to, float y0, float y1) {
        fill(Color.BLACK);
        paint.setShader(new LinearGradient(0, y0, 0, y1, from, to, Shader.TileMode.CLAMP));
        return paint;
    }

    private void wall(Canvas c, Rect b) {
        final Random rnd = new Random(seed);
        final float plank = 64 * dp;
        int n = 0;
        for (float y = b.top; y < b.bottom; y += plank, ++n) {
            c.drawRect(b.left, y, b.right, y + plank, fill(WOOD[n % WOOD.length]));
            for (int g = 0; g < 5; ++g) {
                final float gy = y + (6 + rnd.nextFloat() * 52) * dp, gx = b.left + rnd.nextFloat() * b.width();
                c.drawLine(gx, gy, gx + (30 + rnd.nextFloat() * 110) * dp, gy + (rnd.nextFloat() * 2 - 1) * dp, line(GRAIN, 1.2f * dp));
            }
            c.drawLine(b.left, y + 0.5f * dp, b.right, y + 0.5f * dp, line(SEAM_LIT, dp));
            c.drawLine(b.left, y + plank - dp, b.right, y + plank - dp, line(SEAM, 1.8f * dp));
            nail(c, b.left + 9 * dp, y + plank / 2);
            nail(c, b.right - 9 * dp, y + plank / 2);
        }
    }

    private void nail(Canvas c, float x, float y) {
        c.drawCircle(x, y, 3 * dp, fill(HEAD_INK));
        c.drawCircle(x - 0.6f * dp, y - 0.6f * dp, 2 * dp, fill(NAIL));
    }

    private void parchment(Canvas c, Rect b) {
        final float l = b.left + 2 * dp, t = b.top + 2 * dp, r = b.right - 2 * dp, d = b.bottom - 5 * dp;
        torn(l, t, r, d);
        c.save();
        c.translate(0, 3 * dp);
        c.drawPath(path, fill(Color.argb(120, 20, 8, 4)));
        c.restore();
        c.drawPath(path, blend(top, low, t, d));
        c.drawPath(path, line(INK, 1.8f * dp));
        nail(c, l + 9 * dp, t + 9 * dp);
        nail(c, r - 9 * dp, t + 9 * dp);
    }

    /** A sheet whose edges stray by up to a couple of dp, the same way each time it is drawn. */
    private void torn(float l, float t, float r, float b) {
        final Random rnd = new Random(seed);
        final float step = 34 * dp;
        path.rewind();
        path.moveTo(l, t);
        for (float x = l + step; x < r - step / 2; x += step) path.lineTo(x, t + rnd.nextFloat() * 2 * dp);
        path.lineTo(r, t);
        for (float y = t + step; y < b - step / 2; y += step) path.lineTo(r - rnd.nextFloat() * 2 * dp, y);
        path.lineTo(r, b);
        for (float x = r - step; x > l + step / 2; x -= step) path.lineTo(x, b - rnd.nextFloat() * 2.4f * dp);
        path.lineTo(l, b);
        for (float y = b - step; y > t + step / 2; y -= step) path.lineTo(l + rnd.nextFloat() * 2 * dp, y);
        path.close();
    }

    private void button(Canvas c, Rect b) {
        final float edge = 2.4f * dp, drop = 4 * dp, push = down ? 3 * dp : 0, round = 11 * dp;
        final float l = b.left + edge / 2, t = b.top + edge / 2 + push, r = b.right - edge / 2, d = b.bottom - drop - edge / 2 + push;
        c.drawRoundRect(b.left, b.top + drop, b.right, b.bottom, round, round, fill(Color.argb(170, 20, 8, 4)));
        c.drawRoundRect(l, t, r, d, round, round, blend(top, low, t, d));
        if (lit) c.drawRoundRect(l + 2.4f * dp, t + 2.4f * dp, r - 2.4f * dp, d - 2.4f * dp, round - 2 * dp, round - 2 * dp, line(WHITE, 2.4f * dp));
        c.drawRoundRect(l, t, r, d, round, round, line(INK, edge));
    }

    private void disc(Canvas c, Rect b) {
        final float x = b.exactCenterX(), y = b.exactCenterY() - 1.5f * dp, r = Math.min(b.width(), b.height()) / 2f - 3 * dp;
        c.drawCircle(x, y + 3 * dp, r + dp, fill(Color.argb(120, 20, 8, 4)));
        c.drawCircle(x, y, r, blend(top, low, y - r, y + r));
        c.drawCircle(x, y, r, line(INK, 2 * dp));
    }

    // The strokes of host/quickmenu.cpp's title(), in its units: letters 5
    // wide and 7 tall, 8 apart, each bobbing the other way from the last.
    private static final float[][] C = {{5, 1.2f, 4, 0, 1.2f, 0, 0, 1.2f, 0, 5.8f, 1.2f, 7, 4, 7, 5, 5.8f}};
    private static final float[][] T = {{0, 0, 5, 0}, {2.5f, 0, 2.5f, 7}};
    private static final float[][] R = {{0, 7, 0, 0, 3.8f, 0, 5, 1.1f, 5, 2.5f, 3.8f, 3.6f, 0, 3.6f}, {2.6f, 3.6f, 5, 7}};
    private static final float[][][] WORD = {C, T, T, R};
    private static final float STROKE = 1.55f, RIM = STROKE + 3.6f, ACROSS = 3 * 8 + 5 + RIM, TALL = 7 + 0.36f + RIM;

    private void logo(Canvas c, Rect b) {
        final float u = Math.min(b.width() / ACROSS, b.height() / TALL);
        final float x0 = b.exactCenterX() - 29 * u / 2, y0 = b.exactCenterY() - 7 * u / 2;
        path.rewind();
        for (int i = 0; i < WORD.length; ++i) {
            final float ox = x0 + i * 8 * u, oy = y0 + (i % 2 == 1 ? 0.18f : -0.18f) * u;
            for (float[] s : WORD[i]) {
                path.moveTo(ox + s[0] * u, oy + s[1] * u);
                for (int k = 2; k < s.length; k += 2) path.lineTo(ox + s[k] * u, oy + s[k + 1] * u);
            }
        }
        c.drawPath(path, line(CYAN, RIM * u));
        c.drawPath(path, line(INK, (STROKE + 1.8f) * u));
        // The gleam is the letter itself showing above a copy slid down over it.
        final int layer = c.saveLayer(b.left, b.top, b.right, b.bottom, null);
        c.drawPath(path, line(Color.rgb(255, 250, 200), STROKE * u));
        c.translate(0, 0.45f * u);
        blend(top, low, y0, y0 + 7 * u);
        paint.setStyle(Paint.Style.STROKE);
        paint.setStrokeWidth(STROKE * u);
        paint.setXfermode(new PorterDuffXfermode(PorterDuff.Mode.SRC_ATOP));
        c.drawPath(path, paint);
        paint.setXfermode(null);
        c.restoreToCount(layer);
    }

    private void checker(Canvas c, Rect b) {
        final float cell = b.height() / 2f;
        final int across = Math.max(1, (int) (b.width() / cell));
        final float x0 = b.left + (b.width() - across * cell) / 2;
        c.drawRect(x0, b.top, x0 + across * cell, b.bottom, fill(WHITE));
        fill(BLACK);
        for (int i = 0; i < across; ++i) {
            final float y = b.top + (i % 2) * cell;
            c.drawRect(x0 + i * cell, y, x0 + (i + 1) * cell, y + cell, paint);
        }
    }

    @Override public boolean isStateful() { return kind == Kind.BUTTON; }

    @Override
    protected boolean onStateChange(int[] state) {
        boolean pressed = false, focused = false;
        for (int s : state) {
            pressed |= s == android.R.attr.state_pressed;
            focused |= s == android.R.attr.state_focused;
        }
        if (kind != Kind.BUTTON || (pressed == down && focused == lit)) return false;
        down = pressed;
        lit = focused;
        invalidateSelf();
        return true;
    }

    @Override public void setAlpha(int alpha) {}
    @Override public void setColorFilter(ColorFilter filter) {}
    @Override public int getOpacity() { return PixelFormat.TRANSLUCENT; }
}
