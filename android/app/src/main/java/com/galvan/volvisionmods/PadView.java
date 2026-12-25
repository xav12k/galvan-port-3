package com.galvan.volvisionmods;

import android.content.Context;
import android.content.SharedPreferences;
import android.graphics.Canvas;
import android.graphics.Color;
import android.graphics.LinearGradient;
import android.graphics.Paint;
import android.graphics.Path;
import android.graphics.RectF;
import android.graphics.Shader;
import android.graphics.Typeface;
import android.util.SparseArray;
import android.view.InputDevice;
import android.view.MotionEvent;
import android.view.View;

/**
 * GALVAN's touch controls, all drawn by code. Shadow Xavier's layout: round glass buttons with a green edge, a picture and
 * the action's name. Each one presses a gamepad button or a key (the player can change which, and move it: hold the star).
 * The star switches to a whole gamepad and back. The two sticks are not drawn: a thumb put down anywhere on the left half
 * (not on a button) moves, on the right half looks; the stick's middle is where the thumb came down and follows it when it
 * goes too far. A thumb that holds a button on the right half can look around too. A short tap on a free place is a mouse
 * click (the game's menus).
 */
public class PadView extends View {
    static final int DPAD_UP = 0x1, DPAD_DOWN = 0x2, DPAD_LEFT = 0x4, DPAD_RIGHT = 0x8;
    static final int START = 0x10, BACK = 0x20, LS = 0x40, RS = 0x80, LB = 0x100, RB = 0x200;
    static final int A = 0x1000, B = 0x2000, X = 0x4000, Y = 0x8000;
    static final int LT = 1 << 16, RT = 1 << 17, KEY = 1 << 24;          // KEY | a Windows key code: a key, not the gamepad

    private static final String[] BIND_NAMES = { "A", "B", "X", "Y", "LB", "RB", "LT", "RT", "L3", "R3", "Up", "Down", "Left", "Right", "Select", "Start",
        "Space", "Shift", "Ctrl", "Alt", "Tab", "Q", "E", "R", "F", "C", "V", "X key", "Z", "G", "T", "1", "2", "3", "4", "Esc" };
    private static final int[] BINDS = { A, B, X, Y, LB, RB, LT, RT, LS, RS, DPAD_UP, DPAD_DOWN, DPAD_LEFT, DPAD_RIGHT, BACK, START,
        KEY | 0x20, KEY | 0x10, KEY | 0x11, KEY | 0x12, KEY | 0x09, KEY | 'Q', KEY | 'E', KEY | 'R', KEY | 'F', KEY | 'C', KEY | 'V', KEY | 'X', KEY | 'Z',
        KEY | 'G', KEY | 'T', KEY | '1', KEY | '2', KEY | '3', KEY | '4', KEY | 0x1B };
    private static String bindName(int b) { for (int i = 0; i < BINDS.length; i++) if (BINDS[i] == b) return BIND_NAMES[i]; return "?"; }

    private static final int USE = 0, MINUS = 1, STAR = 2, MENU = 3, LOCK = 4, JUMP = 5, ATTACK = 6, ABILITY = 7, TRANSFORM = 8, DODGE = 9, RUN = 10, PADKEY = 11, ABILITY2 = 12, KEYS = 13;
    private static final class Btn {
        final String label; final int icon, bind0; final float px, py, pr;      // place in the 1088 x 540 design
        int bind; float cx, cy, r; Shader glass; Path gloss;                     // round ones
        final RectF box = new RectF(); Path shape;                               // the gamepad's
        Btn(String label, int icon, int bind, float px, float py, float pr) { this.label = label; this.icon = icon; this.bind = bind0 = bind; this.px = px; this.py = py; this.pr = pr; }
    }
    private static Btn key(String l, int bind) { return new Btn(l, PADKEY, bind, 0, 0, 0); }

    private final Btn[] round = {
        new Btn("USE", USE, Y, 81, 109, 36), new Btn("", MINUS, BACK, 470, 40, 21), new Btn("", STAR, 0, 544, 40, 24), new Btn("", MENU, START, 618, 40, 21),
        new Btn("", KEYS, 0, 686, 40, 21),
        new Btn("LOCK ON", LOCK, RS, 885, 74, 34), new Btn("JUMP", JUMP, A, 990, 174, 54), new Btn("ATTACK", ATTACK, X, 868, 264, 61),
        new Btn("ABILITY", ABILITY, LT, 1007, 295, 44), new Btn("ABILITY 2", ABILITY2, Y, 777, 190, 40),
        new Btn("TRANSFORM", TRANSFORM, RB, 765, 384, 59),
        new Btn("DODGE", DODGE, B, 900, 402, 46), new Btn("RUN", RUN, LS, 1005, 449, 53),
    };
    private final Btn[] pad = {
        key("A", A), key("B", B), key("X", X), key("Y", Y), key("LB", LB), key("RB", RB), key("LT", LT), key("RT", RT),
        key("L3", LS), key("R3", RS), key("", DPAD_UP), key("", DPAD_DOWN), key("", DPAD_LEFT), key("", DPAD_RIGHT),
    };
    private static final Btn MOVE = key("", 0), LOOK = key("", 0), NOTHING = key("", 0), TOGGLE = key("", 0);

    private final Paint fill = new Paint(Paint.ANTI_ALIAS_FLAG), stroke = new Paint(Paint.ANTI_ALIAS_FLAG),
            text = new Paint(Paint.ANTI_ALIAS_FLAG), edge = new Paint(Paint.ANTI_ALIAS_FLAG);
    private static final int GREEN = 0xFF41C41F, LINE = 0xFF7DFF3A, LIME = 0xFFE4FF5A, DARK = 0xFF052408, ICON = 0xFFE4E4E6;
    private final RectF toggle = new RectF(), tmp = new RectF();
    private final SharedPreferences prefs;
    private float u, k, reach;
    private boolean shown, full, hint;                          // hint: until the first drag, once per install
    private final SparseArray<Btn> owner = new SparseArray<>();

    /* moving buttons and choosing what they press */
    private boolean edit, dragged;
    private Btn drag, pick;
    private float dragX, dragY;
    private final Runnable holdStar = () -> { release(); edit = true; full = false; drag = pick = null; invalidate(); };

    /** a stick that lies where the thumb came down */
    private final class Stick {
        float cx, cy, x, y; int id = -1; long t0; boolean moved, onBtn;
        void down(int pid, float px, float py, long t) { id = pid; cx = px; cy = py; x = y = 0; t0 = t; moved = onBtn = false; }
        void up() { id = -1; x = y = 0; }
        /** @return whether the values are new */
        boolean move(float px, float py, float reach) {
            float dx = px - cx, dy = py - cy, m = (float) Math.hypot(dx, dy), dead = reach * (onBtn ? 0.45f : 0.12f);
            float ox = x, oy = y;
            if (m > dead) moved = true;
            if (m <= dead) { x = y = 0; }
            else {
                if (m > reach) { cx += dx * (1 - reach / m); cy += dy * (1 - reach / m); }     // the middle follows the thumb
                float v = Math.min(1f, (m - dead) / (reach - dead));
                x = dx / m * v; y = -dy / m * v;
            }
            return ox != x || oy != y;
        }
    }
    private final Stick left = new Stick(), right = new Stick();

    private static boolean hasHardwareGamepad() {
        for (int id : InputDevice.getDeviceIds()) {
            InputDevice d = InputDevice.getDevice(id);
            if (d == null || d.isVirtual()) continue;
            String nm = d.getName() != null ? d.getName().toLowerCase(java.util.Locale.ROOT) : "";
            if (nm.contains("fpc") || nm.contains("fingerprint") || nm.contains("uinput") || nm.contains("gpio"))
                continue;
            int src = d.getSources();
            if ((src & InputDevice.SOURCE_GAMEPAD) == InputDevice.SOURCE_GAMEPAD
                    || (src & InputDevice.SOURCE_JOYSTICK) == InputDevice.SOURCE_JOYSTICK) {
                return true;
            }
        }
        return false;
    }

    public void hideForGamepad() {
        if (shown) {
            shown = false;
            release();
            invalidate();
        }
    }

    public PadView(Context c, String touchMode) {
        super(c);
        prefs = c.getSharedPreferences(Launcher.PREFS, Context.MODE_PRIVATE);
        hint = !prefs.getBoolean("pad_known", false);
        if ("on".equals(touchMode)) shown = true;
        else if ("off".equals(touchMode)) shown = false;
        else shown = !hasHardwareGamepad();
        for (Btn b : round) b.bind = prefs.getInt("pad_bind_" + b.icon, b.bind0);
        fill.setStyle(Paint.Style.FILL);
        stroke.setStyle(Paint.Style.STROKE); stroke.setStrokeJoin(Paint.Join.ROUND); stroke.setStrokeCap(Paint.Cap.ROUND);
        Typeface bold = Typeface.create("sans-serif-condensed", Typeface.BOLD);
        text.setTextAlign(Paint.Align.CENTER); text.setTypeface(bold);
        edge.setTextAlign(Paint.Align.CENTER); edge.setTypeface(bold);
        edge.setStyle(Paint.Style.STROKE); edge.setStrokeJoin(Paint.Join.ROUND);
    }

    /* ---- places ---- */
    private static void box(RectF r, float cx, float cy, float hw, float hh) { r.set(cx - hw, cy - hh, cx + hw, cy + hh); }
    /** the points of a shape, given as x, y, x, y, ... */
    private static Path poly(float... p) {
        Path a = new Path();
        a.moveTo(p[0], p[1]);
        for (int i = 2; i < p.length; i += 2) a.lineTo(p[i], p[i + 1]);
        a.close();
        return a;
    }

    /** a round button's place: the player's, or the design's (measured from the nearer side of the screen) */
    private void place(Btn b, int w, int h) {
        b.r = b.pr * k;
        float x = b.px < 300 ? b.px * k : b.px > 700 ? w - (1088 - b.px) * k : w / 2f + (b.px - 544) * k;
        b.cx = prefs.getFloat("pad_x_" + b.icon, x / w) * w;
        b.cy = prefs.getFloat("pad_y_" + b.icon, b.py * k / h) * h;
        dress(b);
    }
    private void dress(Btn b) {
        b.glass = new LinearGradient(0, b.cy - b.r, 0, b.cy + b.r, new int[] { 0x96C8C8D2, 0x6E5A5A64, 0x6E323238 }, new float[] { 0f, 0.5f, 1f }, Shader.TileMode.CLAMP);
        Path g = new Path();
        float r = b.r * 0.9f;
        g.addArc(new RectF(b.cx - r, b.cy - r, b.cx + r, b.cy + r), 200, 140);
        g.quadTo(b.cx, b.cy - r * 0.45f, b.cx - r * 0.94f, b.cy - r * 0.342f);
        g.close();
        b.gloss = g;
    }

    @Override protected void onSizeChanged(int w, int h, int ow, int oh) {
        u = Math.min(w, h) / 12f;
        k = Math.min(w, h) / 540f;
        reach = u * 1.5f;
        for (Btn b : round) place(b, w, h);
        float cx = w - u * 2.7f, cy = h - u * 3.2f, b = u * 0.8f, d = u * 1.34f;
        box(pad[0].box, cx, cy + d, b, b); box(pad[1].box, cx + d, cy, b, b);      // A, B
        box(pad[2].box, cx - d, cy, b, b); box(pad[3].box, cx, cy - d, b, b);      // X, Y
        float tw = u * 1.25f, th = u * 0.56f, ty = u * 3.6f;
        box(pad[6].box, u * 1.75f, ty, tw, th); box(pad[4].box, u * 4.45f, ty, tw, th);            // LT, LB
        box(pad[7].box, w - u * 1.75f, ty, tw, th); box(pad[5].box, w - u * 4.45f, ty, tw, th);    // RT, RB
        float sb = u * 0.5f;
        box(pad[8].box, u * 4.75f, u * 5.05f, sb, sb); box(pad[9].box, w - u * 4.75f, u * 5.05f, sb, sb);   // L3, R3
        float dx = u * 2.1f, dy = h - u * 6.05f, db = u * 0.52f, dd = u * 1.0f;
        box(pad[10].box, dx, dy - dd, db, db); box(pad[11].box, dx, dy + dd, db, db);
        box(pad[12].box, dx - dd, dy, db, db); box(pad[13].box, dx + dd, dy, db, db);
        box(toggle, w - u * 0.9f, u * 0.6f, u * 0.5f, u * 0.5f);
        for (int i = 0; i < pad.length; i++) {
            RectF r = pad[i].box;
            float x = r.centerX(), y = r.centerY(), a = r.width() / 2, e = r.height() / 2, c = e * 0.7f;
            Path s;
            if (i < 4) s = poly(x - a * 0.5f, y - e, x + a * 0.5f, y - e, x + a, y, x + a * 0.5f, y + e, x - a * 0.5f, y + e, x - a, y);
            else if (i == 4 || i == 6) s = poly(x - a, y - e, x + a - c, y - e, x + a, y, x + a - c, y + e, x - a, y + e);
            else if (i == 5 || i == 7) s = poly(x + a, y - e, x - a + c, y - e, x - a, y, x - a + c, y + e, x + a, y + e);
            else if (i == 10) s = poly(x, y - e, x + a, y, x + a, y + e, x - a, y + e, x - a, y);
            else if (i == 11) s = poly(x, y + e, x + a, y, x + a, y - e, x - a, y - e, x - a, y);
            else if (i == 12) s = poly(x - a, y, x, y - e, x + a, y - e, x + a, y + e, x, y + e);
            else if (i == 13) s = poly(x + a, y, x, y - e, x - a, y - e, x - a, y + e, x, y + e);
            else { s = new Path(); float q = Math.min(a, e); s.addRoundRect(r, q, q, Path.Direction.CW); }
            pad[i].shape = s;
        }
    }

    /* ---- drawing ---- */
    /** a word with a dark edge */
    private void word(Canvas cv, String s, float x, float y, float size, int color) {
        edge.setTextSize(size); edge.setColor(0xFF101010); edge.setAlpha(230); edge.setStrokeWidth(size * 0.24f);
        text.setTextSize(size); text.setColor(color);
        cv.drawText(s, x, y + size * 0.36f, edge);
        cv.drawText(s, x, y + size * 0.36f, text);
    }

    private float ix, iy, is;                                    // the picture's middle and size
    private void bone(Canvas cv, float w, float... p) {          // a thick bent line
        stroke.setStrokeWidth(w * is);
        Path a = new Path();
        a.moveTo(ix + p[0] * is, iy + p[1] * is);
        for (int i = 2; i < p.length; i += 2) a.lineTo(ix + p[i] * is, iy + p[i + 1] * is);
        cv.drawPath(a, stroke);
    }
    private void dot(Canvas cv, float x, float y, float r) { cv.drawCircle(ix + x * is, iy + y * is, r * is, fill); }
    private void ring(Canvas cv, float x, float y, float r, float w) { stroke.setStrokeWidth(w * is); cv.drawCircle(ix + x * is, iy + y * is, r * is, stroke); }
    private void arc(Canvas cv, float x, float y, float r, float w, float from, float sweep) {
        stroke.setStrokeWidth(w * is);
        box(tmp, ix + x * is, iy + y * is, r * is, r * is);
        cv.drawArc(tmp, from, sweep, false, stroke);
    }
    private void slab(Canvas cv, float a, float b, float c, float d, float q) {
        cv.drawRoundRect(ix + a * is, iy + b * is, ix + c * is, iy + d * is, q * is, q * is, fill);
    }

    private void picture(Canvas cv, int icon, float cx, float cy, float r, int color) {
        ix = cx; iy = cy - r * 0.06f; is = r * (icon == ABILITY || icon == ABILITY2 ? 0.62f : 0.56f);
        fill.setColor(color); stroke.setColor(color);
        switch (icon) {
        case RUN:
            dot(cv, 0.42f, -0.88f, 0.23f);
            bone(cv, 0.34f, 0.18f, -0.42f, -0.06f, 0.1f);
            bone(cv, 0.17f, 0.2f, -0.48f, 0.42f, -0.12f, 0.88f, -0.18f);
            bone(cv, 0.17f, 0.12f, -0.5f, -0.4f, -0.52f, -0.66f, -0.1f);
            bone(cv, 0.21f, 0f, 0.1f, 0.3f, 0.42f, 0.38f, 1f);
            bone(cv, 0.21f, -0.06f, 0.12f, -0.34f, 0.56f, -0.92f, 0.52f);
            break;
        case JUMP:
            dot(cv, 0.3f, -1f, 0.2f);
            bone(cv, 0.3f, 0.12f, -0.62f, -0.08f, -0.18f);
            bone(cv, 0.15f, 0.1f, -0.66f, -0.38f, -0.72f, -0.66f, -0.42f);
            bone(cv, 0.15f, 0.16f, -0.62f, 0.52f, -0.46f, 0.74f, -0.8f);
            bone(cv, 0.19f, -0.04f, -0.16f, 0.46f, -0.2f, 0.82f, 0.22f);
            bone(cv, 0.19f, -0.08f, -0.14f, -0.36f, 0.28f, -0.86f, 0.4f);
            slab(cv, -1.02f, 0.62f, -0.4f, 1.02f, 0.05f); slab(cv, 0.4f, 0.62f, 1.02f, 1.02f, 0.05f);
            break;
        case ATTACK:
            for (int i = 0; i < 4; i++) bone(cv, 0.38f, -0.42f + i * 0.43f, -0.62f + i * 0.13f + (i == 0 ? 0.1f : 0), -0.58f + i * 0.41f, 0.06f + i * 0.13f);
            bone(cv, 0.36f, -0.84f, 0.14f, -0.72f, 0.56f, -0.42f, 0.74f, 0.42f, 0.92f);
            break;
        case ABILITY:                                            // a ball of energy that swirls together
            dot(cv, 0.2f, 0.24f, 0.36f);
            arc(cv, 0.12f, 0.16f, 0.62f, 0.13f, 150, 150);
            arc(cv, 0.12f, 0.16f, 0.62f, 0.13f, -10, 110);
            arc(cv, 0f, 0f, 0.95f, 0.12f, 185, 105);
            arc(cv, 0f, 0f, 0.95f, 0.12f, 20, 85);
            dot(cv, -0.5f, -0.42f, 0.13f); dot(cv, 0.62f, -0.62f, 0.13f); dot(cv, -0.62f, 0.62f, 0.13f); dot(cv, 0.02f, -0.72f, 0.09f);
            break;
        case ABILITY2:                                           // a bolt in a ring
            fillPoly(cv, 0.28f, -0.92f, -0.5f, 0.14f, -0.04f, 0.14f, -0.26f, 0.98f, 0.54f, -0.18f, 0.08f, -0.18f);
            arc(cv, 0f, 0f, 0.98f, 0.12f, 130, 110); arc(cv, 0f, 0f, 0.98f, 0.12f, -50, 110);
            break;
        case TRANSFORM: {                                        // DNA
            Path a = new Path(), b = new Path();
            for (int i = 0; i <= 24; i++) {
                float t = i / 24f, x = 0.54f * (float) Math.cos((t - 0.5) * Math.PI * 1.35 + Math.PI / 2), y = -1.08f + 2.16f * t;
                if (i == 0) { a.moveTo(ix + x * is, iy + y * is); b.moveTo(ix - x * is, iy + y * is); }
                else { a.lineTo(ix + x * is, iy + y * is); b.lineTo(ix - x * is, iy + y * is); }
            }
            stroke.setStrokeWidth(0.2f * is); cv.drawPath(a, stroke); cv.drawPath(b, stroke);
            for (float y : new float[] { -0.98f, -0.7f, -0.42f, 0.42f, 0.7f, 0.98f }) {
                float x = 0.54f * (float) Math.abs(Math.cos(y / 2.16 * Math.PI * 1.35 + Math.PI / 2));
                bone(cv, 0.1f, -x, y, x, y);
            }
            break;
        }
        case DODGE:
            dot(cv, 0.5f, -0.82f, 0.25f);
            slab(cv, 0.2f, -0.52f, 0.96f, 0.36f, 0.3f); slab(cv, 0.24f, 0f, 0.78f, 1.06f, 0.08f);
            for (int i = 0; i < 7; i++) {
                float y = -0.9f + i * 0.3f, h = 0.08f, e = i == 0 ? 0.2f : 0.12f;
                fillPoly(cv, -1.08f, y, e, y - h, e, y + h);
            }
            break;
        case USE:
            ring(cv, -0.56f, -0.72f, 0.3f, 0.09f);
            bone(cv, 0.25f, -0.54f, -0.66f, -0.06f, 0.24f);
            bone(cv, 0.23f, 0.06f, -0.16f, 0.2f, 0.2f); bone(cv, 0.23f, 0.34f, -0.3f, 0.46f, 0.2f); bone(cv, 0.23f, 0.62f, -0.36f, 0.76f, 0.2f);
            bone(cv, 0.6f, 0.22f, 0.42f, 0.56f, 0.4f); bone(cv, 0.5f, 0.3f, 0.7f, 0.56f, 0.6f);
            bone(cv, 0.24f, -0.44f, 0.5f, 0.1f, 0.74f);
            break;
        case LOCK:
            iy = cy; ring(cv, 0, 0, 0.66f, 0.19f); ring(cv, 0, 0, 0.24f, 0.16f);
            bone(cv, 0.19f, 0f, -0.66f, 0f, -0.92f); bone(cv, 0.19f, 0f, 0.66f, 0f, 0.92f);
            bone(cv, 0.19f, -0.66f, 0f, -0.92f, 0f); bone(cv, 0.19f, 0.66f, 0f, 0.92f, 0f);
            break;
        case MINUS: iy = cy; bone(cv, 0.24f, -0.7f, 0f, 0.7f, 0f); break;
        case MENU: iy = cy; for (int i = -1; i < 2; i++) bone(cv, 0.2f, -0.78f, i * 0.58f, 0.78f, i * 0.58f); break;
        case KEYS: {                                             // a keyboard
            iy = cy; stroke.setStrokeWidth(0.14f * is);
            cv.drawRoundRect(ix - 0.98f * is, iy - 0.66f * is, ix + 0.98f * is, iy + 0.66f * is, 0.2f * is, 0.2f * is, stroke);
            for (int i = 0; i < 4; i++) { dot(cv, -0.6f + i * 0.4f, -0.28f, 0.1f); dot(cv, -0.6f + i * 0.4f, 0.04f, 0.1f); }
            bone(cv, 0.15f, -0.4f, 0.36f, 0.4f, 0.36f);
            break;
        }
        case STAR: {
            float[] p = new float[20];
            iy = cy;
            for (int i = 0; i < 10; i++) {
                double t = -Math.PI / 2 + i * Math.PI / 5;
                float q = i % 2 == 0 ? 0.78f : 0.36f;
                p[2 * i] = q * (float) Math.cos(t); p[2 * i + 1] = q * (float) Math.sin(t);
            }
            fillPoly(cv, p);
            break;
        }
        }
    }
    private void fillPoly(Canvas cv, float... p) {
        float[] q = new float[p.length];
        for (int i = 0; i < p.length; i++) q[i] = (i % 2 == 0 ? ix : iy) + p[i] * is;
        cv.drawPath(poly(q), fill);
    }

    private void drawRound(Canvas cv, Btn b, boolean down) {
        fill.setColor(0xFFFFFFFF); fill.setShader(b.glass);
        cv.drawCircle(b.cx, b.cy, b.r * 0.96f, fill);
        fill.setShader(null);
        fill.setColor(down ? LINE : 0xFFFFFFFF); fill.setAlpha(down ? 90 : 26);
        if (down) cv.drawCircle(b.cx, b.cy, b.r * 0.96f, fill); else cv.drawPath(b.gloss, fill);
        boolean small = b.label.isEmpty();
        stroke.setColor(small ? GREEN : 0xFFD8D8DC); stroke.setAlpha(small ? 230 : 160); stroke.setStrokeWidth(k * (small ? 1.6f : 1.2f));
        cv.drawCircle(b.cx, b.cy, b.r * 0.97f, stroke);
        if (!small) {
            box(tmp, b.cx, b.cy, b.r * 0.97f, b.r * 0.97f);
            stroke.setColor(down ? LIME : GREEN); stroke.setStrokeWidth(k * 5f); cv.drawArc(tmp, 152, 236, false, stroke);
            stroke.setColor(0xFFB6F59A); stroke.setAlpha(170); stroke.setStrokeWidth(k * 1.3f); cv.drawArc(tmp, 152, 236, false, stroke);
            box(tmp, b.cx, b.cy - b.r * 0.32f, b.r * 1.12f, b.r * 1.12f);
            stroke.setColor(0xFFD8D8DC); stroke.setAlpha(120); stroke.setStrokeWidth(k * 1.8f); cv.drawArc(tmp, 62, 56, false, stroke);
        }
        picture(cv, b.icon, b.cx, b.cy, b.r, b.icon == STAR ? (full || edit ? LIME : GREEN) : down ? Color.WHITE : ICON);
        if (edit && b.icon != STAR && b.icon != KEYS) word(cv, (small ? "" : b.label + ": ") + bindName(b.bind), b.cx, b.cy + b.r * 1.26f, k * 12f, LINE);
        else if (!small) word(cv, b.label, b.cx, b.cy + b.r * 1.26f, k * Math.max(9.5f, b.r / k * 0.25f), 0xFFF2F2F2);
    }

    private void drawPadKey(Canvas cv, int i, Btn b, boolean down) {
        fill.setColor(down ? LIME : DARK); fill.setAlpha(down ? 200 : 80);
        cv.drawPath(b.shape, fill);
        stroke.setColor(down ? Color.WHITE : LINE); stroke.setAlpha(down ? 255 : 170); stroke.setStrokeWidth(u * 0.045f);
        cv.drawPath(b.shape, stroke);
        if (b.label.isEmpty()) return;
        float size = i < 4 ? u * 0.8f : i < 8 ? u * 0.56f : u * 0.42f, off = i == 4 || i == 6 ? -u * 0.14f : i == 5 || i == 7 ? u * 0.14f : 0;
        text.setTextSize(size);
        text.setColor(down ? DARK : i == 0 ? 0xFF8CFF6A : i == 1 ? 0xFFFF7A6A : i == 2 ? 0xFF7ACBFF : i == 3 ? 0xFFFFE45A : Color.WHITE);
        cv.drawText(b.label, b.box.centerX() + off, b.box.centerY() + size * 0.36f, text);
    }

    private boolean isDown(Btn b) { for (int i = 0; i < owner.size(); i++) if (owner.valueAt(i) == b) return true; return false; }

    @Override protected void onDraw(Canvas cv) {
        if (edit) { drawEdit(cv); return; }
        /* show / hide: a small gamepad outline */
        stroke.setColor(LINE); stroke.setAlpha(shown ? 90 : 170); stroke.setStrokeWidth(u * 0.05f);
        float tx = toggle.centerX(), ty = toggle.centerY();
        cv.drawRoundRect(tx - u * 0.36f, ty - u * 0.2f, tx + u * 0.36f, ty + u * 0.2f, u * 0.17f, u * 0.17f, stroke);
        cv.drawLine(tx - u * 0.24f, ty, tx - u * 0.08f, ty, stroke);
        cv.drawLine(tx - u * 0.16f, ty - u * 0.08f, tx - u * 0.16f, ty + u * 0.08f, stroke);
        cv.drawCircle(tx + u * 0.17f, ty, u * 0.04f, stroke);
        if (!shown) return;
        if (hint) {
            word(cv, "Drag here to move", getWidth() * 0.3f, getHeight() * 0.46f, u * 0.46f, LINE);
            word(cv, "Drag here to look", getWidth() * 0.575f, getHeight() * 0.46f, u * 0.46f, LINE);
            word(cv, "Star: all buttons.  Hold it: move and change buttons", getWidth() * 0.5f, u * 1.95f, u * 0.32f, LINE);
        }
        for (Btn b : round) if (!full || b.label.isEmpty()) drawRound(cv, b, isDown(b));
        if (full) for (int i = 0; i < pad.length; i++) drawPadKey(cv, i, pad[i], isDown(pad[i]));
    }

    /* ---- moving buttons, choosing what they press ---- */
    private static final int COLS = 9;
    private float cell() { return Math.min(getWidth() / 10.5f, getHeight() / 6f); }
    private void cellBox(int i, RectF r) {
        float c = cell(), x0 = getWidth() / 2f - c * COLS / 2, y0 = getHeight() * 0.26f, row = c * 0.86f;
        r.set(x0 + (i % COLS) * c + c * 0.06f, y0 + (i / COLS) * row + c * 0.05f, x0 + (i % COLS + 1) * c - c * 0.06f, y0 + (i / COLS + 1) * row - c * 0.05f);
    }
    private void chipBox(int i, RectF r) { box(r, getWidth() / 2f + (i == 0 ? -1.7f : 1.7f) * u, getHeight() - u * 0.9f, u * 1.5f, u * 0.5f); }
    private void chip(Canvas cv, RectF r, String s, float size, boolean on) {
        fill.setColor(on ? 0xFF2E7D16 : 0xFF14181C);
        cv.drawRoundRect(r.left, r.top, r.right, r.bottom, u * 0.16f, u * 0.16f, fill);
        stroke.setColor(GREEN); stroke.setStrokeWidth(k * 1.6f);
        cv.drawRoundRect(r.left, r.top, r.right, r.bottom, u * 0.16f, u * 0.16f, stroke);
        text.setTextSize(size); text.setColor(Color.WHITE);
        cv.drawText(s, r.centerX(), r.centerY() + size * 0.36f, text);
    }
    private void drawEdit(Canvas cv) {
        fill.setColor(0xFF000000); fill.setAlpha(pick != null ? 215 : 120);
        cv.drawRect(0, 0, getWidth(), getHeight(), fill);
        if (pick != null) {
            String n = pick.icon == MINUS ? "The minus button" : pick.icon == MENU ? "The menu button" : pick.label;
            word(cv, n + " presses:", getWidth() / 2f, getHeight() * 0.13f, u * 0.6f, Color.WHITE);
            word(cv, "first 16: gamepad buttons, the others: keyboard keys", getWidth() / 2f, getHeight() * 0.2f, u * 0.34f, LINE);
            for (int i = 0; i < BINDS.length; i++) { cellBox(i, tmp); chip(cv, tmp, BIND_NAMES[i], u * 0.4f, BINDS[i] == pick.bind); }
            return;
        }
        for (Btn b : round) drawRound(cv, b, b == drag);
        word(cv, "Drag a button to move it", getWidth() * 0.33f, getHeight() * 0.44f, u * 0.46f, Color.WHITE);
        word(cv, "Tap a button to choose what it presses", getWidth() * 0.33f, getHeight() * 0.52f, u * 0.46f, Color.WHITE);
        chipBox(0, tmp); chip(cv, tmp, "RESET", u * 0.44f, false);
        chipBox(1, tmp); chip(cv, tmp, "DONE", u * 0.44f, true);
    }
    private void editTouch(MotionEvent e) {
        int a = e.getActionMasked();
        float x = e.getX(0), y = e.getY(0);
        if (a == MotionEvent.ACTION_DOWN) {
            drag = null; dragged = false;
            if (pick != null) {
                for (int i = 0; i < BINDS.length; i++) {
                    cellBox(i, tmp);
                    if (tmp.contains(x, y)) { pick.bind = BINDS[i]; prefs.edit().putInt("pad_bind_" + pick.icon, pick.bind).apply(); }
                }
                pick = null;
            } else {
                Btn h = hitRound(x, y);
                chipBox(0, tmp); boolean reset = tmp.contains(x, y);
                chipBox(1, tmp); boolean done = tmp.contains(x, y);
                if (done || (h != null && h.icon == STAR)) edit = false;
                else if (reset) {
                    SharedPreferences.Editor ed = prefs.edit();
                    for (Btn b : round) { ed.remove("pad_bind_" + b.icon); ed.remove("pad_x_" + b.icon); ed.remove("pad_y_" + b.icon); }
                    ed.commit();
                    for (Btn b : round) { b.bind = b.bind0; place(b, getWidth(), getHeight()); }
                } else if (h != null) { drag = h; dragX = x; dragY = y; }
            }
        } else if (a == MotionEvent.ACTION_MOVE && drag != null) {
            if (!dragged && Math.hypot(x - dragX, y - dragY) < u * 0.25f) return;
            dragged = true;
            drag.cx = Math.max(drag.r, Math.min(getWidth() - drag.r, drag.cx + x - dragX));
            drag.cy = Math.max(drag.r, Math.min(getHeight() - drag.r, drag.cy + y - dragY));
            dragX = x; dragY = y;
            dress(drag);
        } else if ((a == MotionEvent.ACTION_UP || a == MotionEvent.ACTION_CANCEL) && drag != null) {
            if (dragged) prefs.edit().putFloat("pad_x_" + drag.icon, drag.cx / getWidth()).putFloat("pad_y_" + drag.icon, drag.cy / getHeight()).apply();
            else if (a == MotionEvent.ACTION_UP && drag.icon != KEYS) pick = drag;
            drag = null;
        }
        invalidate();
    }

    /* ---- playing ---- */
    private Btn hitRound(float x, float y) {
        Btn best = null;
        float d = 1.12f;                                         // (a little outside counts too; of two, the nearer one)
        for (Btn b : round) {
            if (full && !edit && !b.label.isEmpty()) continue;
            float q = (float) Math.hypot(x - b.cx, y - b.cy) / Math.max(b.r, u * 0.55f);
            if (q < d) { d = q; best = b; }
        }
        return best;
    }
    private Btn hit(float x, float y) {
        if (!shown) return toggle.contains(x, y) ? TOGGLE : NOTHING;
        Btn b = hitRound(x, y);
        if (b != null) return b;
        if (toggle.contains(x, y)) return TOGGLE;
        if (full) for (Btn p : pad) {
            tmp.set(p.box.left, p.box.top, p.box.right, p.box.bottom);
            tmp.inset(-tmp.width() * 0.14f, -tmp.height() * 0.14f);
            if (tmp.contains(x, y)) return p;
        }
        if (x < getWidth() / 2f) return left.id < 0 ? MOVE : NOTHING;
        return right.id < 0 ? LOOK : NOTHING;
    }

    @Override public boolean onTouchEvent(MotionEvent e) {
        if (edit) { editTouch(e); return true; }
        int a = e.getActionMasked(), idx = e.getActionIndex(), id = e.getPointerId(idx);
        switch (a) {
        case MotionEvent.ACTION_DOWN: case MotionEvent.ACTION_POINTER_DOWN: {
            float x = e.getX(idx), y = e.getY(idx);
            Btn h = hit(x, y);
            if (h == TOGGLE) { release(); shown = !shown; invalidate(); return true; }
            owner.put(id, h);
            if (h == MOVE) left.down(id, x, y, e.getEventTime());
            else if (h == LOOK || (h == NOTHING && !shown)) right.down(id, x, y, e.getEventTime());
            else if (h.icon == STAR) postDelayed(holdStar, 600);
            else if (h != NOTHING) {
                if ((h.bind & KEY) != 0) WdActivity.nativeKey(h.bind & 0xFF, true);
                if (x > getWidth() / 2f && right.id < 0 && !h.label.isEmpty()) { right.down(id, x, y, e.getEventTime()); right.onBtn = true; }
                send();
            }
            move(e);
            invalidate();
            return true;
        }
        case MotionEvent.ACTION_MOVE:
            move(e);
            return true;
        case MotionEvent.ACTION_UP: case MotionEvent.ACTION_POINTER_UP: case MotionEvent.ACTION_CANCEL: {
            if (a == MotionEvent.ACTION_CANCEL) { release(); return true; }
            Btn h = owner.get(id);
            owner.remove(id);
            if (h != null) {
                if (h.icon == STAR) { removeCallbacks(holdStar); full = !full; }
                if (h.icon == KEYS && getContext() instanceof WdActivity) ((WdActivity) getContext()).typing();
                if ((h.bind & KEY) != 0 && !isDown(h)) WdActivity.nativeKey(h.bind & 0xFF, false);
            }
            Stick s = id == left.id ? left : id == right.id ? right : null;
            if (s != null) {
                if (!s.onBtn && !s.moved && e.getEventTime() - s.t0 < 300)
                    WdActivity.nativeTap(e.getX(idx) / getWidth(), e.getY(idx) / getHeight());
                s.up();
            }
            if (a == MotionEvent.ACTION_UP) { release(); return true; }
            send();
            return true;
        }
        }
        return true;
    }

    private void move(MotionEvent e) {
        boolean changed = false;
        for (int i = 0; i < e.getPointerCount(); i++) {
            int id = e.getPointerId(i);
            if (id == left.id) changed |= left.move(e.getX(i), e.getY(i), reach);
            else if (id == right.id) changed |= right.move(e.getX(i), e.getY(i), reach);
        }
        if (hint && shown && (left.moved || right.moved)) {
            hint = false;
            prefs.edit().putBoolean("pad_known", true).apply();
        }
        if (changed && shown) send();
    }

    /** every finger is gone */
    private void release() {
        removeCallbacks(holdStar);
        for (int i = 0; i < owner.size(); i++) if ((owner.valueAt(i).bind & KEY) != 0) WdActivity.nativeKey(owner.valueAt(i).bind & 0xFF, false);
        owner.clear(); left.up(); right.up();
        send();
    }

    private void send() {
        int held = 0;
        for (int i = 0; i < owner.size(); i++) if ((owner.valueAt(i).bind & KEY) == 0) held |= owner.valueAt(i).bind;
        boolean on = shown;                                 // (hidden for a real gamepad: a drag moves nothing)
        WdActivity.nativeSetPad(held & 0xFFFF, (held & LT) != 0 ? 255 : 0, (held & RT) != 0 ? 255 : 0,
                on ? (int) (left.x * 32767) : 0, on ? (int) (left.y * 32767) : 0,
                on ? (int) (right.x * 32767) : 0, on ? (int) (right.y * 32767) : 0);
        invalidate();
    }
}
