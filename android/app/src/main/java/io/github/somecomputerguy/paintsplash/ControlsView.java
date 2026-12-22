package io.github.somecomputerguy.paintsplash;

import android.content.Context;
import android.graphics.Canvas;
import android.graphics.Paint;
import android.graphics.RectF;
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
        void onLayoutEdited(String layout, float opacity);
    }

    private static final int KIND_BUTTON = 0, KIND_STICK = 1, KIND_DPAD = 2, KIND_MENU = 3, KIND_SCREEN = 4;

    private static final class Control {
        int kind, bit;
        String label, key;
        float px = Float.NaN, py = Float.NaN, size = 1f;
        boolean hidden;
        float cx, cy, w, h;
        boolean pressed;
        final boolean round;
        float alpha = Float.NaN;
        float sx, sy;
        float hx = Float.NaN, hy;
        int dpadBits;
        Control(int kind, int bit, String label, boolean round) {
            this.kind = kind;
            this.bit = bit;
            this.label = label;
            this.round = round;
            key = "BSDMT".charAt(kind) + label;
        }
        boolean hit(float x, float y, float slack) {
            if (kind == KIND_STICK || kind == KIND_DPAD) {
                float r = w * slack;
                return (x - cx) * (x - cx) + (y - cy) * (y - cy) <= r * r;
            }
            return Math.abs(x - cx) <= w / 2 * slack && Math.abs(y - cy) <= h / 2 * slack;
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
    private boolean flexible;

    ControlsView(Context c, Listener l) {
        super(c);
        listener = l;
        fill.setStyle(Paint.Style.FILL);
        stroke.setStyle(Paint.Style.STROKE);
        text.setTextAlign(Paint.Align.CENTER);
        text.setFakeBoldText(true);
        controls.add(new Control(KIND_BUTTON, Native.ZL, "ZL", false));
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

    private boolean screenButton, swapButton, drcMode;

    private boolean screenButton() { return screenButton || swapButton && controlsVisible || backdropButton(); }

    private boolean drcBackdrop;
    private boolean backdropTouch, noController = true;

    void setDrcBackdrop(boolean on) {
        if (on == drcBackdrop) return;
        drcBackdrop = on;
        backdropTouch = false;
        noController = MainActivity.firstController() == null;
        if (menuPlace != 0) layoutControls(getWidth(), getHeight());
        invalidate();
    }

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
        fill.setColor(0xFF202020);
        fill.setAlpha(a / 4);
        stroke.setColor(0xFFFFFFFF);
        stroke.setAlpha(a);
        canvas.drawRoundRect(r, h / 3, h / 3, fill);
        canvas.drawRoundRect(r, h / 3, h / 3, stroke);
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

    void setSwapButton(boolean on) { swapButton = on; }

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
        if (c.kind == KIND_SCREEN) return screenButton();
        if (backdropButton() && backdropTouch) return c.kind == KIND_MENU || (c.kind == KIND_BUTTON && c.bit == Native.PLUS);
        return !drcMode || (c.kind == KIND_BUTTON && c.bit == Native.PLUS);
    }

    private boolean editing;
    private Control sel;
    private int dragPtr = -1, pinchPtr = -1;
    private float dragDx, dragDy, pinchDist, pinchSize;
    private static final int[] TOOLS = {R.string.edit_size_minus, R.string.edit_size_plus, R.string.edit_hide, R.string.edit_opacity,
            R.string.edit_reset, R.string.edit_done};
    private final RectF[] toolRects = new RectF[TOOLS.length];

    String layoutString() {
        StringBuilder b = new StringBuilder();
        for (Control c : controls) {
            if (Float.isNaN(c.px) && c.size == 1f && !c.hidden && Float.isNaN(c.alpha)) continue;
            b.append(c.key).append('=').append(c.px).append(',').append(c.py).append(',').append(c.size).append(',')
                    .append(c.hidden ? 1 : 0).append(",0,").append(c.alpha).append(';');
        }
        return b.toString();
    }

    void setLayoutString(String s) {
        applyLayoutFields(s);
        layoutControls(getWidth(), getHeight());
        invalidate();
    }

    private void applyLayoutFields(String s) {
        for (Control c : controls) {
            c.px = c.py = Float.NaN;
            c.size = 1f;
            c.hidden = false;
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
                            if (v.length > 5) {
                                float al = Float.parseFloat(v[5]);
                                c.alpha = Float.isNaN(al) ? al : Math.max(0.05f, Math.min(1f, al));
                            }
                        } catch (NumberFormatException ignored) {
                        }
                    }
            }
    }

    void setEditing(boolean on) {
        releaseAll();
        sliderOpen = false;
        sliderPtr = -1;
        editing = on;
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
            case 3:  // the opacity slider under the toolbar, open or closed
                sliderOpen = !sliderOpen;
                sliderPtr = -1;
                invalidate();
                break;
            case 4:
                setLayoutString("");
                opacity = 0.45f;
                sel = null;
                break;
            default:
                String edited = layoutString();
                editing = false;
                sel = null;
                listener.onLayoutEdited(edited, opacity);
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
                    float x = e.getX(di) + dragDx, y = e.getY(di) + dragDy;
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
            boolean off = (i <= 2 && sel == null) || (i == 2 && (sel.kind == KIND_MENU || sel.kind == KIND_SCREEN));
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
        if (i == 3) return getContext().getString(R.string.edit_opacity, Math.round(shownOpacity() * 100));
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
    private final Paint perfText = perfPaint(), perfBox = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final Runnable pollPerf = new Runnable() {
        @Override
        public void run() {
            if (perf == null) return;
            perf.update();
            perfRedraw();
            postDelayed(this, 500);
        }
    };

    java.util.function.Supplier<java.util.List<String>> perfSettings;
    java.util.function.BooleanSupplier perfElsewhere;
    Runnable perfChanged;
    private int perfItems = PerfLine.ALL;
    private float perfFx = -1, perfFy = -1;
    private final android.graphics.RectF perfRect = new android.graphics.RectF();
    private boolean perfMoveMode;
    private int perfDragPointer = -1;
    private float perfDragDx, perfDragDy;

    private void perfRedraw() {
        invalidate();
        if (perfChanged != null) perfChanged.run();
    }

    void setPerfHud(boolean on) {
        if (on == (perf != null)) return;
        removeCallbacks(pollPerf);
        perf = on ? new PerfStats(getContext()) : null;
        if (on) post(pollPerf);
        if (!on) perfMoveMode = false;
        perfRedraw();
    }

    void resetPerfAverage() {
        PerfStats p = perf;
        if (p != null) p.resetAverage();
        invalidate();
    }

    void setPerfItems(int items) {
        perfItems = items;
        perfRedraw();
    }

    void setPerfPosition(float fx, float fy) {
        perfFx = fx;
        perfFy = fy;
        perfRedraw();
    }

    void setPerfMoveMode(boolean on) {
        perfMoveMode = on && perf != null;
        perfRedraw();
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
            perfRedraw();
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
        perfRedraw();
    }

    private String perfVersion;

    String perfLine() {
        PerfStats p = perf;
        if (p == null) return null;
        java.util.List<String> settings = null;
        if ((perfItems & PerfLine.SETTINGS) != 0) {
            settings = new java.util.ArrayList<>();
            if (perfSettings != null) settings.addAll(perfSettings.get());
            String driver = Native.gpuDriverInfo();
            if (!driver.isEmpty()) settings.add(MainActivity.shortDriverName(driver));
            if (perfVersion == null) perfVersion = "v" + CrashLogs.appVersion(getContext());
            settings.add(perfVersion);
        }
        return PerfLine.text(perfItems, p.gameFps, p.avgFps, p.shownFps, p.frameMs, p.frameMaxMs, PerfLine.res(p.resScale, p.resW, p.resH, p.dynMin, p.dynBusy),
                p.cpuPercent, p.gpuPercent, p.fgGpuMs, p.cpuTemp, p.gpuTemp, p.batteryTemp, settings);
    }

    static Paint perfPaint() {
        Paint p = new Paint(Paint.ANTI_ALIAS_FLAG);
        p.setTypeface(android.graphics.Typeface.DEFAULT);
        p.setFontFeatureSettings("tnum");
        return p;
    }

    static float perfLineSize(Paint paint, String text, float w, float h) {
        float size = PerfLine.textSize(w, h);
        paint.setTextSize(size);
        size = PerfLine.fitSize(size, paint.measureText(text), w);
        paint.setTextSize(size);
        return size;
    }

    static void drawPerfLine(Canvas c, String text, float[] box, float size, Paint paint, Paint bg) {
        drawPerfRows(c, java.util.Collections.singletonList(text), box, size, paint, bg);
    }

    static void drawPerfRows(Canvas c, java.util.List<String> rows, float[] box, float size, Paint paint, Paint bg) {
        bg.setColor(0x8C000000);
        c.drawRoundRect(box[0], box[1], box[2], box[3], size * 0.3f, size * 0.3f, bg);
        paint.setColor(0xF2FFFFFF);
        paint.setTextSize(size);
        float cx = (box[0] + box[2]) / 2, mid = (paint.ascent() + paint.descent()) / 2;
        for (int i = 0; i < rows.size(); i++)
            c.drawText(rows.get(i), cx - paint.measureText(rows.get(i)) / 2, box[1] + size * (0.75f + 1.25f * i) - mid, paint);
    }

    private final float[] perfBox4 = new float[4];

    private void drawPerfHud(Canvas canvas) {
        String line = perfLine();
        if (line == null || (perfElsewhere != null && perfElsewhere.getAsBoolean())
                || (line.isEmpty() && !perfMoveMode)) {
            perfRect.setEmpty();
            return;
        }
        if (line.isEmpty()) line = getContext().getString(R.string.perf_move_hint);
        int W = getWidth(), H = getHeight();
        float size = perfLineSize(perfText, line, W, H), textW = perfText.measureText(line), h = size * 1.5f, gap = size / 4;
        Control menu = controls.get(14);
        float[] avoid = menuShown && !menuElsewhere && !menu.hidden
                ? new float[] {menu.cx - menu.w / 2, menu.cy - menu.h / 2, menu.cx + menu.w / 2, menu.cy + menu.h / 2} : null;
        float[] b = perfBox4;
        if (perfFx >= 0) {
            float x = Math.max(0, Math.min(W - textW - size, perfFx * W)), y = Math.max(0, Math.min(H - h, perfFy * H));
            b[0] = x; b[1] = y; b[2] = x + textW + size; b[3] = y + h;
        } else if (!PerfLine.place(textW, size, 0, 0, W, h + 2 * gap, avoid, b)) {
            float y = avoid == null ? gap : avoid[3] + gap;
            b[0] = (W - textW - size) / 2; b[1] = y; b[2] = b[0] + textW + size; b[3] = y + h;
        }
        perfRect.set(b[0], b[1], b[2], b[3]);
        drawPerfLine(canvas, line, b, size, perfText, perfBox);
        if (perfMoveMode || perfDragPointer >= 0) {
            stroke.setColor(0xFFFFCC26);
            stroke.setAlpha(255);
            canvas.drawRoundRect(perfRect, size * 0.3f, size * 0.3f, stroke);
            String hint = getContext().getString(R.string.perf_move_hint);
            if (!hint.equals(line)) {
                float hw = perfText.measureText(hint), hx = Math.max(0, Math.min(W - hw - size, b[0])), hy = b[3] + gap + h > H ? b[1] - gap - h : b[3] + gap;
                float[] hb = {hx, hy, hx + hw + size, hy + h};
                drawPerfLine(canvas, hint, hb, size, perfText, perfBox);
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
        if (!visible && controlsVisible) releaseControls();
        controlsVisible = visible;
        if (visible) menuShown = true;
        this.scale = scale;
        this.opacity = opacity;
        layoutControls(getWidth(), getHeight());
        invalidate();
    }

    boolean controlsVisible() { return controlsVisible; }



    private int menuPlace;
    private boolean menuElsewhere;
    boolean inGameMenu;

    boolean inGameMenu(boolean on) {
        boolean changed = on != inGameMenu;
        inGameMenu = on;
        return changed;
    }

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
        if (inGameMenu) {
            menu.cx = m + u * 0.3f;
            menu.cy = H * 0.28f;
            return;
        }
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
            if (c.kind == KIND_SCREEN ? !screenButton() : !controlsVisible || (flexible && c.kind == KIND_STICK)) continue;
            boolean circle = c.kind == KIND_STICK || c.kind == KIND_DPAD;
            float hw = circle ? c.w : c.w / 2, hh = circle ? c.w : c.h / 2;
            if (Math.abs(x - c.cx) < hw + r + gap && Math.abs(y - c.cy) < hh + r + gap) return false;
        }
        return true;
    }

    void setStyle(boolean flexible) {
        if (flexible != this.flexible) releaseAll();
        this.flexible = flexible;
        if (!flexible) touched();
        layoutControls(getWidth(), getHeight());
        invalidate();
    }

    private static final long MENU_HIDE_MS = 5000;
    private boolean menuShown = true;
    private final Runnable hideMenu = () -> {
        if (!flexible && controlsVisible) return;
        menuShown = false;
        invalidate();
    };

    void controllerUsed() {
        if (!menuShown || controlsVisible || editing) return;
        removeCallbacks(hideMenu);
        hideMenu.run();
    }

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

    int buttons() {
        int b = 0;
        if (editing) return 0;
        for (Control c : controls) {
            if (c.kind == KIND_BUTTON && c.pressed) b |= c.bit;
            if (c.kind == KIND_DPAD) b |= c.dpadBits;
        }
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
        float u = Math.min(Math.min(W, H) / 7f * scale, W / 6.6f);
        float m = u * 0.25f;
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
        set(11, W * 0.5f, H - m - u * (W < u * 8 ? 1.2f : 0.35f), u * 0.6f, u * 0.6f);
        set(12, Math.min(colL + u * 1.55f, W * 0.5f - u * 0.35f), H - m - u * 0.35f, u * 0.55f, u * 0.55f);
        set(13, Math.max(colR - u * 1.55f, W * 0.5f + u * 0.35f), H - m - u * 0.35f, u * 0.55f, u * 0.55f);
        set(14, m + u * 0.3f, m + u * 0.4f, u * 0.6f, u * 0.6f);
        set(15, W * 0.5f, m + u * 0.35f, u * 0.8f, u * 0.55f);
        applyOwnPlaces(W, H);
        placeMenu(W, H, u, m);
        text.setTextSize(u * 0.34f);
        stroke.setStrokeWidth(Math.max(2f, u * 0.04f));
    }

    private void applyOwnPlaces(int W, int H) {
        for (Control c : controls) {
            c.w *= c.size;
            c.h *= c.size;
            if (!Float.isNaN(c.px) && !(flexible && c.kind == KIND_STICK)) {
                c.cx = c.px * W;
                c.cy = c.py * H;
            }
        }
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
                if (c.hit(x, y, slack)) return c;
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

    private void releaseControls() {
        for (Control c : controls) release(c);
        pointers.clear();
    }

    private void releaseAll() {
        releaseControls();
        if (drcPointer >= 0) Native.setTouch(false, 0, 0);
        drcPointer = -1;
    }

    private boolean inDrc(float x, float y) { return !drcRect.isEmpty() && drcRect.contains(x, y); }

    private void pictureRect(RectF out) {
        out.set(drcRect);
        fitPicture(out);
    }

    static void fitPicture(RectF out) {
        float pa = Native.drcPictureAspect();
        if (!(pa > 0.1f)) pa = 16f / 9f;
        float pw = out.width(), ph = out.height();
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

    Runnable realTouch;
    private boolean pointerShown, pointerDown;
    private float pointerU, pointerV;
    private float[] choice;

    void setChoice(float[] box) {
        if (box == null && choice == null) return;
        choice = box;
        invalidate();
    }

    void setPointer(boolean shown, boolean down, float u, float v) {
        if (!shown && !pointerShown) return;
        pointerShown = shown;
        pointerDown = down;
        pointerU = u;
        pointerV = v;
        invalidate();
    }

    @Override
    public void draw(Canvas canvas) {
        super.draw(canvas);
        if ((!pointerShown && choice == null) || drcRect.isEmpty()) return;
        pictureRect(pic);
        if (choice != null) PointerView.corners(canvas, pic, choice);
        if (!pointerShown) return;
        PointerView.mark(canvas, pic, pointerDown, pointerU, pointerV);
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
        if (pointerShown && action == MotionEvent.ACTION_DOWN) realTouch.run();
        if (action == MotionEvent.ACTION_DOWN && drcBackdrop) {
            noController = MainActivity.firstController() == null;
            invalidate();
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
                        if (now != null && now != c && now.kind == KIND_BUTTON) {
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
                    perfRedraw();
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
            if (MainActivity.instance != null) MainActivity.instance.setBackdropTv(tvBack);
        }
        if (controllerView() && !editing && !drcRect.isEmpty()) {
            int keep = fill.getColor();
            fill.setColor(tvBack ? Math.round((1 - bgTvLevel()) * 255) << 24 : 0x6E000000);
            canvas.drawRect(drcRect, fill);
            fill.setColor(keep);
        }
        drawPerfHud(canvas);
        int a0 = (int) (255 * opacity);
        for (Control c : controls) {
            if (c.kind == KIND_SCREEN && !screenButton()) continue;
            if (!editing) {
                if (!inMode(c)) continue;
                if (!controlsVisible && c.kind != KIND_MENU && c.kind != KIND_SCREEN) continue;
                if (c.kind == KIND_MENU && (!menuShown || menuElsewhere)) continue;
                if (touchless && (c.kind == KIND_MENU || c.kind == KIND_SCREEN)) continue;
                if (c.hidden) continue;
                if (flexible && c.kind == KIND_STICK && pointers.indexOfValue(c) < 0) continue;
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

    private void drawControl(Canvas canvas, Control c, int a0) {
        if (!Float.isNaN(c.alpha)) a0 = (int) (255 * c.alpha);
        int a = editing && c.hidden ? a0 / 3 : a0;
        boolean active = c.pressed || c.dpadBits != 0 || c.sx != 0 || c.sy != 0 || (editing && c == sel);
        fill.setColor(active ? 0xFFFFFFFF : 0xFF202020);
        fill.setAlpha(active ? Math.min(255, a + 60) : a / 4);
        stroke.setColor(0xFFFFFFFF);
        stroke.setAlpha(a);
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
                if (c.round) {
                    float r = Math.min(c.w, c.h) / 2;
                    canvas.drawCircle(c.cx, c.cy, r, fill);
                    canvas.drawCircle(c.cx, c.cy, r, stroke);
                } else {
                    tmp.set(c.cx - c.w / 2, c.cy - c.h / 2, c.cx + c.w / 2, c.cy + c.h / 2);
                    canvas.drawRoundRect(tmp, c.h / 2, c.h / 2, fill);
                    canvas.drawRoundRect(tmp, c.h / 2, c.h / 2, stroke);
                }
                String lbl = c.label;
                float ts = text.getTextSize();
                float fit = c.round ? Math.min(c.w, c.h) * 0.85f : Math.min(c.w * 0.8f, c.h * 1.6f);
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
        fill.setColor(on ? 0xFFFFFFFF : 0xFF202020);
        fill.setAlpha(on ? Math.min(255, a + 60) : a / 4);
        canvas.drawRoundRect(tmp, s * 0.2f, s * 0.2f, fill);
        canvas.drawRoundRect(tmp, s * 0.2f, s * 0.2f, stroke);
    }
}
