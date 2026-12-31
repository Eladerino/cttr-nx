/*
 * GPL-3.0. The styled button sets are drawn for this port, from nothing but this code: no picture, letter or sign is the game's.
 */
package org.cttrnx.test;

import android.graphics.Bitmap;
import android.graphics.Canvas;
import android.graphics.Color;
import android.graphics.LinearGradient;
import android.graphics.Paint;
import android.graphics.Path;
import android.graphics.RadialGradient;
import android.graphics.RectF;
import android.graphics.Shader;
import android.graphics.Typeface;

/**
 * The on-screen buttons as things from the road: the menu's Button look row. Each button is painted once into a picture of its own,
 * up and pressed, and TouchPadView lays those over the game, so what a look costs does not grow with its detail.
 *
 * <p>Everything here is drawn round 0, 0 with the button's half width and half height as its measure, so a button looks the same at
 * every size the player gives it.
 */
final class PadLook {
    /* TouchSettings.LOOK's values. */
    static final int PLAIN = 0, SIGNS = 1, GARAGE = 2, BOARD = 3;
    /** The picture is this much larger than the button each way: the shadow, and the name on its lower edge. */
    static final float ROOM = 1.34f;

    private static final int INK = 0xFF1B1210, WHITE = 0xFFFFFBF0;
    private static final int GREEN = 0xFF1E9E55, RED = 0xFFD8322B, PINK = 0xFFD8569B, BLUE = 0xFF2B62C9;

    private final Paint p = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final Path path = new Path();
    private final RectF box = new RectF();
    private final Canvas cv = new Canvas();
    private float ink;  // the outline's width

    private static int shade(int c, float k) {  // darker under 1, lighter over it
        final float up = Math.max(0f, k - 1f), down = Math.min(1f, k);
        final int r = Math.round(Color.red(c) * down), g = Math.round(Color.green(c) * down), b = Math.round(Color.blue(c) * down);
        return Color.argb(Color.alpha(c), r + Math.round((255 - r) * up), g + Math.round((255 - g) * up), b + Math.round((255 - b) * up));
    }

    /** Which colour a face button's sign is. */
    private static int colourOf(int c) {
        return c == PadModel.TRIANGLEB ? GREEN : c == PadModel.CIRCLEB ? RED : c == PadModel.SQUAREB ? PINK : BLUE;
    }

    // ---- pieces ------------------------------------------------------------------------------

    private void fill(int colour) {
        p.setShader(null);
        p.setStyle(Paint.Style.FILL);
        p.setColor(colour);
    }

    private void fade(float top, float bottom, int from, int to) {
        fill(0xFFFFFFFF);
        p.setShader(new LinearGradient(0, top, 0, bottom, from, to, Shader.TileMode.CLAMP));
    }

    private void stroke(int colour, float width) {
        p.setShader(null);
        p.setStyle(Paint.Style.STROKE);
        p.setStrokeWidth(width);
        p.setStrokeJoin(Paint.Join.ROUND);
        p.setStrokeCap(Paint.Cap.ROUND);
        p.setColor(colour);
    }

    private void round(float l, float t, float r, float b, float corner) {
        box.set(l, t, r, b);
        cv.drawRoundRect(box, corner, corner, p);
    }

    /** A shape in ink, then the same a little smaller in `colour`, lit from above: the outline every piece here has. */
    private void slab(float hw, float hh, float corner, int colour) {
        fill(INK);
        round(-hw, -hh, hw, hh, corner);
        fade(-hh, hh, shade(colour, 1.18f), shade(colour, 0.82f));
        round(-hw + ink, -hh + ink, hw - ink, hh - ink, Math.max(1f, corner - ink));
    }

    private void disc(float r, int colour) {
        fill(INK);
        cv.drawCircle(0, 0, r, p);
        fade(-r, r, shade(colour, 1.18f), shade(colour, 0.82f));
        cv.drawCircle(0, 0, r - ink, p);
    }

    private void ring(float r, float width, int colour) {
        stroke(colour, width);
        cv.drawCircle(0, 0, r, p);
    }

    private void bolt(float x, float y, float r) {
        fill(INK);
        cv.drawCircle(x, y, r * 1.3f, p);
        fill(0xFFD9DCE2);
        cv.drawCircle(x, y, r, p);
        stroke(0xFF6A6E78, r * 0.45f);
        cv.drawLine(x - r * 0.55f, y - r * 0.35f, x + r * 0.55f, y + r * 0.35f, p);
    }

    /** Many-sided: `n` corners, the first `turn` degrees round from the right. */
    private void polygon(float r, int n, float turn) {
        path.reset();
        for (int i = 0; i < n; ++i) {
            final double a = Math.toRadians(turn + 360.0 * i / n);
            final float x = (float) Math.cos(a) * r, y = (float) Math.sin(a) * r;
            if (i == 0) path.moveTo(x, y);
            else path.lineTo(x, y);
        }
        path.close();
    }

    /** The PlayStation shape of a face button, inked: legible on every ground. */
    private void glyph(int c, float x, float y, float s, int colour, float width) {
        for (int pass = 0; pass < 2; ++pass) {
            stroke(pass == 0 ? INK : colour, pass == 0 ? width + ink * 1.5f : width);
            switch (c) {
                case PadModel.TRIANGLEB:
                    path.reset();
                    path.moveTo(x, y - s);
                    path.lineTo(x + s * 0.95f, y + s * 0.66f);
                    path.lineTo(x - s * 0.95f, y + s * 0.66f);
                    path.close();
                    cv.drawPath(path, p);
                    break;
                case PadModel.CIRCLEB:
                    cv.drawCircle(x, y, s * 0.86f, p);
                    break;
                case PadModel.SQUAREB:
                    box.set(x - s * 0.76f, y - s * 0.76f, x + s * 0.76f, y + s * 0.76f);
                    cv.drawRect(box, p);
                    break;
                default:
                    cv.drawLine(x - s * 0.74f, y - s * 0.74f, x + s * 0.74f, y + s * 0.74f, p);
                    cv.drawLine(x + s * 0.74f, y - s * 0.74f, x - s * 0.74f, y + s * 0.74f, p);
                    break;
            }
        }
    }

    private void words(String s, float x, float y, float size, int colour, boolean inked) {
        p.setTypeface(Typeface.create("sans-serif-condensed", Typeface.BOLD));
        p.setTextAlign(Paint.Align.CENTER);
        p.setTextSize(size);
        p.setTextScaleX(1f);
        if (inked) {
            stroke(INK, size * 0.24f);
            cv.drawText(s, x, y + size * 0.36f, p);
        }
        fill(colour);
        cv.drawText(s, x, y + size * 0.36f, p);
    }

    /** As large as fits `wide`, and no larger than `size`. */
    private float fitting(String s, float size, float wide) {
        p.setTypeface(Typeface.create("sans-serif-condensed", Typeface.BOLD));
        p.setTextSize(size);
        return Math.min(size, size * wide / Math.max(1f, p.measureText(s)));
    }

    private void checks(float l, float t, float r, float b, int rows) {
        final float each = (b - t) / rows;
        final int n = Math.max(2, Math.round((r - l) / each));
        final float wide = (r - l) / n;
        for (int i = 0; i < n; ++i)
            for (int j = 0; j < rows; ++j) {
                fill((i + j) % 2 == 0 ? INK : WHITE);
                cv.drawRect(l + i * wide, t + j * each, l + (i + 1) * wide, t + (j + 1) * each, p);
            }
    }

    private void grain(float hw, float hh, int colour) {  // a few long strokes along a plank
        stroke(colour, Math.max(1f, hh * 0.045f));
        for (int i = 0; i < 5; ++i) {
            final float y = -hh * 0.7f + hh * 0.35f * i, a = -hw * (0.85f - 0.13f * (i * 7 % 5)), b = hw * (0.3f + 0.11f * (i * 3 % 5));
            path.reset();
            path.moveTo(a, y);
            path.quadTo((a + b) / 2, y + hh * (i % 2 == 0 ? 0.07f : -0.07f), b, y);
            cv.drawPath(path, p);
        }
    }

    // ---- the buttons -------------------------------------------------------------------------

    /**
     * One button's picture. `hw`, `hh` half its size in pixels, `label` what a button without a shape of its own says, `name` what it does
     * in the game (null: not shown). The left and right stick are two pictures: the ground, and the knob with `knob`.
     */
    Bitmap paint(int look, int c, boolean race, boolean knob, boolean held, float hw, float hh, String label, String name) {
        final int w = Math.max(1, (int) Math.ceil(hw * 2 * ROOM)), h = Math.max(1, (int) Math.ceil(hh * 2 * roomDown(hw, hh)));
        final Bitmap to = Bitmap.createBitmap(w, h, Bitmap.Config.ARGB_8888);
        cv.setBitmap(to);
        cv.save();
        cv.translate(w / 2f, h / 2f);
        ink = Math.max(1.5f, Math.min(hw, hh) * (hh < hw * 0.8f ? 0.09f : 0.065f));
        final boolean stick = c == PadModel.STICK || c == PadModel.RSTICK;
        if (!stick) {  // the shadow it throws, and a pressed one sits down into it
            if (!held) {
                cv.save();
                cv.translate(0, Math.min(hw, hh) * 0.09f);
                fill(0x66000000);
                shadow(look, c, race, hw, hh);
                cv.restore();
            } else {
                cv.translate(0, Math.min(hw, hh) * 0.07f);
                cv.scale(0.95f, 0.95f);
            }
        }
        if (stick) stick(look, knob, held, hw);
        else if (c == PadModel.DPAD) dpad(look, hw);
        else if (face(c) && race && pedal(c)) pedal(look, c, hw, hh);
        else if (face(c)) face(look, c, hw);
        else plate(look, c, hw, hh, label);
        if (held && !stick) {
            p.setShader(null);
            cv.save();
            fill(0x4DFFFFFF);
            shadow(look, c, race, hw - ink, hh - ink);
            cv.restore();
        }
        if (name != null) tag(look, name, hw, hh);
        cv.restore();
        cv.setBitmap(null);
        return to;
    }

    /** The name hangs under a button: a flat one's picture needs more room for it than a round one's. */
    static float roomDown(float hw, float hh) { return Math.max(ROOM, 1f + 0.34f * Math.min(hw, hh * 2f) / hh); }

    static boolean face(int c) { return c >= PadModel.CROSSB && c <= PadModel.TRIANGLEB; }
    static boolean pedal(int c) { return c == PadModel.CROSSB || c == PadModel.SQUAREB; }

    /** The outline of a button in the colour set: its shadow, and the light on a pressed one. */
    private void shadow(int look, int c, boolean race, float hw, float hh) {
        if (c == PadModel.DPAD) {
            final float a = hw * 0.36f;
            round(-a, -hw, a, hw, hw * 0.1f);
            round(-hw, -a, hw, a, hw * 0.1f);
        } else if (face(c) && race && pedal(c)) {
            if (look == SIGNS && c == PadModel.SQUAREB) {
                polygon(Math.min(hw, hh) * 1.08f, 8, 22.5f);
                cv.drawPath(path, p);
            } else {
                round(-hw, -hh, hw, hh, Math.min(hw, hh) * 0.24f);
            }
        } else if (face(c)) {
            if (look == SIGNS && c == PadModel.TRIANGLEB) {
                warning(hw);
                cv.drawPath(path, p);
            } else if (look == SIGNS && c == PadModel.SQUAREB) {
                round(-hw * 0.9f, -hw * 0.9f, hw * 0.9f, hw * 0.9f, hw * 0.2f);
            } else {
                cv.drawCircle(0, 0, hw, p);
            }
        } else {
            round(-hw, -hh, hw, hh, hh * 0.3f);
        }
    }

    /** A warning sign's three rounded corners, point up. */
    private void warning(float r) {
        final float[] a = {0, -r * 1.08f, r * 1.1f, r * 0.8f, -r * 1.1f, r * 0.8f};
        path.reset();
        final float k = 0.16f;
        for (int i = 0; i < 3; ++i) {
            final float x = a[i * 2], y = a[i * 2 + 1], bx = a[(i * 2 + 4) % 6], by = a[(i * 2 + 5) % 6], nx = a[(i * 2 + 2) % 6], ny = a[(i * 2 + 3) % 6];
            final float sx = x + (bx - x) * k, sy = y + (by - y) * k;
            if (i == 0) path.moveTo(sx, sy);
            else path.lineTo(sx, sy);
            path.quadTo(x, y, x + (nx - x) * k, y + (ny - y) * k);
        }
        path.close();
    }

    private void face(int look, int c, float r) {
        final int colour = colourOf(c);
        final float s = r * 0.46f, w = r * 0.15f;
        if (look == SIGNS) {
            if (c == PadModel.TRIANGLEB) {  // a warning sign
                for (int pass = 0; pass < 3; ++pass) {
                    warning(pass == 0 ? r : pass == 1 ? r - ink * 1.5f : r * 0.76f);
                    if (pass < 2) fill(pass == 0 ? INK : WHITE);
                    else fade(-r, r, shade(colour, 1.18f), shade(colour, 0.82f));
                    cv.drawPath(path, p);
                }
                glyph(c, 0, r * 0.16f, r * 0.34f, WHITE, r * 0.12f);
            } else if (c == PadModel.SQUAREB) {  // a square one
                final float q = r * 0.9f;
                slab(q, q, r * 0.2f, WHITE);
                fade(-q, q, shade(colour, 1.18f), shade(colour, 0.82f));
                round(-q * 0.82f, -q * 0.82f, q * 0.82f, q * 0.82f, r * 0.12f);
                glyph(c, 0, 0, s, WHITE, w);
            } else {  // round ones
                disc(r, WHITE);
                fade(-r, r, shade(colour, 1.18f), shade(colour, 0.82f));
                cv.drawCircle(0, 0, r * 0.82f, p);
                glyph(c, 0, 0, s, WHITE, w);
            }
        } else if (look == GARAGE) {  // a wheel: tread, wall, hubcap
            fill(INK);
            for (int i = 0; i < 20; ++i) {
                cv.save();
                cv.rotate(i * 18f);
                round(-r * 0.095f, -r, r * 0.095f, -r * 0.8f, r * 0.03f);
                cv.restore();
            }
            fill(0xFF2A2C32);
            cv.drawCircle(0, 0, r * 0.93f, p);
            ring(r * 0.84f, r * 0.035f, 0xFF50545E);
            ring(r * 0.75f, r * 0.05f, colour);
            fill(0xFFFFFFFF);
            p.setShader(new LinearGradient(-r * 0.5f, -r * 0.6f, r * 0.5f, r * 0.6f, new int[] {0xFFF4F6FA, 0xFFA9AFBC, 0xFFE4E7EE, 0xFF7E8592},
                    new float[] {0f, 0.42f, 0.58f, 1f}, Shader.TileMode.CLAMP));
            cv.drawCircle(0, 0, r * 0.68f, p);
            ring(r * 0.68f, ink * 0.8f, INK);
            for (int i = 0; i < 5; ++i) {
                final double a = Math.toRadians(-90 + 72 * i);
                fill(0xFF4A4F5A);
                cv.drawCircle((float) Math.cos(a) * r * 0.57f, (float) Math.sin(a) * r * 0.57f, r * 0.045f, p);
            }
            glyph(c, 0, 0, r * 0.36f, shade(colour, 1.15f), r * 0.13f);
        } else {  // painted wood with a gold rim, like the menu
            disc(r, 0xFFF0A818);
            fade(-r, 0, 0xFFFFE680, 0xFFF0A818);
            cv.drawCircle(0, 0, r - ink * 1.6f, p);
            fill(INK);
            cv.drawCircle(0, 0, r * 0.8f, p);
            fade(-r * 0.8f, r * 0.8f, 0xFF9E3B22, 0xFF5E1A10);
            cv.drawCircle(0, 0, r * 0.8f - ink * 0.8f, p);
            cv.save();
            path.reset();
            path.addCircle(0, 0, r * 0.75f, Path.Direction.CW);
            cv.clipPath(path);
            grain(r * 0.75f, r * 0.75f, 0x38200806);
            cv.restore();
            glyph(c, 0, 0, s, shade(colour, 1.3f), w);
        }
    }

    private void pedal(int look, int c, float hw, float hh) {
        final int colour = colourOf(c);
        final float q = Math.min(hw, hh), corner = q * 0.24f;
        if (look == SIGNS) {
            if (c == PadModel.SQUAREB) {  // the brake is a stop sign's eight sides
                for (int pass = 0; pass < 3; ++pass) {
                    polygon(q * 1.08f - (pass == 0 ? 0 : pass == 1 ? ink * 1.2f : q * 0.17f), 8, 22.5f);
                    if (pass < 2) fill(pass == 0 ? INK : WHITE);
                    else fade(-q, q, shade(colour, 1.18f), shade(colour, 0.82f));
                    cv.drawPath(path, p);
                }
                glyph(c, 0, 0, q * 0.42f, WHITE, q * 0.14f);
            } else {  // the gas a motorway board, straight ahead
                slab(hw, hh, corner, WHITE);
                fade(-hh, hh, shade(colour, 1.18f), shade(colour, 0.82f));
                round(-hw * 0.87f, -hh * 0.88f, hw * 0.87f, hh * 0.88f, corner * 0.7f);
                fill(0x40FFFFFF);
                path.reset();
                path.moveTo(0, -hh * 0.78f);
                path.lineTo(hw * 0.52f, -hh * 0.2f);
                path.lineTo(hw * 0.22f, -hh * 0.2f);
                path.lineTo(hw * 0.22f, hh * 0.76f);
                path.lineTo(-hw * 0.22f, hh * 0.76f);
                path.lineTo(-hw * 0.22f, -hh * 0.2f);
                path.lineTo(-hw * 0.52f, -hh * 0.2f);
                path.close();
                cv.drawPath(path, p);
                glyph(c, 0, hh * 0.04f, q * 0.42f, WHITE, q * 0.14f);
            }
        } else if (look == GARAGE) {  // steel with rubber on it
            slab(hw, hh, corner, 0xFFB4BAC6);
            fill(INK);
            round(-hw * 0.82f, -hh * 0.84f, hw * 0.82f, hh * 0.84f, corner * 0.6f);
            fill(0xFF30333B);
            round(-hw * 0.82f + ink, -hh * 0.84f + ink, hw * 0.82f - ink, hh * 0.84f - ink, corner * 0.5f);
            stroke(0xFF565B67, hh * 0.05f);
            for (int i = -3; i <= 3; ++i) cv.drawLine(-hw * 0.62f, i * hh * 0.21f, hw * 0.62f, i * hh * 0.21f, p);
            fill(0xFF30333B);
            cv.drawCircle(0, 0, q * 0.56f, p);
            ring(q * 0.56f, q * 0.05f, colour);
            glyph(c, 0, 0, q * 0.33f, shade(colour, 1.2f), q * 0.12f);
        } else {  // a plank with a chequered head
            slab(hw, hh, corner, 0xFF8E3220);
            cv.save();
            path.reset();
            box.set(-hw + ink, -hh + ink, hw - ink, hh - ink);
            path.addRoundRect(box, corner - ink, corner - ink, Path.Direction.CW);
            cv.clipPath(path);
            grain(hw * 0.95f, hh, 0x38200806);
            checks(-hw, -hh, hw, -hh * 0.7f, 2);
            fill(INK);
            cv.drawRect(-hw, -hh * 0.7f, hw, -hh * 0.7f + ink * 0.8f, p);
            cv.restore();
            stroke(0xFFF6B820, ink);
            round(-hw + ink * 1.4f, -hh + ink * 1.4f, hw - ink * 1.4f, hh - ink * 1.4f, corner - ink);
            glyph(c, 0, hh * 0.12f, q * 0.42f, shade(colour, 1.3f), q * 0.14f);
        }
    }

    /** The shoulders and the small buttons: number plates, tool tags, gold letters on a plank. */
    private void plate(int look, int c, float hw, float hh, String label) {
        final boolean shoulder = c >= PadModel.L1B && c <= PadModel.R3B, small = !shoulder;
        final float corner = hh * 0.3f;
        final int ink2;
        if (look == SIGNS) {
            if (small) {  // a green road board
                slab(hw, hh, corner, WHITE);
                fade(-hh, hh, 0xFF23A35C, 0xFF157040);
                round(-hw + ink * 1.9f, -hh + ink * 1.9f, hw - ink * 1.9f, hh - ink * 1.9f, corner * 0.6f);
                ink2 = WHITE;
            } else {  // a number plate
                slab(hw, hh, corner, 0xFFFFCB2E);
                stroke(INK, ink * 0.8f);
                round(-hw + ink * 2.4f, -hh + ink * 2.4f, hw - ink * 2.4f, hh - ink * 2.4f, corner * 0.5f);
                if (hw > hh * 1.5f) {
                    bolt(-hw * 0.76f, 0, hh * 0.13f);
                    bolt(hw * 0.76f, 0, hh * 0.13f);
                }
                ink2 = INK;
            }
        } else if (look == GARAGE) {
            slab(hw, hh, corner, small ? 0xFFC93A2B : 0xFFB4BAC6);
            if (shoulder && hw > hh * 1.5f) {
                bolt(-hw * 0.78f, 0, hh * 0.15f);
                bolt(hw * 0.78f, 0, hh * 0.15f);
            }
            fill(0x40FFFFFF);
            round(-hw + ink * 1.8f, -hh + ink * 1.6f, hw - ink * 1.8f, -hh * 0.3f, corner * 0.5f);
            ink2 = small ? WHITE : INK;
        } else {
            slab(hw, hh, corner, 0xFF8E3220);
            grain(hw * 0.9f, hh * 0.8f, 0x38200806);
            stroke(0xFFF6B820, ink * 0.9f);
            round(-hw + ink * 1.5f, -hh + ink * 1.5f, hw - ink * 1.5f, hh - ink * 1.5f, corner * 0.7f);
            ink2 = 0xFFFFD84A;
        }
        if (label == null) {  // the menu's three lines
            for (int i = -1; i <= 1; ++i) {
                stroke(look == BOARD ? INK : 0, hh * 0.3f);
                if (look == BOARD) cv.drawLine(-hw * 0.45f, i * hh * 0.38f, hw * 0.45f, i * hh * 0.38f, p);
            }
            for (int i = -1; i <= 1; ++i) {
                stroke(ink2, hh * 0.16f);
                cv.drawLine(-hw * 0.45f, i * hh * 0.38f, hw * 0.45f, i * hh * 0.38f, p);
            }
            return;
        }
        final float room = shoulder && hw > hh * 1.5f && look != BOARD ? hw * 1.2f : hw * 1.62f;
        words(label, 0, 0, fitting(label, hh * (shoulder ? 1.3f : 1.05f), room), ink2, look == BOARD);
    }

    private void dpad(int look, float r) {
        final float a = r * 0.36f, corner = r * 0.1f;
        final int body = look == SIGNS ? BLUE : look == GARAGE ? 0xFF3A3E48 : 0xFF8E3220;
        final int edge = look == SIGNS ? WHITE : look == GARAGE ? 0xFFB4BAC6 : 0xFFF6B820;
        final int arrow = look == BOARD ? 0xFFFFD84A : WHITE;
        final float[] in = {0, ink, ink * 2.6f};
        for (int pass = 0; pass < 3; ++pass) {
            if (pass < 2) fill(pass == 0 ? INK : edge);
            else fade(-r, r, shade(body, 1.18f), shade(body, 0.82f));
            final float d = in[pass];
            round(-a + d, -r + d, a - d, r - d, corner);
            round(-r + d, -a + d, r - d, a - d, corner);
        }
        if (look == GARAGE) {  // chequer plate
            stroke(0x55AEB4C0, r * 0.03f);
            for (int i = -4; i <= 4; ++i)
                for (int j = -4; j <= 4; ++j) {
                    final float x = i * r * 0.21f, y = j * r * 0.21f, k = r * 0.05f * ((i + j) % 2 == 0 ? 1 : -1);
                    if (Math.abs(x) > a * 0.75f && Math.abs(y) > a * 0.75f) continue;
                    cv.drawLine(x - r * 0.05f, y - k, x + r * 0.05f, y + k, p);
                }
        }
        for (int i = 0; i < 4; ++i) {
            cv.save();
            cv.rotate(90f * i);
            path.reset();
            path.moveTo(0, -r * 0.8f);
            path.lineTo(r * 0.19f, -r * 0.53f);
            path.lineTo(-r * 0.19f, -r * 0.53f);
            path.close();
            stroke(INK, ink * 1.4f);
            cv.drawPath(path, p);
            fill(arrow);
            cv.drawPath(path, p);
            cv.restore();
        }
        if (look != GARAGE) return;
        bolt(0, 0, r * 0.1f);
    }

    private void stick(int look, boolean knob, boolean held, float r) {
        if (!knob) {
            if (look == SIGNS) {  // a roundabout: road, its lane line, its kerb
                fill(INK);
                cv.drawCircle(0, 0, r, p);
                fill(0xFF565A63);
                cv.drawCircle(0, 0, r - ink, p);
                ring(r * 0.9f, ink * 0.7f, WHITE);
                for (int i = 0; i < 12; ++i) {
                    stroke(0xFFFFCB2E, r * 0.045f);
                    box.set(-r * 0.74f, -r * 0.74f, r * 0.74f, r * 0.74f);
                    cv.drawArc(box, i * 30f, 16f, false, p);
                }
            } else if (look == GARAGE) {  // a tyre lying flat
                fill(INK);
                for (int i = 0; i < 32; ++i) {
                    cv.save();
                    cv.rotate(i * 11.25f);
                    round(-r * 0.055f, -r, r * 0.055f, -r * 0.85f, r * 0.02f);
                    cv.restore();
                }
                fill(0xFF2A2C32);
                cv.drawCircle(0, 0, r * 0.95f, p);
                ring(r * 0.86f, r * 0.025f, 0xFF50545E);
                ring(r * 0.72f, r * 0.025f, 0xFF50545E);
                fill(0xFF17181C);
                cv.drawCircle(0, 0, r * 0.62f, p);
            } else {  // wood in a chequered ring
                fill(INK);
                cv.drawCircle(0, 0, r, p);
                for (int i = 0; i < 24; ++i) {
                    stroke(i % 2 == 0 ? WHITE : INK, r * 0.12f);
                    p.setStrokeCap(Paint.Cap.BUTT);
                    box.set(-r * 0.91f, -r * 0.91f, r * 0.91f, r * 0.91f);
                    cv.drawArc(box, i * 15f, 15f, false, p);
                }
                ring(r * 0.84f, ink * 0.7f, 0xFFF6B820);
                fade(-r, r, 0xFF6E2415, 0xFF43110A);
                cv.drawCircle(0, 0, r * 0.82f, p);
            }
            return;
        }
        final float k = r * 0.52f, lit = held ? 1.12f : 1f;
        fill(0x55000000);
        cv.drawCircle(0, k * 0.1f, k * 1.04f, p);
        if (look == BOARD) {  // a gold knob
            disc(k, shade(0xFFF0A818, lit));
            fill(0);
            p.setColor(0xFFFFFFFF);
            p.setShader(new RadialGradient(-k * 0.25f, -k * 0.35f, k * 1.1f, 0xFFFFF0A0, 0x00FFF0A0, Shader.TileMode.CLAMP));
            cv.drawCircle(0, 0, k - ink, p);
            ring(k * 0.62f, ink * 0.8f, 0xFFB06A08);
            return;
        }
        // a steering wheel: rim, three spokes, boss
        final int rim = look == SIGNS ? 0xFFD8322B : 0xFF3A3E48, spoke = look == SIGNS ? 0xFFF1F2F5 : 0xFFC9CED9;
        ring(k * 0.84f, k * 0.32f, INK);
        for (int pass = 0; pass < 2; ++pass)
            for (int i = 0; i < 3; ++i) {
                final double a = Math.toRadians(i == 0 ? 90 : i == 1 ? 190 : -10);
                stroke(pass == 0 ? INK : shade(spoke, lit), pass == 0 ? k * 0.32f : k * 0.18f);
                cv.drawLine(0, 0, (float) Math.cos(a) * k * 0.7f, (float) Math.sin(a) * k * 0.7f, p);
            }
        ring(k * 0.84f, k * 0.2f, shade(rim, lit));
        box.set(-k * 0.84f, -k * 0.84f, k * 0.84f, k * 0.84f);
        stroke(shade(rim, 1.5f), k * 0.06f);
        cv.drawArc(box, 200f, 100f, false, p);
        fill(INK);
        cv.drawCircle(0, 0, k * 0.34f, p);
        fill(look == SIGNS ? 0xFFFFCB2E : 0xFFC93A2B);
        cv.drawCircle(0, 0, k * 0.34f - ink * 0.7f, p);
    }

    /** What the button does, on a tag over its lower edge. */
    private void tag(int look, String name, float hw, float hh) {
        final float size = Math.min(hw, hh * 2f) * 0.36f;
        p.setTypeface(Typeface.create("sans-serif-condensed", Typeface.BOLD));
        p.setTextSize(size);
        final float w = Math.min(hw * ROOM - 1f, p.measureText(name) / 2f + size * 0.42f), h = size * 0.62f, y = hh + size * 0.12f;
        cv.save();
        cv.translate(0, y);
        fill(INK);
        round(-w, -h, w, h, h * 0.45f);
        fill(look == SIGNS ? WHITE : look == GARAGE ? 0xFFFFCB2E : 0xFFF3DFAE);
        round(-w + ink * 0.7f, -h + ink * 0.7f, w - ink * 0.7f, h - ink * 0.7f, h * 0.35f);
        words(name, 0, 0, fitting(name, size, (w - ink * 1.4f) * 2f), INK, false);
        cv.restore();
    }
}
