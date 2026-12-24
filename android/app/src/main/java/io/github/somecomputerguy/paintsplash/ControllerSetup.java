package io.github.somecomputerguy.paintsplash;

import android.content.Context;
import android.graphics.Canvas;
import android.graphics.Paint;
import android.graphics.Path;
import android.graphics.RectF;
import android.graphics.Typeface;
import android.graphics.drawable.Drawable;
import android.os.SystemClock;
import android.view.InputDevice;
import android.view.KeyEvent;
import android.view.View;
import android.widget.LinearLayout;
import android.widget.TextView;

final class ControllerSetup {
    static boolean active;  // a step shows

    private final MainActivity a;
    private final InputDevice dev;
    private final Runnable done;  // after the last step or a cancel (may be null)
    private final boolean sony, asks;
    private boolean advancing;  // a step closes for the next one, not a cancel

    ControllerSetup(MainActivity a, InputDevice dev, Runnable done) {
        this.a = a;
        this.dev = dev;
        this.done = done;
        sony = InputMapper.isSony(dev);
        asks = !sony && !InputMapper.isNintendo(dev) && !InputMapper.odinThor(dev);
    }

    private String s(int res, Object... args) { return a.getString(res, args); }

    /** "Set it up?" for a controller used for the first time (Later: asked again when the app next starts) */
    void offer() {
        begin();
        step(new GameDialog(a).title(R.string.cs_offer_title).message(s(R.string.cs_offer_text, dev.getName()))
                .button(R.string.cs_offer_never, this::asked)
                .button(R.string.cs_offer_later, null)
                .button(R.string.cs_offer_yes, then(() -> { asked(); layout(); })));
    }

    private void asked() { a.prefs.edit().putBoolean("pad_asked@" + dev.getDescriptor(), true).apply(); }

    void start() {
        asked();  // (set up: not offered any more)
        begin();
        layout();
    }

    private void begin() {
        active = true;
        a.holdMenuPause();
        a.usePadMap(dev);
    }

    private void end() {
        active = false;
        a.releaseMenuPause();
        if (done != null) done.run();
        MainActivity.setupEnded();
    }

    /** shows a step; closing it any other way than next() ends the setup */
    private void step(GameDialog d) {
        d.setOnDismissListener(x -> {
            if (advancing) advancing = false;
            else end();
        });
        d.show();
    }

    private GameDialog dialog() { return new GameDialog(a); }

    // GameDialog's buttons close it before they run: they go on through this
    private Runnable then(Runnable step) { return () -> { advancing = true; step.run(); }; }

    private void layout() {
        if (!asks) {
            tryIt();
            return;
        }
        step(dialog().title(R.string.cs_title).message(dev.getName() + "\n\n" + s(R.string.cs_face_text))
                .button(R.string.cs_face_letters, then(() -> choose(true)))
                .button(R.string.cs_face_position, then(() -> choose(false))));
    }

    private void choose(boolean letters) {
        a.applyPadPreset(letters);
        tryIt();
    }

    // ---- try it: the picture and a list of what each button does, the pressed one lit
    private final java.util.Set<Integer> held = new java.util.HashSet<>();

    private void tryIt() {
        InputMapper m = a.inputMapper();
        LinearLayout box = new LinearLayout(a);
        box.setOrientation(LinearLayout.VERTICAL);
        PadPicture pic = new PadPicture(a);
        int h = Math.min(px(300), (int) (a.getResources().getDisplayMetrics().heightPixels * 0.3f));
        box.addView(pic, new LinearLayout.LayoutParams(-1, h));
        java.util.Map<Integer, TextView> rows = new java.util.HashMap<>();
        for (int code : PadPicture.CODES) {
            String what = gameNames(m, code);
            TextView r = new TextView(a);
            r.setText(markName(code) + "  →  " + what);
            r.setTextColor(GameUi.INK);
            r.setTextSize(15);
            r.setPadding(px(10), px(3), px(10), px(3));
            box.addView(r);
            rows.put(code, r);
        }
        // the Wii U buttons no controller button presses
        StringBuilder off = new StringBuilder();
        String[] wiiu = PadRules.names(a);
        for (int j = 0; j < InputMapper.WIIU.length; j++)
            if (m.map[j] == 0) off.append(off.length() == 0 ? "" : ", ").append(wiiu[j]);
        if (off.length() > 0) {
            TextView r = new TextView(a);
            r.setText(s(R.string.cs_taken_off, off));
            r.setTextColor(GameUi.HINT);
            r.setTextSize(15);
            r.setPadding(px(10), px(6), px(10), px(3));
            box.addView(r);
        }
        held.clear();
        GameDialog d = dialog().title(R.string.cs_try_title)
                .message(asks ? s(R.string.cs_try_text, markName(KeyEvent.KEYCODE_BUTTON_START), markName(KeyEvent.KEYCODE_BUTTON_SELECT))
                        : s(R.string.cs_try_only, markName(KeyEvent.KEYCODE_BUTTON_START)))
                .content(box);
        if (asks) d.button(barLabel(R.string.cs_change, KeyEvent.KEYCODE_BUTTON_SELECT), then(this::layout));
        d.button(barLabel(R.string.cs_done, KeyEvent.KEYCODE_BUTTON_START), InputMapper.odinThor(dev) && Profiles.thisDevice() && Profiles.current(a.prefs) != Profiles.AYN_THOR ? then(this::profile) : null);
        // every button is being tried here, so the bar's buttons are pressed by holding one: Start or the button that
        // selects Done, Select Change
        Hold hold = new Hold(d);
        d.watchKeys((code, down, at) -> {
            boolean change = asks && code == KeyEvent.KEYCODE_BUTTON_SELECT;
            if (change || code == KeyEvent.KEYCODE_BUTTON_START || code == InputMapper.menuSelect(dev))
                if (hold.key(code, down, at, change || !asks ? 0 : 1)) return;
            if (down) held.add(code);
            else held.remove(code);
            pic.invalidate();
            TextView r = rows.get(code);
            if (r != null) {
                r.setBackground(down ? GameUi.slot(a, GameUi.GLOW, GameUi.YELLOW) : null);
                if (down) r.requestRectangleOnScreen(new android.graphics.Rect(0, 0, r.getWidth(), r.getHeight()));
            }
        });
        step(d);
    }

    private String barLabel(int label, int code) { return s(R.string.cs_hold, s(label), markName(code)); }

    private static final class Hold extends Drawable implements Runnable {
        private static final long TIME = 600, FACE = 1200, REST = 150;
        private final GameDialog dialog;
        private final Paint paint = new Paint(Paint.ANTI_ALIAS_FLAG);
        private final Path pill = new Path();
        private View button;
        private int code, index;
        private long since, seen, time;

        Hold(GameDialog dialog) {
            this.dialog = dialog;
            paint.setColor(0x66FFFFFF);
        }

        boolean key(int key, boolean down, long at, int bar) {
            if (!down && (key != code || button == null)) return false;
            boolean full = !down && at - since >= time;
            stop();
            if (full) dialog.press(index);
            if (!down || dialog.buttonView(bar) == null) return full;
            code = key;
            index = bar;
            since = at;
            seen = SystemClock.uptimeMillis();
            time = key == KeyEvent.KEYCODE_BUTTON_START || key == KeyEvent.KEYCODE_BUTTON_SELECT ? TIME : FACE;
            button = dialog.buttonView(bar);
            button.setForeground(this);
            button.postOnAnimation(this);
            return false;
        }

        private void stop() {
            if (button == null) return;
            button.removeCallbacks(this);
            button.setForeground(null);
            button = null;
        }

        private long held() { return SystemClock.uptimeMillis() - since; }

        @Override
        public void run() {
            if (button == null || !dialog.isShowing()) return;
            if (held() >= time && SystemClock.uptimeMillis() - seen >= REST) {
                stop();
                dialog.press(index);
                return;
            }
            invalidateSelf();
            button.postOnAnimation(this);
        }

        @Override
        public void draw(Canvas c) {
            long t = held();
            if (t < REST) return;
            android.graphics.Rect b = getBounds();
            pill.rewind();
            pill.addRoundRect(new RectF(b), b.height() / 2f, b.height() / 2f, Path.Direction.CW);
            c.save();
            c.clipPath(pill);
            c.drawRect(b.left, b.top, b.left + b.width() * Math.min(1f, (float) t / time), b.bottom, paint);
            c.restore();
        }

        @Override public void setAlpha(int alpha) {}
        @Override public void setColorFilter(android.graphics.ColorFilter f) {}
        @Override public int getOpacity() { return android.graphics.PixelFormat.TRANSLUCENT; }
    }

    private void profile() {
        step(dialog().title(R.string.cs_profile_title).message(R.string.cs_profile_text)
                .button(R.string.cs_profile_keep, null)
                .button(R.string.cs_profile_use, () -> a.onceStarted(b -> Profiles.apply(b, Profiles.AYN_THOR))));
    }

    private String gameNames(InputMapper m, int code) {
        String[] wiiu = PadRules.names(a);
        StringBuilder b = new StringBuilder();
        for (int j = 0; j < InputMapper.WIIU.length; j++) {
            if (m.map[j] != code) continue;
            if (b.length() > 0) b.append(" · ");
            b.append(wiiu[j]);
        }
        if (b.length() == 0) b.append(s(R.string.cs_nothing));
        if (code == KeyEvent.KEYCODE_BUTTON_SELECT || (m.bitFor(code) & Native.PLUS) != 0) b.append(" (").append(s(R.string.cs_select_hold)).append(')');
        return b.toString();
    }

    /** the controller's own mark for a button: the PlayStation symbols, else the letters as printed */
    private String markName(int code) {
        if (sony) {
            switch (code) {
                case KeyEvent.KEYCODE_BUTTON_A: return "✕";
                case KeyEvent.KEYCODE_BUTTON_B: return "○";
                case KeyEvent.KEYCODE_BUTTON_X: return "□";
                case KeyEvent.KEYCODE_BUTTON_Y: return "△";
                case KeyEvent.KEYCODE_BUTTON_SELECT: return "Create";
                case KeyEvent.KEYCODE_BUTTON_START: return "Options";
            }
        }
        boolean nintendo = InputMapper.isNintendo(dev);
        String f = PadPicture.faceLetter(code, nintendo);
        if (f != null) return f;
        if (nintendo) {
            switch (code) {
                case KeyEvent.KEYCODE_BUTTON_L1: return "L";
                case KeyEvent.KEYCODE_BUTTON_R1: return "R";
                case KeyEvent.KEYCODE_BUTTON_L2: return "ZL";
                case KeyEvent.KEYCODE_BUTTON_R2: return "ZR";
                case KeyEvent.KEYCODE_BUTTON_SELECT: return "−";
                case KeyEvent.KEYCODE_BUTTON_START: return "+";
            }
        }
        switch (code) {
            case KeyEvent.KEYCODE_BUTTON_L1: return "L1 / LB";
            case KeyEvent.KEYCODE_BUTTON_R1: return "R1 / RB";
            case KeyEvent.KEYCODE_BUTTON_L2: return "L2 / LT";
            case KeyEvent.KEYCODE_BUTTON_R2: return "R2 / RT";
            case KeyEvent.KEYCODE_BUTTON_SELECT: return "Select";
            case KeyEvent.KEYCODE_BUTTON_START: return "Start";
            case KeyEvent.KEYCODE_BUTTON_THUMBL: return "L3";
            case KeyEvent.KEYCODE_BUTTON_THUMBR: return "R3";
            case KeyEvent.KEYCODE_DPAD_UP: return "↑";
            case KeyEvent.KEYCODE_DPAD_DOWN: return "↓";
            case KeyEvent.KEYCODE_DPAD_LEFT: return "←";
            case KeyEvent.KEYCODE_DPAD_RIGHT: return "→";
            default: return InputMapper.buttonName(a, code);
        }
    }

    private int px(float v) { return GameUi.px(a, v); }

    private final class PadPicture extends View {
        static final int[] CODES = {KeyEvent.KEYCODE_BUTTON_A, KeyEvent.KEYCODE_BUTTON_B, KeyEvent.KEYCODE_BUTTON_X,
                KeyEvent.KEYCODE_BUTTON_Y, KeyEvent.KEYCODE_BUTTON_L1, KeyEvent.KEYCODE_BUTTON_R1, KeyEvent.KEYCODE_BUTTON_L2,
                KeyEvent.KEYCODE_BUTTON_R2, KeyEvent.KEYCODE_BUTTON_SELECT, KeyEvent.KEYCODE_BUTTON_START,
                KeyEvent.KEYCODE_BUTTON_THUMBL, KeyEvent.KEYCODE_BUTTON_THUMBR, KeyEvent.KEYCODE_DPAD_UP,
                KeyEvent.KEYCODE_DPAD_DOWN, KeyEvent.KEYCODE_DPAD_LEFT, KeyEvent.KEYCODE_DPAD_RIGHT};
        private final Paint p = new Paint(Paint.ANTI_ALIAS_FLAG);

        PadPicture(Context c) { super(c); }

        /** a face button's printed letter: Xbox-style (A bottom), Nintendo's (B bottom); null for other buttons */
        static String faceLetter(int code, boolean nintendo) {
            switch (code) {
                case KeyEvent.KEYCODE_BUTTON_A: return nintendo ? "B" : "A";
                case KeyEvent.KEYCODE_BUTTON_B: return nintendo ? "A" : "B";
                case KeyEvent.KEYCODE_BUTTON_X: return nintendo ? "Y" : "X";
                case KeyEvent.KEYCODE_BUTTON_Y: return nintendo ? "X" : "Y";
                default: return null;
            }
        }

        private String plate(int code, String other) { return InputMapper.isNintendo(dev) ? markName(code) : other; }

        private String tag(int code) {
            InputMapper m = a.inputMapper();
            String[] shortWiiu = {"A", "B", "X", "Y", "L", "R", "ZL", "ZR", "−", "+", "L3", "R3", "▲", "▼", "◀", "▶"};
            StringBuilder b = new StringBuilder();
            for (int j = 0; j < InputMapper.WIIU.length; j++)
                if (m.map[j] == code) b.append(b.length() > 0 ? "+" : "").append(shortWiiu[j]);
            return b.length() == 0 ? "—" : b.toString();
        }

        private float k, ox, oy;  // units to pixels, offset

        private float X(float u) { return ox + u * k; }
        private float Y(float u) { return oy + u * k; }

        @Override
        protected void onDraw(Canvas c) {
            k = Math.min(getWidth() / 1000f, getHeight() / 600f);
            ox = (getWidth() - 1000 * k) / 2;
            oy = (getHeight() - 600 * k) / 2;
            // the body: a wide rounded bar with two grips
            Path body = new Path();
            body.addRoundRect(new RectF(X(120), Y(130), X(880), Y(420)), 140 * k, 140 * k, Path.Direction.CW);
            body.addCircle(X(250), Y(410), 140 * k, Path.Direction.CW);
            body.addCircle(X(750), Y(410), 140 * k, Path.Direction.CW);
            p.setStyle(Paint.Style.FILL);
            p.setColor(0xFFDCD6BE);
            c.drawPath(body, p);
            p.setStyle(Paint.Style.STROKE);
            p.setStrokeWidth(4 * k);
            p.setColor(GameUi.INK);
            c.drawPath(body, p);

            shoulder(c, KeyEvent.KEYCODE_BUTTON_L2, 150, 30, plate(KeyEvent.KEYCODE_BUTTON_L2, sony ? "L2" : "LT"), true);
            shoulder(c, KeyEvent.KEYCODE_BUTTON_L1, 150, 84, plate(KeyEvent.KEYCODE_BUTTON_L1, sony ? "L1" : "LB"), true);
            shoulder(c, KeyEvent.KEYCODE_BUTTON_R2, 670, 30, plate(KeyEvent.KEYCODE_BUTTON_R2, sony ? "R2" : "RT"), false);
            shoulder(c, KeyEvent.KEYCODE_BUTTON_R1, 670, 84, plate(KeyEvent.KEYCODE_BUTTON_R1, sony ? "R1" : "RB"), false);
            // d-pad
            dpad(c, KeyEvent.KEYCODE_DPAD_UP, 250, 235, 0, -1);
            dpad(c, KeyEvent.KEYCODE_DPAD_DOWN, 250, 325, 0, 1);
            dpad(c, KeyEvent.KEYCODE_DPAD_LEFT, 205, 280, -1, 0);
            dpad(c, KeyEvent.KEYCODE_DPAD_RIGHT, 295, 280, 1, 0);
            // face buttons
            for (int code : InputMapper.FACE_CODES) {
                switch (a.inputMapper().placeOf(code)) {
                    case InputMapper.NORTH: face(c, code, 750, 210, 0, -1); break;
                    case InputMapper.SOUTH: face(c, code, 750, 350, 0, 1); break;
                    case InputMapper.WEST: face(c, code, 680, 280, -1, 0); break;
                    default: face(c, code, 820, 280, 1, 0); break;
                }
            }
            // Select / Start
            small(c, KeyEvent.KEYCODE_BUTTON_SELECT, 440, 200, markName(KeyEvent.KEYCODE_BUTTON_SELECT));
            small(c, KeyEvent.KEYCODE_BUTTON_START, 560, 200, markName(KeyEvent.KEYCODE_BUTTON_START));
            // sticks
            stick(c, KeyEvent.KEYCODE_BUTTON_THUMBL, 400, 370, "L3");
            stick(c, KeyEvent.KEYCODE_BUTTON_THUMBR, 600, 370, "R3");
        }

        private void fillFor(int code, int normal) {
            p.setStyle(Paint.Style.FILL);
            p.setColor(held.contains(code) ? GameUi.YELLOW : normal);
        }

        private void outline() {
            p.setStyle(Paint.Style.STROKE);
            p.setStrokeWidth(3 * k);
            p.setColor(GameUi.INK);
        }

        private void text(Canvas c, String t, float x, float y, float size, int color, boolean bold) {
            p.setStyle(Paint.Style.FILL);
            p.setColor(color);
            p.setTextSize(size * k);
            p.setTypeface(Typeface.create("sans-serif", bold ? Typeface.BOLD : Typeface.NORMAL));
            p.setTextAlign(Paint.Align.CENTER);
            c.drawText(t, x, y - (p.descent() + p.ascent()) / 2, p);
        }

        // the game name beside a button, on a small plate
        private void tagAt(Canvas c, int code, float ux, float uy) {
            String t = tag(code);
            p.setTextSize(30 * k);
            float w = p.measureText(t) + 16 * k, h = 38 * k;
            RectF r = new RectF(X(ux) - w / 2, Y(uy) - h / 2, X(ux) + w / 2, Y(uy) + h / 2);
            p.setStyle(Paint.Style.FILL);
            p.setColor(held.contains(code) ? GameUi.YELLOW : 0xFFFFFFFF);
            c.drawRoundRect(r, 10 * k, 10 * k, p);
            p.setStyle(Paint.Style.STROKE);
            p.setStrokeWidth(2 * k);
            p.setColor(GameUi.CYAN_DARK);
            c.drawRoundRect(r, 10 * k, 10 * k, p);
            text(c, t, X(ux), Y(uy), 30, GameUi.CYAN_DARK, true);
        }

        private void shoulder(Canvas c, int code, float ux, float uy, String mark, boolean left) {
            RectF r = new RectF(X(ux), Y(uy), X(ux + 180), Y(uy + 46));
            fillFor(code, 0xFFC9C2A6);
            c.drawRoundRect(r, 18 * k, 18 * k, p);
            outline();
            c.drawRoundRect(r, 18 * k, 18 * k, p);
            text(c, mark, r.centerX(), r.centerY(), 28, GameUi.INK, true);
            tagAt(c, code, left ? ux - 70 : ux + 250, uy + 23);
        }

        private void dpad(Canvas c, int code, float ux, float uy, int dx, int dy) {
            RectF r = new RectF(X(ux - 30), Y(uy - 30), X(ux + 30), Y(uy + 30));
            fillFor(code, 0xFF55626B);
            c.drawRoundRect(r, 8 * k, 8 * k, p);
            outline();
            c.drawRoundRect(r, 8 * k, 8 * k, p);
            tagAt(c, code, ux + dx * 75, uy + dy * 68);
        }

        private void face(Canvas c, int code, float ux, float uy, int dx, int dy) {
            fillFor(code, 0xFF4A565E);
            c.drawCircle(X(ux), Y(uy), 33 * k, p);
            outline();
            c.drawCircle(X(ux), Y(uy), 33 * k, p);
            if (sony) symbol(c, code, X(ux), Y(uy));
            else text(c, faceLetter(code, InputMapper.isNintendo(dev)), X(ux), Y(uy), 34, 0xFFFFFFFF, true);
            tagAt(c, code, ux + dx * 85, uy + dy * 57);
        }

        // ✕ ○ □ △ in their colours
        private void symbol(Canvas c, int code, float x, float y) {
            p.setStyle(Paint.Style.STROKE);
            p.setStrokeWidth(5 * k);
            float r = 15 * k;
            switch (code) {
                case KeyEvent.KEYCODE_BUTTON_A:
                    p.setColor(0xFF8DB8F0);
                    c.drawLine(x - r, y - r, x + r, y + r, p);
                    c.drawLine(x - r, y + r, x + r, y - r, p);
                    break;
                case KeyEvent.KEYCODE_BUTTON_B:
                    p.setColor(0xFFFF7A7A);
                    c.drawCircle(x, y, r, p);
                    break;
                case KeyEvent.KEYCODE_BUTTON_X:
                    p.setColor(0xFFF0A0D0);
                    c.drawRect(x - r, y - r, x + r, y + r, p);
                    break;
                case KeyEvent.KEYCODE_BUTTON_Y:
                    p.setColor(0xFF5CD6B0);
                    Path t = new Path();
                    t.moveTo(x, y - r * 1.1f);
                    t.lineTo(x + r * 1.1f, y + r * 0.8f);
                    t.lineTo(x - r * 1.1f, y + r * 0.8f);
                    t.close();
                    c.drawPath(t, p);
                    break;
            }
        }

        private void small(Canvas c, int code, float ux, float uy, String mark) {
            RectF r = new RectF(X(ux - 40), Y(uy - 16), X(ux + 40), Y(uy + 16));
            fillFor(code, 0xFF55626B);
            c.drawRoundRect(r, 16 * k, 16 * k, p);
            outline();
            c.drawRoundRect(r, 16 * k, 16 * k, p);
            text(c, mark, X(ux), Y(uy + 42), mark.length() == 1 ? 40 : 22, GameUi.INK, false);
            tagAt(c, code, ux, uy - 50);
        }

        private void stick(Canvas c, int code, float ux, float uy, String mark) {
            fillFor(code, 0xFF3D474E);
            c.drawCircle(X(ux), Y(uy), 50 * k, p);
            outline();
            c.drawCircle(X(ux), Y(uy), 50 * k, p);
            text(c, mark, X(ux), Y(uy), 26, 0xFFFFFFFF, true);
            tagAt(c, code, ux, uy + 85);
        }
    }
}
