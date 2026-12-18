package io.github.somecomputerguy.paintsplash;

import android.content.Context;
import android.graphics.Canvas;
import android.graphics.Paint;
import android.graphics.RectF;
import android.os.SystemClock;
import android.util.SparseArray;
import android.view.MotionEvent;
import android.view.View;

import java.util.ArrayList;
import java.util.List;

final class ControlsView extends View {
    interface Listener {
        void onControlsChanged();
        void onMenu();
        void onOverlayMoved(float fx, float fy);
        void onScreenToggle();
        void onLayoutEdited(String layout, float opacity, boolean filled, boolean blindLayout);
    }

    private static final int SHAPE_DEFAULT = 0, SHAPE_ROUND = 1, SHAPE_OVAL = 2, SHAPE_SQUARE = 3, SHAPE_RECT = 4, SHAPE_HEX = 5,
            SHAPE_DIAMOND = 6, SHAPES = 7;
    private static final int[] SHAPE_NAMES = {R.string.edit_shape_default, R.string.edit_shape_round, R.string.edit_shape_oval,
            R.string.edit_shape_square, R.string.edit_shape_rect, R.string.edit_shape_hex, R.string.edit_shape_diamond};

    private static final int KIND_BUTTON = 0, KIND_STICK = 1, KIND_DPAD = 2, KIND_MENU = 3, KIND_SCREEN = 4;

    private static final class Control {
        int kind, bit;
        String label, key;
        float px = Float.NaN, py = Float.NaN, size = 1f;
        boolean hidden;
        int shape;
        int drawShape;
        float cx, cy, w, h;
        boolean round, pressed;
        final boolean round0;
        float corner = 0.5f;
        float alpha = Float.NaN;
        boolean latch;
        float sx, sy;
        float hx = Float.NaN, hy;
        int dpadBits;
        Control(int kind, int bit, String label, boolean round) {
            this.kind = kind;
            this.bit = bit;
            this.label = label;
            this.round = round0 = round;
            key = "BSDMT".charAt(kind) + label;
        }
        boolean hit(float x, float y, float slack) {
            if (kind == KIND_STICK || kind == KIND_DPAD) {
                float r = w * slack;
                return (x - cx) * (x - cx) + (y - cy) * (y - cy) <= r * r;
            }
            float ex = Math.abs(x - cx) / (w / 2 * slack), ey = Math.abs(y - cy) / (h / 2 * slack);
            if (drawShape == SHAPE_DIAMOND) return ex + ey <= 1;
            if (drawShape == SHAPE_HEX) return ey <= 1 && ex + ey / 2 <= 1;
            return ex <= 1 && ey <= 1;
        }
    }

    private final Listener listener;
    private final List<Control> controls = new ArrayList<>();
    private final SparseArray<Control> pointers = new SparseArray<>();
    private int drcPointer = -1;
    private final Paint fill = new Paint(Paint.ANTI_ALIAS_FLAG), stroke = new Paint(Paint.ANTI_ALIAS_FLAG),
            text = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final RectF tmp = new RectF();
    private final Paint art = new Paint(Paint.FILTER_BITMAP_FLAG);

    private final RectF drcRect = new RectF();
    private boolean controlsVisible = true;
    private float scale = 1f, opacity = 0.45f;
    private boolean flexible, showSticks = true;

    ControlsView(Context c, Listener l) {
        super(c);
        listener = l;
        fill.setStyle(Paint.Style.FILL);
        stroke.setStyle(Paint.Style.STROKE);
        text.setTextAlign(Paint.Align.CENTER);
        text.setFakeBoldText(true);
        controls.add(new Control(KIND_BUTTON, Native.ZL, "ZL", false));
        controls.get(0).latch = true;
        controls.add(new Control(KIND_BUTTON, Native.L, "L", false));
        controls.add(new Control(KIND_BUTTON, Native.ZR, "ZR", false));
        controls.add(new Control(KIND_BUTTON, Native.R, "R", false));
        controls.add(new Control(KIND_DPAD, 0, "", true));
        controls.add(new Control(KIND_STICK, 0, "L", true));
        controls.add(new Control(KIND_STICK, 1, "R", true));
        controls.add(new Control(KIND_BUTTON, Native.X, "X", true));
        controls.add(new Control(KIND_BUTTON, Native.A, "A", true));
        controls.add(new Control(KIND_BUTTON, Native.B, "B", true));
        controls.add(new Control(KIND_BUTTON, Native.Y, "Y", true));
        controls.add(new Control(KIND_BUTTON, Native.PLUS, "+", true));
        controls.add(new Control(KIND_BUTTON, Native.STICK_L, "L3", true));
        controls.add(new Control(KIND_BUTTON, Native.STICK_R, "R3", true));
        controls.add(new Control(KIND_MENU, 0, "≡", true));
        controls.add(new Control(KIND_SCREEN, 0, "", false));
    }

    private boolean screenButton, drcMode;

    private boolean drcBackdrop;
    private boolean backdropTouch, noController = true;

    void setDrcBackdrop(boolean on) {
        if (on == drcBackdrop) return;
        drcBackdrop = on;
        backdropTouch = false;
        noController = MainActivity.firstController() == null;
        restyle();
        invalidate();
    }

    private boolean flexiblePref, blindPref = true, blind;
    private float blindFx, blindFy, blindZone;

    private float tvBackdrop;
    private boolean tvBackdropSent;
    private Boolean bgTv;
    private final RectF bgButtonRect = new RectF();
    private int bgPtr = -1;
    private boolean bgStepped;
    private long bgLevelShownUntil;
    private final Runnable bgStep = new Runnable() {
        @Override
        public void run() {
            if (bgPtr < 0) return;
            bgStepped = true;
            int now = Math.round(bgTvLevel() * 100), next = !bgTvNow() ? now : now >= 75 ? 25 : now + 25;
            tvBackdrop = next / 100f;
            bgTv = true;
            if (MainActivity.instance != null) MainActivity.instance.prefs.edit().putInt("controls_tv_backdrop", next).apply();
            performHapticFeedback(android.view.HapticFeedbackConstants.LONG_PRESS);
            bgLevelShownUntil = android.os.SystemClock.uptimeMillis() + 1200;
            invalidate();
            postInvalidateDelayed(1250);
            postDelayed(this, 700);
        }
    };

    void setTvBackdrop(float opacity) {
        if (opacity != tvBackdrop) bgTv = null;
        tvBackdrop = opacity;
        invalidate();
    }

    private boolean bgTvNow() { return bgTv != null ? bgTv : tvBackdrop > 0; }

    private float bgTvLevel() { return tvBackdrop > 0 ? tvBackdrop : 0.5f; }

    private boolean placeBgButton() {
        if (!controllerView() || editing) return false;
        Control sc = controls.get(15);
        if (sc.w <= 0 || sc.h <= 0) return false;
        float dy = sc.h * 1.35f * (sc.cy > getHeight() / 2f ? -1 : 1);
        bgButtonRect.set(sc.cx - sc.w / 2, sc.cy + dy - sc.h / 2, sc.cx + sc.w / 2, sc.cy + dy + sc.h / 2);
        return true;
    }

    private void drawBgButton(Canvas canvas) {
        if (!placeBgButton()) return;
        int a = (int) (255 * opacity);
        RectF r = bgButtonRect;
        float h = r.height(), w = r.width(), x = r.centerX(), y = r.centerY();
        fill.setColor(filled ? 0xFF303030 : 0xFF202020);
        fill.setAlpha(filled ? a : a / 4);
        stroke.setColor(0xFFFFFFFF);
        stroke.setAlpha(filled ? a / 3 : a);
        canvas.drawRoundRect(r, h / 3, h / 3, fill);
        canvas.drawRoundRect(r, h / 3, h / 3, stroke);
        stroke.setAlpha(a);
        float sw = stroke.getStrokeWidth();
        if (bgTvNow()) {
            float bw = w * 0.62f, bh = h * 0.5f;
            tmp.set(x - bw / 2, y - bh / 2, x + bw / 2, y + bh / 2);
            canvas.drawRoundRect(tmp, bh * 0.3f, bh * 0.3f, stroke);
            stroke.setStrokeWidth(Math.max(1, sw * 0.7f));
            float iw = bw * 0.46f, ih = bh * 0.56f;
            tmp.set(x - iw / 2, y - ih / 2, x + iw / 2, y + ih / 2);
            canvas.drawRect(tmp, stroke);
            canvas.drawCircle(x - bw * 0.37f, y - bh * 0.12f, bh * 0.1f, stroke);
            canvas.drawCircle(x + bw * 0.37f, y - bh * 0.12f, bh * 0.1f, stroke);
        } else {
            float tw = w * 0.5f, th = h * 0.42f, top = y - h * 0.27f;
            tmp.set(x - tw / 2, top, x + tw / 2, top + th);
            canvas.drawRoundRect(tmp, th * 0.1f, th * 0.1f, stroke);
            stroke.setStrokeWidth(Math.max(1, sw * 0.7f));
            float foot = top + th + h * 0.1f;
            canvas.drawLine(x, top + th, x, foot, stroke);
            canvas.drawLine(x - tw * 0.25f, foot, x + tw * 0.25f, foot, stroke);
        }
        stroke.setStrokeWidth(sw);
        if (android.os.SystemClock.uptimeMillis() < bgLevelShownUntil) {
            text.setColor(0xFFFFFFFF);
            text.setAlpha(255);
            float ts = text.getTextSize();
            text.setTextSize(h * 0.55f);
            float tx = r.right + h * 0.9f, ty = y - (text.descent() + text.ascent()) / 2;
            fill.setColor(0xB0000000);
            float tw = text.measureText("75 %") / 2 + h * 0.2f;
            tmp.set(tx - tw, y - h * 0.42f, tx + tw, y + h * 0.42f);
            canvas.drawRoundRect(tmp, h * 0.2f, h * 0.2f, fill);
            canvas.drawText(Math.round(bgTvLevel() * 100) + " %", tx, ty, text);
            text.setTextSize(ts);
        }
    }

    private boolean blindSwipePref = true, classicSwipePref, faceAHeld;
    private int facePtr = -1;
    private float faceHx, faceHy, blindU;
    private Control faceBtn;
    private final Runnable faceHoldA = () -> {
        if (facePtr < 0 || faceBtn != null) return;
        faceAHeld = true;
        facePick(controls.get(8));
    };

    void setBlindSwipe(boolean on) {
        if (on == blindSwipePref) return;
        faceRelease();
        blindSwipePref = on;
        invalidate();
    }

    void setClassicSwipe(boolean on) {
        if (on == classicSwipePref) return;
        faceRelease();
        classicSwipePref = on;
        invalidate();
    }

    private boolean faceSwipe() {
        boolean on = blind ? blindSwipePref : classicSwipePref && !flexible && inMode(controls.get(8));
        return on && !editing && controlsVisible;
    }

    private void faceZone(float u) {
        float sx = 0, sy = 0, far = 0;
        for (int i = 7; i <= 10; i++) {
            sx += controls.get(i).cx;
            sy += controls.get(i).cy;
        }
        blindFx = sx / 4;
        blindFy = sy / 4;
        for (int i = 7; i <= 10; i++) {
            Control c = controls.get(i);
            far = Math.max(far, (float) Math.hypot(c.cx - blindFx, c.cy - blindFy) + Math.max(c.w, c.h) * 0.5f);
        }
        blindZone = far + u * 0.25f;
        blindU = u;
    }

    private void facePick(Control c) {
        if (c == faceBtn) return;
        if (faceBtn != null) faceBtn.pressed = false;
        faceBtn = c;
        c.pressed = true;
        buzz(c);
        listener.onControlsChanged();
        invalidate();
    }

    private void faceRelease() {
        removeCallbacks(faceHoldA);
        if (faceBtn != null) faceBtn.pressed = false;
        faceBtn = null;
        facePtr = -1;
        faceAHeld = false;
    }

    private boolean faceTouch(MotionEvent e, int action, int idx) {
        if (action == MotionEvent.ACTION_CANCEL) {
            if (facePtr >= 0) faceRelease();
            return false;
        }
        if (action == MotionEvent.ACTION_DOWN || action == MotionEvent.ACTION_POINTER_DOWN) {
            if (facePtr >= 0 || !faceSwipe()) return false;
            float x = e.getX(idx), y = e.getY(idx);
            if (Math.hypot(x - blindFx, y - blindFy) > blindZone) return false;
            for (Control c : controls) {
                int i = controls.indexOf(c);
                if ((i < 7 || i > 10) && usable(c) && c.hit(x, y, 1f)) return false;
            }
            facePtr = e.getPointerId(idx);
            faceHx = x;
            faceHy = y;
            faceBtn = null;
            faceAHeld = false;
            postDelayed(faceHoldA, 220);
            invalidate();
            return true;
        }
        if (facePtr < 0) return false;
        if (action == MotionEvent.ACTION_MOVE) {
            int pi = e.findPointerIndex(facePtr);
            if (pi < 0) return false;
            float dx = e.getX(pi) - faceHx, dy = e.getY(pi) - faceHy;
            if (Math.hypot(dx, dy) >= blindU * 0.3f) {
                removeCallbacks(faceHoldA);
                int i = Math.abs(dx) > Math.abs(dy) ? (dx > 0 ? 8 : 10) : (dy < 0 ? 7 : 9);
                facePick(controls.get(i));
            }
            return false;
        }
        if ((action == MotionEvent.ACTION_UP || action == MotionEvent.ACTION_POINTER_UP) && e.getPointerId(idx) == facePtr) {
            boolean tap = faceBtn == null;
            faceRelease();
            if (tap) {
                buzz(controls.get(8));
                pulse(Native.A);
            } else listener.onControlsChanged();
            invalidate();
            return true;
        }
        return false;
    }

    private void drawFaceSwipe(Canvas canvas) {
        int a = (int) (255 * opacity);
        float ts = text.getTextSize();
        text.setTextSize(blindU * 0.42f);
        float off = blindZone * 0.62f;
        int[] idx = {7, 8, 9, 10};
        float[][] dir = {{0, -1}, {1, 0}, {0, 1}, {-1, 0}};
        float hx = facePtr >= 0 ? faceHx : blindFx, hy = facePtr >= 0 ? faceHy : blindFy;
        if (facePtr >= 0) off = blindU * 0.75f;
        for (int k = 0; k < 4; k++) {
            Control c = controls.get(idx[k]);
            float cx = hx + dir[k][0] * off, cy = hy + dir[k][1] * off;
            boolean on = c == faceBtn;
            if (on) {
                fill.setColor(0xFFFFFFFF);
                fill.setAlpha(Math.min(255, a + 60));
                canvas.drawCircle(cx, cy, blindU * 0.36f, fill);
            }
            text.setColor(on ? 0xFF000000 : 0xFFFFFFFF);
            text.setAlpha(on ? 255 : Math.min(255, a + 40));
            canvas.drawText(c.label, cx, cy - (text.descent() + text.ascent()) / 2, text);
        }
        if (facePtr >= 0) {
            stroke.setColor(0xFFFFFFFF);
            stroke.setAlpha(a);
            canvas.drawCircle(hx, hy, blindU * 0.3f, stroke);
        }
        text.setTextSize(ts);
    }

    void setBlindLayout(boolean on) {
        blindPref = on;
        restyle();
    }

    boolean blind() { return blind; }

    private void restyle() {
        boolean b = editing ? editBlind : blindPref && drcBackdrop && noController && !backdropTouch;
        boolean f = flexiblePref || b;
        if (b == blind && f == flexible) return;
        if (f != flexible) releaseAll();
        blind = b;
        flexible = f;
        swapLayoutFields();
        if (!blind) touched();
        layoutControls(getWidth(), getHeight());
        invalidate();
        if (MainActivity.instance != null) post(MainActivity.instance::applyControlsAppearance);
    }

    private android.os.Vibrator vibrator;

    private void buzz(Control c) {
        if (vibrator == null) vibrator = (android.os.Vibrator) getContext().getSystemService(Context.VIBRATOR_SERVICE);
        if (vibrator == null || !vibrator.hasVibrator()) return;
        long[] w;
        if (c.kind == KIND_DPAD) w = new long[] {0, 10};
        else if (c.kind != KIND_BUTTON) return;
        else if (c.bit == Native.A) w = new long[] {0, 18};
        else if (c.bit == Native.B) w = new long[] {0, 14, 60, 14};
        else if (c.bit == Native.X) w = new long[] {0, 45};
        else if (c.bit == Native.Y) w = new long[] {0, 40, 60, 14};
        else if (c.bit == Native.ZL || c.bit == Native.ZR || c.bit == Native.L || c.bit == Native.R) w = new long[] {0, 7};
        else w = new long[] {0, 8, 40, 8, 40, 8};
        try {
            vibrator.vibrate(android.os.VibrationEffect.createWaveform(w, -1));
        } catch (RuntimeException ignored) {
        }
    }

    private boolean controllerView() {
        return drcBackdrop && !backdropTouch && noController && controlsVisible && !touchless;
    }

    private boolean backdropButton() { return drcBackdrop && noController && controlsVisible && !touchless; }

    void setScreenButton(boolean on, boolean drcShown) {
        screenButton = on;
        if (drcShown != drcMode) releaseAll();
        drcMode = drcShown;
        if (menuPlace != 0) layoutControls(getWidth(), getHeight());
        invalidate();
    }

    private boolean touchless;

    void setTouchless(boolean on) {
        if (on == touchless) return;
        touchless = on;
        invalidate();
    }

    private boolean inMode(Control c) {
        if (c.kind == KIND_SCREEN) return screenButton || backdropButton();
        if (backdropButton() && backdropTouch) return c.kind == KIND_MENU || (c.kind == KIND_BUTTON && c.bit == Native.PLUS);
        return !drcMode || (c.kind == KIND_BUTTON && c.bit == Native.PLUS);
    }

    private boolean editing, filled, grid = true;
    private Control sel;
    private int dragPtr = -1, pinchPtr = -1;
    private float dragDx, dragDy, pinchDist, pinchSize;
    private static final int[] TOOLS = {R.string.edit_size_minus, R.string.edit_size_plus, R.string.edit_hide, R.string.edit_shape, R.string.edit_opacity,
            R.string.edit_style_outline, R.string.edit_grid_on, R.string.edit_presets, R.string.edit_reset, R.string.edit_done};
    private final RectF[] toolRects = new RectF[TOOLS.length];

    float editOpacity() { return opacity; }
    boolean filled() { return filled; }

    void setEditLayout(String layout, float opacity, boolean filled) {
        this.opacity = opacity;
        this.filled = filled;
        sel = null;
        setLayoutString(layout);
    }

    void setFilled(boolean f) {
        filled = f;
        invalidate();
    }

    String layoutString() {
        StringBuilder b = new StringBuilder();
        for (Control c : controls) {
            if (Float.isNaN(c.px) && c.size == 1f && !c.hidden && c.shape == SHAPE_DEFAULT && Float.isNaN(c.alpha)) continue;
            b.append(c.key).append('=').append(c.px).append(',').append(c.py).append(',').append(c.size).append(',')
                    .append(c.hidden ? 1 : 0).append(',').append(c.shape).append(',').append(c.alpha).append(';');
        }
        return b.toString();
    }

    private String normalLayoutStr = "", blindLayoutStr = "";
    private boolean blindFieldsIn;
    private boolean editBlind;

    void setLayoutString(String s) {
        normalLayoutStr = s == null ? "" : s;
        if (!blindFieldsIn) applyLayoutFields(normalLayoutStr);
        layoutControls(getWidth(), getHeight());
        invalidate();
    }

    void setBlindLayoutString(String s) {
        blindLayoutStr = s == null ? "" : s;
        if (blindFieldsIn) applyLayoutFields(blindLayoutStr);
        layoutControls(getWidth(), getHeight());
        invalidate();
    }

    boolean editingBlind() { return editBlind; }

    private void swapLayoutFields() {
        if (blind == blindFieldsIn) return;
        blindFieldsIn = blind;
        applyLayoutFields(blind ? blindLayoutStr : normalLayoutStr);
    }

    private void applyLayoutFields(String s) {
        for (Control c : controls) {
            c.px = c.py = Float.NaN;
            c.size = 1f;
            c.hidden = false;
            c.shape = SHAPE_DEFAULT;
            c.alpha = Float.NaN;
        }
        if (s != null)
            for (String part : s.split(";")) {
                int eq = part.indexOf('=');
                if (eq < 0) continue;
                String[] v = part.substring(eq + 1).split(",");
                if (v.length < 4) continue;
                for (Control c : controls)
                    if (c.key.equals(part.substring(0, eq))) {
                        try {
                            c.px = Float.parseFloat(v[0]);
                            c.py = Float.parseFloat(v[1]);
                            c.size = Math.max(0.4f, Math.min(3f, Float.parseFloat(v[2])));
                            c.hidden = v[3].equals("1") && c.kind != KIND_MENU && c.kind != KIND_SCREEN;
                            if (v.length > 4 && c.kind == KIND_BUTTON) c.shape = Math.max(0, Math.min(SHAPES - 1, Integer.parseInt(v[4])));
                            if (v.length > 5) {
                                float al = Float.parseFloat(v[5]);
                                c.alpha = Float.isNaN(al) ? al : Math.max(0.05f, Math.min(1f, al));
                            }
                        } catch (NumberFormatException ignored) {
                        }
                    }
            }
    }

    void setEditing(boolean on) { setEditing(on, false); }

    void setEditing(boolean on, boolean blindLayout) {
        editBlind = on && blindLayout;
        releaseAll();
        sliderOpen = false;
        sliderPtr = -1;
        grid = MainActivity.instance == null || MainActivity.instance.prefs.getBoolean("controls_grid", true);
        editing = on;
        restyle();
        sel = null;
        dragPtr = pinchPtr = -1;
        listener.onControlsChanged();
        layoutControls(getWidth(), getHeight());
        invalidate();
    }

    boolean editing() { return editing; }

    private void editLayoutChanged() {
        layoutControls(getWidth(), getHeight());
        invalidate();
    }

    private void tool(int i) {
        switch (i) {
            case 0:
            case 1:
                if (sel != null) {
                    sel.size = Math.max(0.4f, Math.min(3f, sel.size * (i == 0 ? 0.9f : 1.1f)));
                    editLayoutChanged();
                }
                break;
            case 2:
                if (sel != null && sel.kind != KIND_MENU && sel.kind != KIND_SCREEN) {
                    sel.hidden = !sel.hidden;
                    invalidate();
                }
                break;
            case 3:
                if (sel != null && sel.kind == KIND_BUTTON) {
                    sel.shape = (sel.shape + 1) % SHAPES;
                    editLayoutChanged();
                }
                break;
            case 4:  // the opacity slider under the toolbar, open or closed
                sliderOpen = !sliderOpen;
                sliderPtr = -1;
                invalidate();
                break;
            case 5:
                filled = !filled;
                invalidate();
                break;
            case 6:
                grid = !grid;
                if (MainActivity.instance != null) MainActivity.instance.prefs.edit().putBoolean("controls_grid", grid).apply();
                invalidate();
                break;
            case 7:  // saved layouts (LayoutPresets): save this one, load one into the editor, export / import
                if (editBlind) break;
                if (MainActivity.instance != null) MainActivity.instance.layoutPresets().show();
                break;
            case 8:
                if (editBlind) {
                    applyLayoutFields("");
                    sel = null;
                    editLayoutChanged();
                    break;
                }
                setLayoutString("");
                opacity = 0.45f;
                filled = false;
                sel = null;
                break;
            default:
                String edited = layoutString();
                boolean wasBlind = editBlind;
                if (wasBlind) blindLayoutStr = edited;
                else normalLayoutStr = edited;
                editing = false;
                restyle();
                editBlind = false;
                sel = null;
                listener.onLayoutEdited(edited, opacity, filled, wasBlind);
                layoutControls(getWidth(), getHeight());
                invalidate();
        }
    }

    private boolean sliderOpen;
    private int sliderPtr = -1;
    private final RectF sliderRect = new RectF();
    private static final float OPACITY_MIN = 0.05f;

    private float shownOpacity() { return sel != null && !Float.isNaN(sel.alpha) ? sel.alpha : opacity; }

    private void slideTo(float x) {
        float f = (x - sliderRect.left) / sliderRect.width();
        float v = Math.round((OPACITY_MIN + Math.max(0f, Math.min(1f, f)) * (1f - OPACITY_MIN)) * 100) / 100f;
        if (sel != null) sel.alpha = Math.abs(v - opacity) < 0.005f ? Float.NaN : v;
        else opacity = v;
        invalidate();
    }

    private void drawSlider(Canvas canvas, float top, float d) {
        float w = Math.min(getWidth() - 32 * d, 420 * d), h = 44 * d, x0 = (getWidth() - w) / 2;
        sliderRect.set(x0, top, x0 + w, top + h);
        Paint p = new Paint(Paint.ANTI_ALIAS_FLAG);
        p.setColor(0xE0202020);
        canvas.drawRoundRect(sliderRect, h / 2, h / 2, p);
        float pad = h / 2, ty = top + h / 2, l = x0 + pad, r = x0 + w - pad;
        float f = (shownOpacity() - OPACITY_MIN) / (1f - OPACITY_MIN), kx = l + f * (r - l);
        p.setStrokeWidth(6 * d);
        p.setStrokeCap(Paint.Cap.ROUND);
        p.setColor(0x50FFFFFF);
        canvas.drawLine(l, ty, r, ty, p);
        p.setColor(0xFFFFC107);
        canvas.drawLine(l, ty, kx, ty, p);
        p.setColor(0xFFFFFFFF);
        canvas.drawCircle(kx, ty, 12 * d, p);
        sliderRect.set(l, top, r, top + h);
    }

    private boolean editTouch(MotionEvent e) {
        int action = e.getActionMasked(), idx = e.getActionIndex();
        switch (action) {
            case MotionEvent.ACTION_DOWN:
            case MotionEvent.ACTION_POINTER_DOWN: {
                int id = e.getPointerId(idx);
                float x = e.getX(idx), y = e.getY(idx);
                for (int i = 0; i < toolRects.length; i++)
                    if (toolRects[i] != null && toolRects[i].contains(x, y)) {
                        tool(i);
                        return true;
                    }
                if (sliderOpen && sliderPtr < 0) {
                    tmp.set(sliderRect);
                    tmp.inset(-24 * getResources().getDisplayMetrics().density, 0);
                    if (tmp.contains(x, y)) {
                        sliderPtr = id;
                        slideTo(x);
                        return true;
                    }
                }
                if (dragPtr >= 0 && pinchPtr < 0 && sel != null) {
                    int di = e.findPointerIndex(dragPtr);
                    if (di >= 0) {
                        pinchPtr = id;
                        pinchDist = Math.max(1f, (float) Math.hypot(x - e.getX(di), y - e.getY(di)));
                        pinchSize = sel.size;
                    }
                    return true;
                }
                Control c = controlAt(x, y);
                sel = c;
                if (c != null) {
                    dragPtr = id;
                    dragDx = c.cx - x;
                    dragDy = c.cy - y;
                }
                invalidate();
                return true;
            }
            case MotionEvent.ACTION_MOVE: {
                if (sliderPtr >= 0) {
                    int si = e.findPointerIndex(sliderPtr);
                    if (si >= 0) slideTo(e.getX(si));
                }
                if (sel == null || dragPtr < 0) return true;
                int di = e.findPointerIndex(dragPtr);
                if (di < 0) return true;
                if (pinchPtr >= 0) {
                    int pi = e.findPointerIndex(pinchPtr);
                    if (pi >= 0) {
                        float d = (float) Math.hypot(e.getX(pi) - e.getX(di), e.getY(pi) - e.getY(di));
                        sel.size = Math.max(0.4f, Math.min(3f, pinchSize * d / pinchDist));
                    }
                } else {
                    float x = e.getX(di) + dragDx, y = e.getY(di) + dragDy, g = gridCell();
                    if (grid) {
                        x = snap(x, getWidth() / 2f, g);
                        y = snap(y, getHeight() / 2f, g);
                    }
                    sel.px = x / getWidth();
                    sel.py = y / getHeight();
                }
                editLayoutChanged();
                return true;
            }
            case MotionEvent.ACTION_UP:
            case MotionEvent.ACTION_POINTER_UP:
            case MotionEvent.ACTION_CANCEL: {
                int id = e.getPointerId(idx);
                if (action == MotionEvent.ACTION_CANCEL || id == sliderPtr) sliderPtr = -1;
                if (action == MotionEvent.ACTION_CANCEL || id == dragPtr) dragPtr = pinchPtr = -1;
                else if (id == pinchPtr) pinchPtr = -1;
                return true;
            }
            default:
                return true;
        }
    }

    private float gridCell() { return Math.min(getWidth(), getHeight()) / 14f * scale; }

    private static float snap(float v, float origin, float cell) {
        return origin + Math.round((v - origin) / cell) * cell;
    }

    private void drawGrid(Canvas canvas) {
        float g = gridCell(), W = getWidth(), H = getHeight(), d = getResources().getDisplayMetrics().density;
        if (g < 4) return;
        Paint p = new Paint();
        p.setStrokeWidth(Math.max(1f, d * 0.75f));
        int nx = (int) Math.ceil(W / 2 / g), ny = (int) Math.ceil(H / 2 / g);
        for (int i = -nx; i <= nx; i++) {
            p.setColor(i == 0 ? 0x60FFFFFF : (i & 1) == 0 ? 0x38FFFFFF : 0x18FFFFFF);
            canvas.drawLine(W / 2 + i * g, 0, W / 2 + i * g, H, p);
        }
        for (int i = -ny; i <= ny; i++) {
            p.setColor(i == 0 ? 0x60FFFFFF : (i & 1) == 0 ? 0x38FFFFFF : 0x18FFFFFF);
            canvas.drawLine(0, H / 2 + i * g, W, H / 2 + i * g, p);
        }
        if (sel != null) {
            p.setColor(0xC0FFC107);
            p.setStrokeWidth(Math.max(1.5f, d * 1.5f));
            canvas.drawLine(sel.cx, 0, sel.cx, H, p);
            canvas.drawLine(0, sel.cy, W, sel.cy, p);
        }
    }

    private void drawEditor(Canvas canvas) {
        float d = getResources().getDisplayMetrics().density;
        float h = 40 * d, gap = 8 * d, pad = 14 * d;
        Paint t = new Paint(Paint.ANTI_ALIAS_FLAG);
        t.setTextSize(15 * d);
        t.setFakeBoldText(true);
        t.setTextAlign(Paint.Align.CENTER);
        float total = 0;
        float[] w = new float[TOOLS.length];
        for (int pass = 0; pass < 2; pass++) {
            total = 0;
            for (int i = 0; i < TOOLS.length; i++) {
                w[i] = t.measureText(toolLabel(i)) + 2 * pad;
                total += w[i] + gap;
            }
            if (pass > 0 || total - gap <= getWidth() - 2 * gap) break;
            float k = Math.max(0.5f, (getWidth() - 2 * gap - TOOLS.length * (2 * pad + gap)) / (total - TOOLS.length * (2 * pad + gap)));
            t.setTextSize(t.getTextSize() * k);
        }
        float x = (getWidth() - total + gap) / 2, y = 10 * d;
        Paint bg = new Paint(Paint.ANTI_ALIAS_FLAG);
        for (int i = 0; i < TOOLS.length; i++) {
            boolean off = (i <= 3 && sel == null) || (i == 2 && sel != null && (sel.kind == KIND_MENU || sel.kind == KIND_SCREEN))
                    || (i == 3 && sel != null && sel.kind != KIND_BUTTON) || (i == 7 && editBlind);
            if (toolRects[i] == null) toolRects[i] = new RectF();
            toolRects[i].set(x, y, x + w[i], y + h);
            bg.setColor(i == TOOLS.length - 1 ? 0xE02E7D32 : 0xE0202020);
            canvas.drawRoundRect(toolRects[i], h / 2, h / 2, bg);
            t.setColor(off ? 0xFF808080 : 0xFFFFFFFF);
            canvas.drawText(toolLabel(i), x + w[i] / 2, y + h / 2 - (t.descent() + t.ascent()) / 2, t);
            x += w[i] + gap;
        }
        float ty = y + h;
        if (sliderOpen) {
            drawSlider(canvas, ty + 8 * d, d);
            ty += 52 * d;
        }
        t.setTextSize(13 * d);
        t.setColor(0xFFFFFFFF);
        t.setShadowLayer(3 * d, 0, 0, 0xFF000000);
        canvas.drawText(getContext().getString(R.string.edit_help), getWidth() / 2f, ty + 22 * d, t);
        canvas.drawText(getContext().getString(flexible ? R.string.edit_layout_flexible : R.string.edit_layout_classic),
                getWidth() / 2f, ty + 42 * d, t);
        if (sliderOpen)
            canvas.drawText(getContext().getString(sel != null ? R.string.edit_opacity_one : R.string.edit_opacity_all),
                    getWidth() / 2f, ty + 62 * d, t);
    }

    private String toolLabel(int i) {
        if (i == 2) return getContext().getString(sel != null && sel.hidden ? R.string.edit_show : R.string.edit_hide);
        if (i == 3) return getContext().getString(R.string.edit_shape,
                getContext().getString(SHAPE_NAMES[sel != null && sel.kind == KIND_BUTTON ? sel.shape : SHAPE_DEFAULT]));
        if (i == 4) return getContext().getString(R.string.edit_opacity, Math.round(shownOpacity() * 100));
        if (i == 5) return getContext().getString(filled ? R.string.edit_style_filled : R.string.edit_style_outline);
        if (i == 6) return getContext().getString(grid ? R.string.edit_grid_on : R.string.edit_grid_off);
        return getContext().getString(TOOLS[i]);
    }

    void setDrcRect(RectF r) {
        if (r == null) drcRect.setEmpty();
        else drcRect.set(r);
    }

    private final RectF tvRect = new RectF();

    void setTvRect(RectF r) {
        if (r == null) tvRect.setEmpty();
        else tvRect.set(r);
    }

    private PerfStats perf;
    private final Paint perfText = new Paint(Paint.ANTI_ALIAS_FLAG), perfBox = new Paint();
    private final Runnable pollPerf = new Runnable() {
        @Override
        public void run() {
            if (perf == null) return;
            perf.update();
            invalidate();
            postDelayed(this, 500);
        }
    };

    static final int PERF_FPS = 1, PERF_FRAME = 2, PERF_CPU = 4, PERF_GPU = 8, PERF_TEMP_CPU = 16, PERF_TEMP_GPU = 32,
            PERF_TEMP_BAT = 64, PERF_SETTINGS = 128, PERF_ALL = 255;
    java.util.function.Supplier<java.util.List<String>> perfSettings;
    private int perfItems = PERF_ALL;
    private float perfFx = -1, perfFy = -1;
    private final android.graphics.RectF perfRect = new android.graphics.RectF();
    private boolean perfMoveMode;
    private int perfDragPointer = -1;
    private float perfDragDx, perfDragDy;

    void setPerfHud(boolean on) {
        if (on == (perf != null)) return;
        removeCallbacks(pollPerf);
        perf = on ? new PerfStats(getContext()) : null;
        if (on) post(pollPerf);
        if (!on) perfMoveMode = false;
        invalidate();
    }

    void resetPerfAverage() {
        PerfStats p = perf;
        if (p != null) p.resetAverage();
        invalidate();
    }

    void setPerfItems(int items) {
        perfItems = items;
        invalidate();
    }

    void setPerfPosition(float fx, float fy) {
        perfFx = fx;
        perfFy = fy;
        invalidate();
    }

    void setPerfMoveMode(boolean on) {
        perfMoveMode = on && perf != null;
        invalidate();
    }

    private boolean perfTouchDown(int id, float x, float y) {
        if (perf == null || perfDragPointer >= 0) return false;
        boolean onOverlay = perfRect.contains(x, y);
        if (onOverlay && (perfMoveMode || controlAt(x, y) == null)) {
            perfDragPointer = id;
            perfDragDx = x - perfRect.left;
            perfDragDy = y - perfRect.top;
            return true;
        }
        if (perfMoveMode && !onOverlay) {
            perfMoveMode = false;
            invalidate();
            return true;
        }
        return false;
    }

    private void perfDrag(float x, float y) {
        float w = perfRect.width(), h = perfRect.height();
        float left = Math.max(0, Math.min(getWidth() - w, x - perfDragDx));
        float top = Math.max(0, Math.min(getHeight() - h, y - perfDragDy));
        perfFx = left / Math.max(1, getWidth());
        perfFy = top / Math.max(1, getHeight());
        invalidate();
    }

    private static String unit(float v, String fmt, String u) {
        String n = num(v, fmt);
        return n.equals("–") ? n : n + u;
    }

    private static String num(float v, String fmt) { return Float.isNaN(v) || v < 0 ? "–" : String.format(java.util.Locale.ROOT, fmt, v); }

    private String perfVersion;

    private static String resLine(PerfStats p) {
        StringBuilder b = new StringBuilder("Res: ").append(num(p.resScale, "%.2f")).append("× ")
                .append(Math.round(p.resW)).append('×').append(Math.round(p.resH));
        if (p.dynMin > 0) {
            b.append("  Dyn ≥").append(num(p.dynMin, "%.2f")).append('×');
            if (p.dynBusy >= 0) b.append(" GPU ").append(num(p.dynBusy * 100, "%.0f")).append('%');
        }
        return b.toString();
    }

    private void drawPerfHud(Canvas canvas) {
        PerfStats p = perf;
        if (p == null) return;
        int it = perfItems;
        java.util.List<String> list = new java.util.ArrayList<>();
        if ((it & PERF_FPS) != 0)
            list.add("FPS: " + num(p.gameFps, "%.1f") + "  Avg: " + num(p.avgFps, "%.1f")
                    + (Math.abs(p.shownFps - p.gameFps) > 0.5f ? "  Shown: " + num(p.shownFps, "%.0f") : ""));
        if ((it & PERF_FRAME) != 0)
            list.add("Frame: " + unit(p.frameMs, "%.1f", " ms") + "  Max: " + unit(p.frameMaxMs, "%.1f", " ms"));
        if ((it & (PERF_FRAME | PERF_SETTINGS)) != 0) list.add(resLine(p));
        StringBuilder load = new StringBuilder();
        if ((it & PERF_CPU) != 0) load.append("CPU: ").append(unit(p.cpuPercent, "%.0f", "%")).append("  ");
        if ((it & PERF_GPU) != 0) {
            load.append("GPU: ").append(unit(p.gpuPercent, "%.0f", "%")).append("  ");
            if (p.fgGpuMs > 0) load.append("FG: ").append(unit(p.fgGpuMs, "%.1f", " ms"));
        }
        if (load.length() > 0) list.add(load.toString().trim());
        StringBuilder temp = new StringBuilder();
        if ((it & PERF_TEMP_CPU) != 0) temp.append("CPU ").append(unit(p.cpuTemp, "%.0f", " °C")).append("  ");
        if ((it & PERF_TEMP_GPU) != 0) temp.append("GPU ").append(unit(p.gpuTemp, "%.0f", " °C")).append("  ");
        if ((it & PERF_TEMP_BAT) != 0) temp.append("Bat ").append(unit(p.batteryTemp, "%.0f", " °C"));
        if (temp.length() > 0) list.add("Temp: " + temp.toString().trim());
        boolean settings = (it & PERF_SETTINGS) != 0;
        if (settings && perfSettings != null) list.addAll(perfSettings.get());
        java.util.List<String> device = new java.util.ArrayList<>();
        String chip = (it & PERF_CPU) != 0 ? PerfStats.socName() : "", gpu = (it & PERF_GPU) != 0 ? PerfStats.gpuName() : "";
        if (!chip.isEmpty() || !gpu.isEmpty())
            device.add(((chip.isEmpty() ? "" : "SoC: " + chip + "  ") + (gpu.isEmpty() ? "" : "GPU: " + gpu)).trim());
        String driver = settings ? Native.gpuDriverInfo() : "";
        if (!driver.isEmpty()) device.add("Driver: " + MainActivity.shortDriverName(driver));
        if (!list.isEmpty() && !device.isEmpty()) list.add(null);
        list.addAll(device);
        if (perfVersion == null) perfVersion = "Paint Splash: v" + CrashLogs.appVersion(getContext());
        if (!list.isEmpty()) {
            list.add(null);
            list.add(perfVersion);
        }
        if (perfMoveMode) list.add(getContext().getString(R.string.perf_move_hint));
        if (list.isEmpty()) {
            perfRect.setEmpty();
            return;
        }
        String[] lines = list.toArray(new String[0]);
        float density = getResources().getDisplayMetrics().density;
        perfText.setTextSize(13 * density);
        perfText.setTypeface(android.graphics.Typeface.MONOSPACE);
        perfText.setColor(0xFFFFFFFF);
        perfBox.setColor(0x99000000);
        float pad = 6 * density, lineH = perfText.getFontSpacing(), w = 0;
        for (String l : lines) if (l != null) w = Math.max(w, perfText.measureText(l));
        float bw = w + 2 * pad, bh = lines.length * lineH + 2 * pad;
        Control menu = controls.get(14);
        float x = perfFx < 0 ? 12 * density : perfFx * getWidth();
        float y = perfFy >= 0 ? perfFy * getHeight()
                : menu.cx - menu.w / 2 < x + bw ? Math.max(40 * density, menu.cy + menu.h / 2 + 8 * density) : 40 * density;
        x = Math.max(0, Math.min(getWidth() - bw, x));
        y = Math.max(0, Math.min(getHeight() - bh, y));
        tmp.set(x, y, x + bw, y + bh);
        perfRect.set(tmp);
        canvas.drawRoundRect(tmp, 4 * density, 4 * density, perfBox);
        if (perfMoveMode || perfDragPointer >= 0) {
            stroke.setColor(0xFFFFCC26);
            stroke.setAlpha(255);
            canvas.drawRoundRect(tmp, 4 * density, 4 * density, stroke);
        }
        for (int i = 0; i < lines.length; i++) {
            if (lines[i] == null) {
                float ly = y + pad + (i + 0.5f) * lineH;
                canvas.drawRect(x + pad, ly - density / 2, x + bw - pad, ly + density / 2, perfText);
            } else {
                canvas.drawText(lines[i], x + pad, y + pad + (i + 1) * lineH - perfText.descent(), perfText);
            }
        }
    }

    private static int mix(int a, int b, float t) {
        int r = (int) (((a >> 16) & 0xFF) * (1 - t) + ((b >> 16) & 0xFF) * t);
        int g = (int) (((a >> 8) & 0xFF) * (1 - t) + ((b >> 8) & 0xFF) * t);
        int bl = (int) ((a & 0xFF) * (1 - t) + (b & 0xFF) * t);
        return 0xFF000000 | r << 16 | g << 8 | bl;
    }

    void setAppearance(boolean visible, float scale, float opacity) {
        if (!visible && controlsVisible) releaseAll();
        controlsVisible = visible;
        this.scale = scale;
        this.opacity = opacity;
        layoutControls(getWidth(), getHeight());
        invalidate();
    }

    boolean controlsVisible() { return controlsVisible; }



    private int menuPlace;
    private boolean menuElsewhere;

    void setMenuElsewhere(boolean on) {
        if (on == menuElsewhere) return;
        menuElsewhere = on;
        invalidate();
    }

    void setMenuPlace(int place) {
        menuPlace = place;
        layoutControls(getWidth(), getHeight());
        invalidate();
    }

    static String withoutMenuPlace(String layout) {
        return layout == null ? null : layout.replaceAll("M\u2261=[^,;]*,[^,;]*,", "M\u2261=NaN,NaN,");
    }

    private void placeMenu(int W, int H, float u, float m) {
        Control menu = controls.get(14);
        if (menuPlace == 0 || !Float.isNaN(menu.px)) return;
        float r = menu.w / 2, lo = m + u * 0.3f, hi = W - m - u * 0.3f;
        float x0 = menuPlace % 3 == 0 ? lo : menuPlace % 3 == 1 ? W * 0.5f : hi;
        float y = menuPlace < 3 ? m + u * 0.4f : H - m - u * 0.4f, step = u * 0.1f;
        for (int k = 0; k * step <= W; k++)
            for (int dir : new int[] {1, -1}) {
                float x = Math.max(lo, Math.min(hi, x0 + dir * k * step));
                if (menuClear(x, y, r, u * 0.05f)) {
                    menu.cx = x;
                    menu.cy = y;
                    return;
                }
            }
        menu.cx = x0;
        menu.cy = y;
    }

    private boolean menuClear(float x, float y, float r, float gap) {
        for (Control c : controls) {
            if (c.kind == KIND_MENU || editing || c.hidden || !inMode(c)) continue;
            if (c.kind == KIND_SCREEN ? !screenButton && !backdropButton() : !controlsVisible || (flexible && c.kind == KIND_STICK)) continue;
            boolean circle = c.kind == KIND_STICK || c.kind == KIND_DPAD;
            float hw = circle ? c.w : c.w / 2, hh = circle ? c.w : c.h / 2;
            if (Math.abs(x - c.cx) < hw + r + gap && Math.abs(y - c.cy) < hh + r + gap) return false;
        }
        return true;
    }

    void setStyle(boolean flexible, boolean showSticks) {
        if (flexible != flexiblePref) releaseAll();
        flexiblePref = flexible;
        this.flexible = flexible || blind;
        if (!flexible) touched();
        this.showSticks = showSticks;
        layoutControls(getWidth(), getHeight());
        invalidate();
    }

    boolean flexibleNow() { return flexible; }

    private static final long MENU_HIDE_MS = 5000;
    private boolean menuShown = true;
    private final Runnable hideMenu = () -> {
        if (!flexible || blind) return;
        menuShown = false;
        invalidate();
    };

    private boolean touched() {
        boolean wasHidden = !menuShown;
        menuShown = true;
        removeCallbacks(hideMenu);
        postDelayed(hideMenu, MENU_HIDE_MS);
        if (wasHidden) invalidate();
        return wasHidden;
    }

    @Override
    protected void onAttachedToWindow() {
        super.onAttachedToWindow();
        touched();
    }

    @Override
    protected void onDetachedFromWindow() {
        removeCallbacks(hideMenu);
        super.onDetachedFromWindow();
    }

    private static final long TITLE_A_MS = 120;
    private int titleBit;
    private long titleAUntil;

    void pulse(int bit) {
        titleBit = bit;
        titleAUntil = SystemClock.uptimeMillis() + TITLE_A_MS;
        listener.onControlsChanged();
        postDelayed(listener::onControlsChanged, TITLE_A_MS + 10);
    }

    int buttons() {
        int b = 0;
        if (editing) return 0;
        for (Control c : controls) {
            if (c.kind == KIND_BUTTON && c.pressed) b |= c.bit;
            if (c.kind == KIND_DPAD) b |= c.dpadBits;
        }
        if (SystemClock.uptimeMillis() < titleAUntil) b |= titleBit;
        return b;
    }
    float stickX(int i) { return controls.get(5 + i).sx; }
    float stickY(int i) { return controls.get(5 + i).sy; }

    @Override
    protected void onSizeChanged(int w, int h, int ow, int oh) {
        layoutControls(w, h);
    }

    private void layoutControls(int W, int H) {
        if (W == 0 || H == 0) return;
        float u = Math.min(W, H) / 7f * scale;
        float m = u * 0.25f;
        for (Control c : controls) {
            c.round = c.round0;
            c.corner = 0.5f;
            c.drawShape = c.shape;
        }
        if (blind) {
            layoutBlind(W, H, u, m);
            applyOwnPlaces(W, H);
            placeMenu(W, H, u, m);
            faceZone(u);
            text.setTextSize(u * 0.34f);
            stroke.setStrokeWidth(Math.max(2f, u * 0.04f));
            return;
        }
        float colL = m + u * 1.6f, colR = W - m - u * 1.6f;
        set(0, colL, m + u * 0.4f, u * 1.6f, u * 0.65f);
        set(1, colL, m + u * 1.25f, u * 1.6f, u * 0.65f);
        set(2, colR, m + u * 0.4f, u * 1.6f, u * 0.65f);
        set(3, colR, m + u * 1.25f, u * 1.6f, u * 0.65f);
        set(4, colL, H * 0.5f - u * 0.1f, u * 0.95f, 0);
        if (flexible) {
            controls.get(5).w = controls.get(6).w = u * 1.05f;
        } else {
            set(5, colL, H - m - u * 1.15f, u * 1.05f, 0);
            set(6, colR, H - m - u * 1.15f, u * 1.05f, 0);
        }
        float fx = colR, fy = H * 0.5f - u * 0.1f, d = u * 0.78f, r = u * 0.72f;
        set(7, fx, fy - d, r, r);
        set(8, fx + d, fy, r, r);
        set(9, fx, fy + d, r, r);
        set(10, fx - d, fy, r, r);
        set(11, W * 0.5f, H - m - u * 0.35f, u * 0.6f, u * 0.6f);
        set(12, colL + u * 1.55f, H - m - u * 0.35f, u * 0.55f, u * 0.55f);
        set(13, colR - u * 1.55f, H - m - u * 0.35f, u * 0.55f, u * 0.55f);
        set(14, m + u * 0.3f, m + u * 0.4f, u * 0.6f, u * 0.6f);
        set(15, W * 0.5f, m + u * 0.35f, u * 0.8f, u * 0.55f);
        applyOwnPlaces(W, H);
        placeMenu(W, H, u, m);
        faceZone(u);
        text.setTextSize(u * 0.34f);
        stroke.setStrokeWidth(Math.max(2f, u * 0.04f));
    }

    private void applyOwnPlaces(int W, int H) {
        for (Control c : controls) {
            if (c.kind == KIND_BUTTON && c.shape != SHAPE_DEFAULT) {
                float s = (float) Math.sqrt(c.w * c.h);
                c.round = c.shape == SHAPE_ROUND;
                c.corner = c.shape == SHAPE_OVAL ? 0.5f : 0.22f;
                switch (c.shape) {
                    case SHAPE_ROUND: c.w = c.h = s; break;
                    case SHAPE_OVAL: c.w = s * 1.56f; c.h = s * 0.64f; break;
                    case SHAPE_SQUARE: c.w = c.h = s * 0.9f; break;
                    case SHAPE_HEX: c.w = s * 1.07f; c.h = s * 0.93f; break;
                    case SHAPE_DIAMOND: c.w = c.h = s * 1.25f; break;
                    default: c.w = s * 1.3f; c.h = s * 0.78f;
                }
            }
            c.w *= c.size;
            c.h *= c.size;
            if (!Float.isNaN(c.px) && !(flexible && c.kind == KIND_STICK)) {
                c.cx = c.px * W;
                c.cy = c.py * H;
            }
        }
    }

    private void layoutBlind(int W, int H, float u, float m) {
        float cw = u * 2.4f, ch = u * 1.05f, lh = u * 0.9f, gap = u * 0.08f;
        set(0, cw / 2, ch / 2, cw, ch);
        set(1, cw / 2, ch + gap + lh / 2, cw, lh);
        set(2, W - cw / 2, ch / 2, cw, ch);
        set(3, W - cw / 2, ch + gap + lh / 2, cw, lh);
        for (int i = 0; i < 4; i++) controls.get(i).corner = 0.22f;
        set(4, u * 0.85f, H - u * 0.85f, u * 0.8f, 0);
        controls.get(5).w = controls.get(6).w = u * 1.05f;
        float d = u * 0.95f, r = u * 0.9f;
        blindU = u;
        blindFx = W - u * 1.85f;
        blindFy = H * 0.57f;
        blindZone = d + r * 0.5f + u * 0.25f;
        set(7, blindFx, blindFy - d, r, r);
        set(8, blindFx + d, blindFy, r, r);
        set(9, blindFx, blindFy + d, r, r);
        set(10, blindFx - d, blindFy, r, r);
        float top = m + u * 0.35f;
        set(14, W * 0.5f - u * 1.1f, top, u * 0.6f, u * 0.6f);
        set(15, W * 0.5f, top, u * 0.8f, u * 0.55f);
        set(11, W * 0.5f + u * 1.1f, top, u * 0.6f, u * 0.6f);
        set(12, W * 0.5f - u * 0.9f, H - m - u * 0.35f, u * 0.6f, u * 0.6f);
        set(13, W * 0.5f + u * 0.9f, H - m - u * 0.35f, u * 0.6f, u * 0.6f);
    }

    private void set(int i, float cx, float cy, float w, float h) {
        Control c = controls.get(i);
        c.cx = cx;
        c.cy = cy;
        c.w = w;
        c.h = h;
        c.hx = Float.NaN;
    }

    private Control controlAt(float x, float y) {
        for (float slack : new float[] {1f, 1.35f}) {
            for (Control c : controls) {
                if (!usable(c)) continue;
                if (faceSwipe() && c.kind == KIND_BUTTON && (c.bit & (Native.A | Native.B | Native.X | Native.Y)) != 0) continue;
                if (c.hit(x, y, slack)) return c;
            }
            if (blind && !faceSwipe() && Math.hypot(x - blindFx, y - blindFy) <= blindZone) {
                Control best = null;
                double bd = Double.MAX_VALUE;
                for (int i = 7; i <= 10; i++) {
                    Control c = controls.get(i);
                    double dd = Math.hypot(x - c.cx, y - c.cy);
                    if (usable(c) && dd < bd) {
                        bd = dd;
                        best = c;
                    }
                }
                if (best != null) return best;
            }
        }
        return null;
    }

    private boolean usable(Control c) {
        if (!controlsVisible && c.kind != KIND_MENU && !editing) return false;
        if (c.kind == KIND_MENU && menuElsewhere && !editing) return false;
        if (flexible && c.kind == KIND_STICK) return false;
        if (!inMode(c) && !(editing && c.kind != KIND_SCREEN)) return false;
        return !c.hidden || editing;
    }

    private void updateStick(Control c, float x, float y) {
        float dx = (x - c.cx) / c.w, dy = -(y - c.cy) / c.w;
        float len = (float) Math.hypot(dx, dy);
        if (len > 1) {
            dx /= len;
            dy /= len;
            if (c == controls.get(5) && stickFollows) {
                if (Float.isNaN(c.hx)) { c.hx = c.cx; c.hy = c.cy; }
                c.cx = x - dx * c.w;
                c.cy = y + dy * c.w;
            }
        }
        c.sx = dx;
        c.sy = dy;
    }

    private void updateDpad(Control c, float x, float y) {
        float dx = x - c.cx, dy = y - c.cy, dead = c.w * 0.25f;
        int b = 0;
        if (dx < -dead && Math.abs(dy) < Math.abs(dx) * 2.4f) b |= Native.LEFT;
        if (dx > dead && Math.abs(dy) < Math.abs(dx) * 2.4f) b |= Native.RIGHT;
        if (dy < -dead && Math.abs(dx) < Math.abs(dy) * 2.4f) b |= Native.UP;
        if (dy > dead && Math.abs(dx) < Math.abs(dy) * 2.4f) b |= Native.DOWN;
        c.dpadBits = b;
    }

    private void release(Control c) {
        c.pressed = false;
        c.sx = c.sy = 0;
        c.dpadBits = 0;
        if (!Float.isNaN(c.hx)) {
            c.cx = c.hx;
            c.cy = c.hy;
            c.hx = Float.NaN;
        }
    }

    private void releaseAll() {
        faceRelease();
        for (Control c : controls) release(c);
        pointers.clear();
        if (drcPointer >= 0) Native.setTouch(false, 0, 0);
        drcPointer = -1;
    }

    private boolean inDrc(float x, float y) { return !drcRect.isEmpty() && drcRect.contains(x, y); }

    private void pictureRect(RectF out) {
        float pa = Native.drcPictureAspect();
        if (!(pa > 0.1f)) pa = 16f / 9f;
        out.set(drcRect);
        float pw = drcRect.width(), ph = drcRect.height();
        if (pw / ph > pa) out.inset((pw - ph * pa) / 2, 0);
        else out.inset(0, (ph - pw / pa) / 2);
    }

    private final RectF pic = new RectF();

    static volatile float fingerX = -1, fingerY = -1;
    static volatile boolean fingerDown;
    static volatile float fingerStartX = -1, fingerStartY = -1;

    private void touchDrc(boolean down, float x, float y) {
        pictureRect(pic);
        float tx = (x - pic.left) / pic.width(), ty = (y - pic.top) / pic.height();
        if (down) {
            float pa = Native.drcPictureAspect(), kx = pa > 16f / 9f ? pa / (16f / 9f) : 1f, ky = pa > 0.1f && pa < 16f / 9f ? (16f / 9f) / pa : 1f;
            fingerX = (tx - 0.5f) * kx + 0.5f;
            fingerY = (ty - 0.5f) * ky + 0.5f;
            if (!fingerDown) {
                fingerStartX = fingerX;
                fingerStartY = fingerY;
            }
        }
        fingerDown = down;
        Native.setDrcTouch(down, Math.max(0, Math.min(1, tx)), Math.max(0, Math.min(1, ty)));
    }

    static float pictureU(float x) {
        float pa = Native.drcPictureAspect(), k = pa > 16f / 9f ? pa / (16f / 9f) : 1f;
        return (x - 0.5f) / k + 0.5f;
    }

    static float pictureV(float y) {
        float pa = Native.drcPictureAspect(), k = pa > 0.1f && pa < 16f / 9f ? (16f / 9f) / pa : 1f;
        return (y - 0.5f) / k + 0.5f;
    }

    private boolean focusOn, focusPressed;
    private final RectF focusGame = new RectF(), focusRect = new RectF();

    private void drawControllerIcon(Canvas canvas, Control c) {
        float w = c.w * 0.62f, h = c.h * 0.5f, x = c.cx, y = c.cy, gr = h * 0.3f;
        android.graphics.Path body = new android.graphics.Path(), grips = new android.graphics.Path();
        body.addRoundRect(x - w / 2, y - h / 2, x + w / 2, y + h * 0.2f, h * 0.35f, h * 0.35f, android.graphics.Path.Direction.CW);
        grips.addCircle(x - w / 2 + gr, y + h * 0.22f, gr, android.graphics.Path.Direction.CW);
        grips.addCircle(x + w / 2 - gr, y + h * 0.22f, gr, android.graphics.Path.Direction.CW);
        body.op(grips, android.graphics.Path.Op.UNION);
        canvas.drawPath(body, stroke);
        float sw = stroke.getStrokeWidth();
        stroke.setStrokeWidth(Math.max(1, sw * 0.7f));
        float dx = x - w * 0.27f, dy = y - h * 0.08f, arm = h * 0.17f;
        canvas.drawLine(dx - arm, dy, dx + arm, dy, stroke);
        canvas.drawLine(dx, dy - arm, dx, dy + arm, stroke);
        float bx = x + w * 0.27f, br = h * 0.07f;
        canvas.drawCircle(bx - h * 0.13f, dy + h * 0.06f, br, stroke);
        canvas.drawCircle(bx + h * 0.13f, dy - h * 0.06f, br, stroke);
        stroke.setStrokeWidth(sw);
    }

    private void drawTouchScreenIcon(Canvas canvas, Control c) {
        int keepFill = fill.getColor(), ink = stroke.getColor() | 0xFF000000;
        float iw = c.w * 0.5f, ih = c.h * 0.5f, x = c.cx, y = c.cy;
        tmp.set(x - iw / 2, y - ih / 2, x + iw / 2, y + ih / 2);
        canvas.drawRoundRect(tmp, ih * 0.12f, ih * 0.12f, stroke);
        fill.setColor(ink);
        float tx = x + iw * 0.12f, ty = y + ih * 0.05f;
        canvas.drawCircle(tx, ty, ih * 0.13f, fill);
        float sw = stroke.getStrokeWidth();
        stroke.setStrokeWidth(Math.max(1, sw * 0.6f));
        canvas.drawCircle(tx, ty, ih * 0.27f, stroke);
        stroke.setStrokeWidth(sw);
        fill.setColor(keepFill);
    }




    private void drawFocus(Canvas canvas) {
        if (!focusOn || !drcMode || drcRect.isEmpty()) return;
        pictureRect(pic);
        focusRect.set(pic.left + pictureU(focusGame.left) * pic.width(), pic.top + pictureV(focusGame.top) * pic.height(),
                pic.left + pictureU(focusGame.right) * pic.width(), pic.top + pictureV(focusGame.bottom) * pic.height());
        if (focusPressed) focusRect.inset(focusRect.width() * 0.04f, focusRect.height() * 0.04f);
        float d = getResources().getDisplayMetrics().density;
        focusRect.inset(-3 * d, -3 * d);
        float sw = stroke.getStrokeWidth();
        int sc = stroke.getColor();
        stroke.setStrokeWidth(5 * d);
        stroke.setColor(0x90000000);
        canvas.drawRoundRect(focusRect, 8 * d, 8 * d, stroke);
        stroke.setStrokeWidth(3 * d);
        stroke.setColor(focusPressed ? 0xFFFFFFFF : 0xFFFFD21F);
        canvas.drawRoundRect(focusRect, 8 * d, 8 * d, stroke);
        stroke.setStrokeWidth(sw);
        stroke.setColor(sc);
    }

    @Override
    public boolean onTouchEvent(MotionEvent e) {
        if (editing) return editTouch(e);
        int action = e.getActionMasked();
        int idx = e.getActionIndex();
        if (faceTouch(e, action, idx)) return true;
        if (action == MotionEvent.ACTION_DOWN && drcBackdrop) {
            noController = MainActivity.firstController() == null;
            restyle();
        }
        boolean changed = false;
        boolean menuWasHidden = touched();
        switch (action) {
            case MotionEvent.ACTION_DOWN:
            case MotionEvent.ACTION_POINTER_DOWN: {
                int id = e.getPointerId(idx);
                float x = e.getX(idx), y = e.getY(idx);
                if (perfTouchDown(id, x, y)) break;
                Control c = controlAt(x, y);
                if (c != null) {
                    if (c.kind == KIND_MENU) {
                        if (!menuWasHidden) listener.onMenu();
                        return true;
                    }
                    if (c.kind == KIND_SCREEN) {
                        if (backdropButton()) {
                            backdropTouch = !backdropTouch;
                            releaseAll();
                            restyle();
                            invalidate();
                        } else listener.onScreenToggle();
                        return true;
                    }
                }
                if (placeBgButton() && bgButtonRect.contains(x, y)) {
                    if (bgPtr < 0) {
                        bgPtr = id;
                        bgStepped = false;
                        postDelayed(bgStep, android.view.ViewConfiguration.getLongPressTimeout());
                    }
                    return true;
                }
                if (c != null) {
                    if (blind) buzz(c);
                    if (c.latch) {
                        c.pressed = !c.pressed;
                        changed = true;
                        break;
                    }
                    pointers.put(id, c);
                    if (c.kind == KIND_STICK) updateStick(c, x, y);
                    else if (c.kind == KIND_DPAD) updateDpad(c, x, y);
                    else c.pressed = true;
                    changed = true;
                } else if (drcPointer < 0 && !controllerView() && inDrc(x, y)) {
                    drcPointer = id;
                    touchDrc(true, x, y);
                } else if (flexible && controlsVisible && !drcMode) {
                    Control s = controls.get(x < getWidth() / 2f ? 5 : 6);
                    if (pointers.indexOfValue(s) < 0) {
                        s.cx = x;
                        s.cy = y;
                        s.sx = s.sy = 0;
                        pointers.put(id, s);
                        changed = true;
                    }
                }
                break;
            }
            case MotionEvent.ACTION_MOVE:
                for (int i = 0; i < e.getPointerCount(); i++) {
                    int id = e.getPointerId(i);
                    float x = e.getX(i), y = e.getY(i);
                    if (id == perfDragPointer) {
                        perfDrag(x, y);
                        continue;
                    }
                    if (id == drcPointer) {
                        touchDrc(true, x, y);
                        continue;
                    }
                    Control c = pointers.get(id);
                    if (c == null) continue;
                    if (c.kind == KIND_STICK) updateStick(c, x, y);
                    else if (c.kind == KIND_DPAD) updateDpad(c, x, y);
                    else if (c.kind == KIND_BUTTON) {
                        Control now = controlAt(x, y);
                        if (now != null && now != c && now.kind == KIND_BUTTON && !now.latch) {
                            release(c);
                            now.pressed = true;
                            pointers.put(id, now);
                        }
                    }
                    changed = true;
                }
                break;
            case MotionEvent.ACTION_UP:
            case MotionEvent.ACTION_POINTER_UP:
            case MotionEvent.ACTION_CANCEL: {
                if (bgPtr >= 0 && (action == MotionEvent.ACTION_CANCEL || e.getPointerId(idx) == bgPtr)) {
                    removeCallbacks(bgStep);
                    bgPtr = -1;
                    if (action != MotionEvent.ACTION_CANCEL && !bgStepped) {
                        bgTv = !bgTvNow();
                        invalidate();
                    }
                    if (action != MotionEvent.ACTION_CANCEL) break;
                }
                if (action == MotionEvent.ACTION_CANCEL) {
                    releaseAll();
                    perfDragPointer = -1;
                    changed = true;
                    break;
                }
                int id = e.getPointerId(idx);
                if (id == perfDragPointer) {
                    perfDragPointer = -1;
                    listener.onOverlayMoved(perfFx, perfFy);
                    invalidate();
                    break;
                }
                if (id == drcPointer) {
                    touchDrc(false, e.getX(idx), e.getY(idx));
                    drcPointer = -1;
                }
                Control c = pointers.get(id);
                if (c != null) {
                    release(c);
                    pointers.remove(id);
                    changed = true;
                }
                break;
            }
            default:
                break;
        }
        if (changed) {
            listener.onControlsChanged();
            invalidate();
        }
        return true;
    }


    @Override
    protected void onDraw(Canvas canvas) {
        boolean tvBack = bgTvNow() && controllerView() && !editing;
        if (tvBack != tvBackdropSent) {
            tvBackdropSent = tvBack;
            Native.setBackdropTv(tvBack);
        }
        if (controllerView() && !editing && !drcRect.isEmpty()) {
            int keep = fill.getColor();
            fill.setColor(tvBack ? Math.round((1 - bgTvLevel()) * 255) << 24 : 0x6E000000);
            canvas.drawRect(drcRect, fill);
            fill.setColor(keep);
        }
        if ((blind || faceSwipe()) && controlsVisible) {
            int keep = stroke.getColor();
            stroke.setColor(0xFFFFFFFF);
            stroke.setAlpha((int) (255 * opacity) / 4);
            canvas.drawCircle(blindFx, blindFy, blindZone, stroke);
            stroke.setColor(keep);
            if (faceSwipe()) drawFaceSwipe(canvas);
        }
        drawPerfHud(canvas);
        if (editing && grid) drawGrid(canvas);
        int a0 = (int) (255 * opacity);
        for (Control c : controls) {
            if (c.kind == KIND_SCREEN && !screenButton && !backdropButton()) continue;
            if (!editing) {
                if (!inMode(c)) continue;
                if (!controlsVisible && c.kind != KIND_MENU && c.kind != KIND_SCREEN) continue;
                if (c.kind == KIND_MENU && (!menuShown || menuElsewhere)) continue;
                if (touchless && (c.kind == KIND_MENU || c.kind == KIND_SCREEN)) continue;
                if (c.hidden) continue;
                if (faceSwipe() && c.kind == KIND_BUTTON && (c.bit & (Native.A | Native.B | Native.X | Native.Y)) != 0) continue;
                if (flexible && c.kind == KIND_STICK && (!showSticks || pointers.indexOfValue(c) < 0)) continue;
            } else if (flexible && c.kind == KIND_STICK) continue;
            drawControl(canvas, c, a0);
        }
        if (editing) drawEditor(canvas);
        else drawFocus(canvas);
        drawBgButton(canvas);
    }


    private boolean stickFollows = true;

    void setStickFollows(boolean on) {
        stickFollows = on;
    }

    private final android.graphics.Path shapePath = new android.graphics.Path();

    private void drawPolygon(Canvas canvas, Control c) {
        float x = c.cx, y = c.cy, hw = c.w / 2, hh = c.h / 2;
        shapePath.reset();
        if (c.drawShape == SHAPE_HEX) {
            shapePath.moveTo(x - hw, y);
            shapePath.lineTo(x - hw / 2, y - hh);
            shapePath.lineTo(x + hw / 2, y - hh);
            shapePath.lineTo(x + hw, y);
            shapePath.lineTo(x + hw / 2, y + hh);
            shapePath.lineTo(x - hw / 2, y + hh);
        } else {
            shapePath.moveTo(x, y - hh);
            shapePath.lineTo(x + hw, y);
            shapePath.lineTo(x, y + hh);
            shapePath.lineTo(x - hw, y);
        }
        shapePath.close();
        android.graphics.CornerPathEffect round = new android.graphics.CornerPathEffect(Math.min(c.w, c.h) * 0.12f);
        fill.setPathEffect(round);
        stroke.setPathEffect(round);
        canvas.drawPath(shapePath, fill);
        canvas.drawPath(shapePath, stroke);
        fill.setPathEffect(null);
        stroke.setPathEffect(null);
    }

    private void drawControl(Canvas canvas, Control c, int a0) {
        if (!Float.isNaN(c.alpha)) a0 = (int) (255 * c.alpha);
        int a = editing && c.hidden ? a0 / 3 : a0;
        boolean active = c.pressed || c.dpadBits != 0 || c.sx != 0 || c.sy != 0 || (editing && c == sel);
        fill.setColor(active ? 0xFFFFFFFF : filled ? 0xFF303030 : 0xFF202020);
        fill.setAlpha(active ? Math.min(255, a + 60) : filled ? a : a / 4);
        stroke.setColor(0xFFFFFFFF);
        stroke.setAlpha(filled && !active ? a / 3 : a);
        text.setColor(active ? 0xFF000000 : 0xFFFFFFFF);
        text.setAlpha(Math.min(255, a + 40));
        switch (c.kind) {
            case KIND_STICK: {
                canvas.drawCircle(c.cx, c.cy, c.w, fill);
                canvas.drawCircle(c.cx, c.cy, c.w, stroke);
                float kx = c.cx + c.sx * c.w * 0.6f, ky = c.cy - c.sy * c.w * 0.6f;
                fill.setColor(0xFFFFFFFF);
                fill.setAlpha(a);
                canvas.drawCircle(kx, ky, c.w * 0.42f, fill);
                break;
            }
            case KIND_DPAD: {
                float s = c.w * 0.36f;
                drawDpadArm(canvas, c, 0, -1, s, (c.dpadBits & Native.UP) != 0, a);
                drawDpadArm(canvas, c, 0, 1, s, (c.dpadBits & Native.DOWN) != 0, a);
                drawDpadArm(canvas, c, -1, 0, s, (c.dpadBits & Native.LEFT) != 0, a);
                drawDpadArm(canvas, c, 1, 0, s, (c.dpadBits & Native.RIGHT) != 0, a);
                break;
            }
            case KIND_SCREEN: {
                tmp.set(c.cx - c.w / 2, c.cy - c.h / 2, c.cx + c.w / 2, c.cy + c.h / 2);
                canvas.drawRoundRect(tmp, c.h / 3, c.h / 3, fill);
                canvas.drawRoundRect(tmp, c.h / 3, c.h / 3, stroke);
                if (backdropButton()) {
                    if (backdropTouch) drawControllerIcon(canvas, c);
                    else drawTouchScreenIcon(canvas, c);
                    break;
                }
                float iw = c.w * 0.5f, ih = c.h * 0.42f;
                tmp.set(c.cx - iw / 2, c.cy - ih / 2, c.cx + iw / 2, c.cy + ih / 2);
                int keep = fill.getColor();
                if (drcMode) fill.setColor(0xFFFFFFFF);
                canvas.drawRect(tmp, drcMode ? fill : stroke);
                fill.setColor(keep);
                break;
            }
            case KIND_MENU: {
                float r = Math.min(c.w, c.h) / 2;
                canvas.drawCircle(c.cx, c.cy, r, fill);
                art.setAlpha(text.getAlpha());
                GameUi.drawFit(canvas, GameUi.bitmap(getContext(), R.drawable.ctl_menu_overlay), c.cx, c.cy, 2 * r, art);
                break;
            }
            default: {
                float inner = c.drawShape == SHAPE_DIAMOND ? 0.62f : 1f;
                if (c.drawShape == SHAPE_HEX || c.drawShape == SHAPE_DIAMOND) {
                    drawPolygon(canvas, c);
                } else if (c.round) {
                    float r = Math.min(c.w, c.h) / 2;
                    canvas.drawCircle(c.cx, c.cy, r, fill);
                    canvas.drawCircle(c.cx, c.cy, r, stroke);
                } else {
                    tmp.set(c.cx - c.w / 2, c.cy - c.h / 2, c.cx + c.w / 2, c.cy + c.h / 2);
                    canvas.drawRoundRect(tmp, c.h * c.corner, c.h * c.corner, fill);
                    canvas.drawRoundRect(tmp, c.h * c.corner, c.h * c.corner, stroke);
                }
                String lbl = c.label;
                float ts = text.getTextSize();
                float fit = c.round || inner < 1 ? Math.min(c.w, c.h) * 0.85f * inner : Math.min(c.w * 0.8f, c.h * 1.6f);
                if (lbl.length() > 2 && text.measureText(lbl) > fit) text.setTextSize(ts * fit / text.measureText(lbl));
                canvas.drawText(lbl, c.cx, c.cy - (text.descent() + text.ascent()) / 2, text);
                text.setTextSize(ts);
            }
        }
    }

    private void drawDpadArm(Canvas canvas, Control c, int dx, int dy, float s, boolean on, int a) {
        if (editing && c == sel) on = true;
        float x = c.cx + dx * s * 1.25f, y = c.cy + dy * s * 1.25f;
        tmp.set(x - s * 0.62f, y - s * 0.62f, x + s * 0.62f, y + s * 0.62f);
        fill.setColor(on ? 0xFFFFFFFF : filled ? 0xFF303030 : 0xFF202020);
        fill.setAlpha(on ? Math.min(255, a + 60) : filled ? a : a / 4);
        canvas.drawRoundRect(tmp, s * 0.2f, s * 0.2f, fill);
        canvas.drawRoundRect(tmp, s * 0.2f, s * 0.2f, stroke);
    }
}
