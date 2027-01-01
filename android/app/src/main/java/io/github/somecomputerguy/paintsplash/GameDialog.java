package io.github.somecomputerguy.paintsplash;

import android.app.Dialog;
import android.content.Context;
import android.graphics.Color;
import android.graphics.Typeface;
import android.graphics.drawable.ColorDrawable;
import android.os.Bundle;
import android.view.Gravity;
import android.view.KeyEvent;
import android.view.View;
import android.view.ViewGroup;
import android.view.Window;
import android.view.WindowInsets;
import android.view.WindowInsetsController;
import android.widget.FrameLayout;
import android.widget.LinearLayout;
import android.widget.ScrollView;
import android.widget.TextView;

import java.util.ArrayList;
import java.util.List;

/**
 * A dialog in the style of the in-game menu (GameUi): a parchment card over the dimmed screen,
 * the title on a cyan plate, a message (scrolling when long), optional ON/OFF rows and bar buttons.
 * Controller buttons as in the menu and the game: B cancels, A presses
 * the button selected with the D-pad. With a controller connected one is selected from the start (the first
 * row of the content / toggles, else the last, green button; a press held from before the dialog doesn't count),
 * and the right stick scrolls a long message.
 */
final class GameDialog extends Dialog {
    interface Toggle { void set(boolean on); }

    private CharSequence title, message;
    private View content;
    private final List<Object[]> toggles = new ArrayList<>();   // {label, boolean[] state, Toggle}
    private final List<Object[]> buttons = new ArrayList<>();   // {label, Runnable}, left to right
    private boolean cancelable = true;
    private android.graphics.Rect within;

    GameDialog(Context c) { super(c, android.R.style.Theme_Translucent_NoTitleBar_Fullscreen); }

    @Override
    protected void onStart() {
        super.onStart();
        MainActivity.dialogShown(this);
    }

    @Override
    protected void onStop() {
        MainActivity.dialogGone(this);
        super.onStop();
    }

    GameDialog title(int res) { title = getContext().getString(res); return this; }
    GameDialog title(CharSequence t) { title = t; return this; }
    GameDialog message(int res) { message = getContext().getString(res); return this; }
    GameDialog message(CharSequence m) { message = m; return this; }

    private TextView messageView;

    /** a shown dialog's message changed (main thread): a progress line */
    void setMessage(CharSequence m) {
        message = m;
        if (messageView != null) messageView.setText(m);
    }
    GameDialog content(View v) { content = v; return this; }

    /** An ON/OFF row; `set` gets each change. */
    GameDialog toggle(CharSequence label, boolean on, Toggle set) {
        toggles.add(new Object[] {label, new boolean[] {on}, set});
        return this;
    }

    /** A button (they appear in the order added, the last one on the right); `run` may be null. */
    GameDialog button(int label, Runnable run) { return button(label, run, true); }

    /** The same, greyed out and without effect when `enabled` is false. */
    GameDialog button(int label, Runnable run, boolean enabled) {
        if (label == R.string.opt_cancel || label == android.R.string.cancel) cancels.add(buttons.size());
        if (label == R.string.opt_ok || label == android.R.string.ok || label == R.string.receiver_close) closes.add(buttons.size());
        buttons.add(new Object[] {getContext().getString(label), run, enabled});
        return this;
    }

    /** a button with a text of its own (not a resource) */
    GameDialog button(CharSequence label, Runnable run) {
        buttons.add(new Object[] {label.toString(), run, true});
        return this;
    }

    GameDialog imageButton(int label, int image, Runnable run) {
        buttons.add(new Object[] {getContext().getString(label), run, true, image});
        return this;
    }

    private boolean needsToggle;

    GameDialog needsToggle() { needsToggle = true; return this; }

    private void toggled() {
        if (!needsToggle || buttonViews.isEmpty()) return;
        boolean any = false;
        for (Object[] t : toggles) any |= ((boolean[]) t[1])[0];
        View v = buttonViews.get(buttonViews.size() - 1);
        v.setEnabled(any);
        v.setFocusable(any);
        v.setAlpha(any ? 1 : 0.4f);
    }

    private int primary = -1;

    GameDialog primary() { primary = buttons.size() - 1; return this; }

    private final java.util.Set<Integer> red = new java.util.HashSet<>();
    private final java.util.Set<Integer> cancels = new java.util.HashSet<>(), closes = new java.util.HashSet<>();

    GameDialog dismisses() { closes.add(buttons.size() - 1); return this; }

    GameDialog destructive() { red.add(buttons.size() - 1); return this; }

    private int primaryIndex() { return primary >= 0 ? primary : buttons.size() - 1; }

    GameDialog cancelable(boolean c) { cancelable = c; return this; }

    private boolean reader;

    GameDialog reader() { reader = true; return this; }

    private java.util.function.BooleanSupplier back;

    GameDialog back(java.util.function.BooleanSupplier b) { back = b; return this; }

    @Override
    public void cancel() {
        if (back == null || !back.getAsBoolean()) super.cancel();
    }

    void toTop() { if (scroll != null) scroll.scrollTo(0, 0); }

    void enable(int index, boolean on) {
        buttons.get(index)[2] = on;
        View v = buttonViews.get(index);
        v.setEnabled(on);
        v.setFocusable(on);
        v.setAlpha(on ? 1 : 0.4f);
    }

    boolean selects() { return MainActivity.isTv(getContext()) || controllerConnected(); }

    private boolean wordsOnly;

    private boolean scrollWords(KeyEvent e) {
        int code = e.getKeyCode(), dir = code == KeyEvent.KEYCODE_DPAD_UP ? -1 : code == KeyEvent.KEYCODE_DPAD_DOWN ? 1 : 0;
        if (dir == 0 || !wordsOnly || scroll == null || !scroll.canScrollVertically(dir) || e.getAction() != KeyEvent.ACTION_DOWN) return false;
        scroll.smoothScrollBy(0, dir * scroll.getHeight() / 3);
        return true;
    }

    private boolean centred;

    GameDialog centred() { centred = true; return this; }

    private Runnable info;

    GameDialog info(Runnable tap) { info = tap; return this; }

    interface Capture { void got(int keyCode, android.view.InputDevice from); }
    private Capture capture;
    private int captureCode;  // the controller button pressed, taken when it is released
    private android.view.InputDevice captureFrom;

    /**
     * Waits for a controller button (InputMapper.assignable; analog triggers and a hat D-pad count
     * as their buttons) and passes it on once released, so its release doesn't reach anything else;
     * Home / Guide cancels. While waiting, the controller doesn't operate the dialog.
     */
    GameDialog captureButton(Capture c) { capture = c; return this; }

    private boolean ofKeys;  // the capture is for a key or a mouse button; Esc and Back cancel

    GameDialog captureKey(Capture c) {
        ofKeys = true;
        return captureButton(c);
    }

    private boolean capturesKey(KeyEvent e) {
        if (e.getKeyCode() == KeyEvent.KEYCODE_BACK && e.isFromSource(android.view.InputDevice.SOURCE_MOUSE)) return true;
        if (!InputMapper.keyAssignable(e)) return false;
        if (e.getAction() == KeyEvent.ACTION_DOWN && e.getRepeatCount() == 0 && captureCode == 0) captureCode = e.getKeyCode();
        else if (e.getAction() == KeyEvent.ACTION_UP && e.getKeyCode() == captureCode) captured();
        return true;
    }

    private boolean capturesMouse(android.view.MotionEvent e) {
        int button = InputMapper.mouseButton(e), wheel = InputMapper.wheel(e);
        if (wheel != 0 && captureCode == 0) {
            captureCode = wheel;
            captured();
            return true;
        }
        if (button == 0 || button == InputMapper.MOUSE_LEFT) return false;
        if (e.getActionMasked() == android.view.MotionEvent.ACTION_BUTTON_PRESS && captureCode == 0) captureCode = button;
        else if (e.getActionMasked() == android.view.MotionEvent.ACTION_BUTTON_RELEASE && button == captureCode) captured();
        return true;
    }

    @Override
    public boolean dispatchTouchEvent(android.view.MotionEvent e) {
        boolean other = capture != null && ofKeys && e.isFromSource(android.view.InputDevice.SOURCE_MOUSE) && (captureCode > InputMapper.MOUSE || (e.getButtonState() & ~android.view.MotionEvent.BUTTON_PRIMARY) != 0);
        return other || super.dispatchTouchEvent(e);
    }

    interface KeyWatch { void key(int keyCode, boolean down, long at); }
    private KeyWatch watch;
    private final java.util.Set<Integer> analogHeld = new java.util.HashSet<>();

    /**
     * Every controller button goes to `w` (pressed and released; analog triggers and a hat D-pad as their buttons)
     * instead of operating the dialog; Home / Guide does nothing.
     */
    GameDialog watchKeys(KeyWatch w) { watch = w; return this; }

    @Override
    public boolean dispatchKeyEvent(KeyEvent e) {
        int code = e.getKeyCode();
        if (watch != null && (InputMapper.isController(e.getDevice()) || KeyEvent.isGamepadButton(code))) {
            if (code == KeyEvent.KEYCODE_BACK) code = KeyEvent.KEYCODE_BUTTON_SELECT;
            if (code == KeyEvent.KEYCODE_BUTTON_MODE) return true;
            if (e.getAction() == KeyEvent.ACTION_DOWN && e.getRepeatCount() == 0) watch.key(code, true, e.getEventTime());
            else if (e.getAction() == KeyEvent.ACTION_UP) watch.key(code, false, e.isCanceled() ? 0 : e.getEventTime());
            return true;
        }
        if (capture != null && ofKeys) return capturesKey(e) || super.dispatchKeyEvent(e);
        if (capture == null || !(InputMapper.isController(e.getDevice()) || KeyEvent.isGamepadButton(code)))
            return scrollWords(e) || capture == null && SetupMusic.key(e) || operates(e);
        if (code == KeyEvent.KEYCODE_BACK) code = KeyEvent.KEYCODE_BUTTON_SELECT;
        if (code == KeyEvent.KEYCODE_BUTTON_MODE) {
            if (e.getAction() == KeyEvent.ACTION_UP) dismiss();
            return true;
        }
        if (!InputMapper.assignable(code)) return true;
        if (e.getAction() == KeyEvent.ACTION_DOWN && captureCode == 0) {
            captureCode = code;
            captureFrom = e.getDevice();
        } else if (e.getAction() == KeyEvent.ACTION_UP && code == captureCode && ofCapture(e)) captured();
        return true;
    }

    /** A list that scrolls moves the focus before onKeyDown is asked: the sound for both ways is here. */
    private boolean operates(KeyEvent e) {
        int code = e.getKeyCode();
        boolean moves = e.getAction() == KeyEvent.ACTION_DOWN && (code == KeyEvent.KEYCODE_TAB || code >= KeyEvent.KEYCODE_DPAD_UP && code <= KeyEvent.KEYCODE_DPAD_RIGHT);
        View before = moves ? getCurrentFocus() : null;
        boolean r = super.dispatchKeyEvent(e);
        if (before != null && !before.isSoundEffectsEnabled() && getCurrentFocus() != before) sound(MenuSounds.CURSOR);
        return r;
    }

    @Override
    public boolean dispatchGenericMotionEvent(android.view.MotionEvent e) {
        if (watch != null && InputMapper.isController(e.getDevice())) {
            java.util.List<Integer> held = InputMapper.analogButtons(e);
            for (Integer c : new java.util.ArrayList<>(analogHeld))
                if (!held.contains(c)) { analogHeld.remove(c); watch.key(c, false, e.getEventTime()); }
            for (int c : held)
                if (analogHeld.add(c)) watch.key(c, true, e.getEventTime());
            return true;
        }
        if (capture != null && ofKeys) return capturesMouse(e) || super.dispatchGenericMotionEvent(e);
        if (capture == null && InputMapper.isController(e.getDevice()) && e.getAction() == android.view.MotionEvent.ACTION_MOVE) {
            rightStick(e);
            SetupMusic.motion(e);
        }
        if (capture == null || !InputMapper.isController(e.getDevice())) return super.dispatchGenericMotionEvent(e);
        java.util.List<Integer> held = InputMapper.analogButtons(e);
        if (captureCode == 0 && !held.isEmpty()) {
            captureCode = held.get(0);
            captureFrom = e.getDevice();
        } else if (captureCode != 0 && !held.contains(captureCode) && isAnalog(captureCode) && ofCapture(e)) captured();
        return true;
    }

    private boolean ofCapture(android.view.InputEvent e) { return captureFrom == null || captureFrom.getId() == e.getDeviceId(); }

    private static boolean isAnalog(int code) {
        return code == KeyEvent.KEYCODE_BUTTON_L2 || code == KeyEvent.KEYCODE_BUTTON_R2 || code == KeyEvent.KEYCODE_DPAD_UP
                || code == KeyEvent.KEYCODE_DPAD_DOWN || code == KeyEvent.KEYCODE_DPAD_LEFT || code == KeyEvent.KEYCODE_DPAD_RIGHT;
    }

    // the right stick scrolls the message (each frame while held, faster the further it is pushed)
    private ScrollView scroll;
    private float stickY;
    private boolean stickRunning;

    private void rightStick(android.view.MotionEvent e) {
        android.view.InputDevice dev = e.getDevice();
        boolean zrz = dev.getMotionRange(android.view.MotionEvent.AXIS_Z) != null
                && dev.getMotionRange(android.view.MotionEvent.AXIS_RZ) != null;
        int ax = zrz ? android.view.MotionEvent.AXIS_RZ : android.view.MotionEvent.AXIS_RY;
        android.view.InputDevice.MotionRange r = dev.getMotionRange(ax, e.getSource());
        float v = r == null ? 0 : e.getAxisValue(ax);
        float flat = r == null ? 0 : Math.max(r.getFlat(), 0.2f);
        stickY = Math.abs(v) < flat ? 0 : (v - Math.signum(v) * flat) / (1f - flat);
        if (stickY != 0 && !stickRunning && scroll != null) {
            stickRunning = true;
            android.view.Choreographer.getInstance().postFrameCallback(stickFrame);
        }
    }

    private final android.view.Choreographer.FrameCallback stickFrame = new android.view.Choreographer.FrameCallback() {
        @Override
        public void doFrame(long t) {
            if (stickY == 0 || scroll == null || !isShowing()) { stickRunning = false; return; }
            float s = Math.signum(stickY) * stickY * stickY;  // (fine control near the centre)
            scroll.scrollBy(0, Math.round(s * px(22)));
            android.view.Choreographer.getInstance().postFrameCallback(this);
        }
    };

    /** a controller is connected (InputMapper.isController) */
    private static boolean controllerConnected() {
        for (int id : android.view.InputDevice.getDeviceIds())
            if (InputMapper.isController(android.view.InputDevice.getDevice(id))) return true;
        return false;
    }

    /** With a controller, the first row of the content / toggles, else the last enabled button (the green one). */
    private void preselect(View body, List<View> rows) {
        if (capture != null || watch != null || !selects()) return;
        View target = null;
        ArrayList<View> f = body.getFocusables(View.FOCUS_DOWN);
        if (!f.isEmpty()) target = f.get(0);
        else if (!rows.isEmpty()) target = rows.get(0);
        else if (red.contains(primaryIndex())) {
            for (int i = 0; i < buttonViews.size() && target == null; i++)
                if (!red.contains(i) && buttonViews.get(i).isEnabled()) target = buttonViews.get(i);
        }
        else if (primaryIndex() >= 0 && primaryIndex() < buttonViews.size() && buttonViews.get(primaryIndex()).isEnabled()) target = buttonViews.get(primaryIndex());
        else for (int i = buttonViews.size() - 1; i >= 0 && target == null; i--)
            if (buttonViews.get(i).isEnabled()) target = buttonViews.get(i);
        if (target == null) return;
        View t = target;
        t.post(() -> {
            t.requestFocusFromTouch();  // (leaves touch mode, so it shows selected and A presses it)
            if (scroll != null && isInside(t, scroll)) {
                // the message's start stays in view when the row fits on the first screenful as well
                android.graphics.Rect r = new android.graphics.Rect();
                t.getDrawingRect(r);
                scroll.offsetDescendantRectToMyCoords(t, r);
                if (r.bottom + scroll.getScrollY() <= scroll.getHeight()) scroll.scrollTo(0, 0);
            }
        });
    }

    private static boolean isInside(View v, View ancestor) {
        for (android.view.ViewParent p = v.getParent(); p != null; p = p.getParent()) if (p == ancestor) return true;
        return false;
    }

    private void captured() {
        Capture c = capture;
        int code = captureCode;
        capture = null;
        dismiss();
        c.got(code, captureFrom);
    }
    GameDialog within(android.graphics.Rect r) { within = r; return this; }

    /** Presses the button at `index` (in the order added), as a tap would. */
    void press(int index) {
        if (index < buttonViews.size()) buttonViews.get(index).performClick();
    }

    private final List<View> buttonViews = new ArrayList<>();

    /** the button at `index` (in the order added) once shown, else null */
    View buttonView(int index) { return index < buttonViews.size() ? buttonViews.get(index) : null; }

    private int px(float v) { return GameUi.px(getContext(), v); }

    private static boolean gameArt() { return GameIcons.get(GameIcons.VALUE) != null; }

    private void sound(int which) {
        Context c = getContext();
        while (c instanceof android.content.ContextWrapper && !(c instanceof MainActivity)) c = ((android.content.ContextWrapper) c).getBaseContext();
        if (c instanceof MainActivity) MenuSounds.play((MainActivity) c, which);
    }

    @Override
    protected void onCreate(Bundle state) {
        super.onCreate(state);
        setCancelable(cancelable);
        setCanceledOnTouchOutside(false);
        Window w = getWindow();
        w.setBackgroundDrawable(new ColorDrawable(0x99203448));
        w.setLayout(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.MATCH_PARENT);
        root = build();
        setContentView(root);
        ((View) root.getParent()).addOnLayoutChangeListener((v, l, t, r, b, ol, ot, or, ob) -> {
            if (or > ol && r - l != or - ol) v.post(() -> turned(v.getWidth(), v.getHeight()));
        });
        MainActivity.checkButtons("dialog " + title, root);
        preselect(body, rows);
        WindowInsetsController ic = w.getInsetsController();
        if (ic != null) {
            ic.hide(WindowInsets.Type.systemBars());
            ic.setSystemBarsBehavior(WindowInsetsController.BEHAVIOR_SHOW_TRANSIENT_BARS_BY_SWIPE);
        }
    }

    private FrameLayout root;
    private LinearLayout body;
    private final List<View> rows = new ArrayList<>();
    private View infoView;
    private boolean themed;

    void lookArrived(boolean fade) {
        if (root != null && isShowing() && within == null && !themed && gameArt()) rebuild(fade);
    }

    private int turnedW, turnedH;  // the window's size after the device was turned or unfolded

    private void turned(int w, int h) {
        if (!isShowing() || w == turnedW && h == turnedH) return;
        turnedW = w;
        turnedH = h;
        within = null;  // its place belongs to the page as it was
        rebuild(false);
    }

    private void rebuild(boolean fade) {
        View focus = getCurrentFocus(), before = new View(getContext());
        int button = buttonViews.indexOf(focus), row = rows.indexOf(focus), at = scroll == null ? 0 : scroll.getScrollY();
        boolean words = focus != null && focus == scroll, about = focus != null && focus == infoView;
        ViewGroup window = (ViewGroup) root.getParent();
        if (fade) {
            android.graphics.Picture old = new android.graphics.Picture();
            root.draw(old.beginRecording(root.getWidth(), root.getHeight()));
            old.endRecording();
            before.setBackground(new android.graphics.drawable.PictureDrawable(old));
            window.addView(before);
        }
        window.removeView(root);
        root = build();
        window.addView(root);
        View next = button >= 0 ? buttonViews.get(button) : row >= 0 ? rows.get(row) : words ? scroll : about ? infoView : focus;
        if (next != null) next.requestFocus();
        ScrollView s = scroll;
        if (s != null) s.post(() -> s.scrollTo(0, at));
        if (fade) SetupArt.fadeIn(root, () -> before.animate().alpha(0).setDuration(150).withEndAction(() -> window.removeView(before)));
    }

    private FrameLayout build() {
        if (content != null && content.getParent() != null) ((ViewGroup) content.getParent()).removeView(content);
        buttonViews.clear();
        rows.clear();
        Context c = getContext();
        boolean bare = message == null && content == null && toggles.isEmpty();
        FrameLayout root = new FrameLayout(c);
        root.addView(Fingers.rest(c), new FrameLayout.LayoutParams(-1, -1));
        android.util.DisplayMetrics display = c.getResources().getDisplayMetrics();
        int screenW = turnedW > 0 ? turnedW : display.widthPixels, screenH = turnedH > 0 ? turnedH : display.heightPixels;
        int maxW = Math.min(screenW - px(64), px(760));
        LinearLayout card = new LinearLayout(c);
        card.setOrientation(LinearLayout.VERTICAL);
        float unit = Math.min(screenW / 1280f, screenH / 720f);
        card.setBackground(new GameUi.Parchment(c));
        int frame = Math.round(52 * unit);  // (clear of the blue line along it)
        card.setPadding(frame + px(20), frame + px(12), frame + px(20), frame + px(14));
        if (within != null) {
            card.setBackgroundResource(R.drawable.setup_box);
            android.graphics.Rect pad = new android.graphics.Rect();
            card.getBackground().getPadding(pad);
            card.setPadding(pad.left + px(6), pad.top + px(2), pad.right + px(6), pad.bottom + px(4));
        }
        FrameLayout.LayoutParams clp = new FrameLayout.LayoutParams(-2, -2, Gravity.CENTER);
        clp.topMargin = px(8);
        clp.bottomMargin = px(8);  // (the card fits the screen: the scrolling part shrinks, the buttons stay in view)
        if (within != null) {
            FrameLayout slot = new FrameLayout(c);
            slot.addView(card, new FrameLayout.LayoutParams(-1, -2, Gravity.CENTER));
            FrameLayout.LayoutParams slp = new FrameLayout.LayoutParams(within.width(), within.height(), Gravity.LEFT | Gravity.TOP);
            root.addOnLayoutChangeListener((v, l, t, r, b, ol, ot, or, ob) -> {
                int[] at = new int[2];
                v.getLocationOnScreen(at);
                int left = within.left - at[0], top = within.top - at[1], height = Math.min(within.height(), b - t - top);
                if (slp.leftMargin == left && slp.topMargin == top && slp.height == height) return;
                slp.leftMargin = left;
                slp.topMargin = top;
                slp.height = height;
                v.post(v::requestLayout);
            });
            root.addView(slot, slp);
        } else root.addView(card, clp);

        boolean game = themed = within == null && gameArt();
        TextView m = null;
        if (message != null) {
            if (game) {
                MenuText g = new MenuText(c);
                g.font(GameFont.get(GameFont.POP), MenuArt.PAPER_INK, MenuArt.PAPER_INK, 0);
                m = g;
            } else m = new TextView(c);
            messageView = m;
            if (game) m.setGravity(Gravity.CENTER_HORIZONTAL);
            m.setText(message);
            m.setTextColor(GameUi.INK);
            m.setTextSize(game ? 19 : 17);
            m.setLineSpacing(0, 1.1f);
        }
        boolean inline = false;
        if (title != null) {
            GameUi.OutlinedText t = new GameUi.OutlinedText(c);
            t.setText(title);
            t.setTextColor(Color.WHITE);
            t.setTextSize(22);
            t.setTypeface(Typeface.create("sans-serif-black", Typeface.NORMAL));
            t.setPadding(px(24), px(6), px(26), px(12));  // (the plate leaves its shadow's room below)
            t.setBackground(new GameUi.TabPlate(c, false, GameUi.GREEN));
            t.outline = GameUi.GREEN.dark;
            if (game) {
                t.setBackground(new GameUi.GameBand(c, GameIcons.HEADER));
                t.outline = MenuArt.INK;
                t.setPadding(px(44), px(8), px(44), px(10));
                t.setGravity(Gravity.CENTER);
                t.setMaxLines(1);
                t.fit = 0.5f;
                t.setMinHeight(px(56));
            }
            LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(-2, -2);
            lp.bottomMargin = px(14);
            if (bare || game) lp.gravity = Gravity.CENTER_HORIZONTAL;
            int most = (within != null ? within.width() : maxW) - card.getPaddingLeft() - card.getPaddingRight() - (info == null ? 0 : px(68));
            t.measure(View.MeasureSpec.UNSPECIFIED, View.MeasureSpec.UNSPECIFIED);
            if (game && t.getMeasuredWidth() > most) t.setPadding(px(20), t.getPaddingTop(), px(20), t.getPaddingBottom());
            if (info != null) {
                t.setMaxWidth(most);
                t.measure(View.MeasureSpec.UNSPECIFIED, View.MeasureSpec.UNSPECIFIED);
            }
            int room = (within != null ? within.width() : maxW) - card.getPaddingLeft() - card.getPaddingRight() - t.getMeasuredWidth() - px(20)
                    - (info == null ? 0 : px(68));
            int lines = 0;
            if (m != null && room > 0) {
                m.measure(View.MeasureSpec.makeMeasureSpec(room, View.MeasureSpec.EXACTLY), View.MeasureSpec.UNSPECIFIED);
                lines = m.getLineCount();
            }
            inline = DialogLook.inline(content != null, lines, game);
            if (info == null && !inline) card.addView(t, lp);
            else {
                LinearLayout head = new LinearLayout(c);
                head.setGravity(Gravity.CENTER_VERTICAL);
                lp.bottomMargin = 0;
                head.addView(t, lp);
                if (inline) {
                    LinearLayout.LayoutParams mlp = info == null ? new LinearLayout.LayoutParams(-2, -2) : new LinearLayout.LayoutParams(0, -2, 1);
                    mlp.leftMargin = px(20);
                    mlp.bottomMargin = px(6);
                    head.addView(m, mlp);
                } else head.addView(new View(c), new LinearLayout.LayoutParams(0, 1, 1));
                if (info != null) {
                    android.widget.ImageView i = new android.widget.ImageView(c, null);  // (c alone: it would not read the theme, see OwnSounds)
                    infoView = i;
                    i.setImageResource(R.drawable.setup_info);
                    i.setScaleType(android.widget.ImageView.ScaleType.FIT_CENTER);
                    i.setFocusable(true);
                    i.setContentDescription(c.getString(R.string.setup_details));
                    i.setImageTintMode(android.graphics.PorterDuff.Mode.MULTIPLY);
                    i.setImageTintList(GameUi.pressTint());
                    i.setOnClickListener(v -> { sound(MenuSounds.DECIDE); info.run(); });
                    LinearLayout.LayoutParams ilp = new LinearLayout.LayoutParams(px(52), px(52));
                    ilp.leftMargin = px(16);
                    head.addView(i, ilp);
                }
                LinearLayout.LayoutParams hlp = new LinearLayout.LayoutParams(info == null ? -2 : -1, -2);
                hlp.bottomMargin = inline ? 0 : px(14);
                if (info == null || game) hlp.gravity = Gravity.CENTER_HORIZONTAL;
                card.addView(head, hlp);
            }
        }

        // message and content scroll together when they don't fit; the toggles and the buttons stay in view below
        body = new LinearLayout(c);
        body.setOrientation(LinearLayout.VERTICAL);
        if (m != null && !inline) body.addView(m, new LinearLayout.LayoutParams(-1, -2));
        if (content != null) body.addView(content, new LinearLayout.LayoutParams(-1, -2));
        ScrollView scroll = new ScrollView(c) {
            @Override
            protected void onMeasure(int wSpec, int hSpec) {  // at most 55% of the screen
                // (less when the card shrinks it to keep the buttons in view: a tall 20:9 phone at its default
                // display size pushed them out of the card, issue #59)
                int cap = (int) (screenH * 0.55f);
                if (MeasureSpec.getMode(hSpec) == MeasureSpec.UNSPECIFIED || MeasureSpec.getSize(hSpec) > cap)
                    hSpec = MeasureSpec.makeMeasureSpec(cap, MeasureSpec.AT_MOST);
                super.onMeasure(wSpec, hSpec);
            }
        };
        GameUi.themeScroll(scroll);
        if (game && content != null) {
            android.graphics.drawable.GradientDrawable well = new android.graphics.drawable.GradientDrawable();
            well.setColor(0x14000000);
            well.setStroke(Math.max(1, px(1.5f)), 0x33000000);
            well.setCornerRadius(px(10));
            scroll.setBackground(well);
            scroll.setPadding(px(14), px(10), px(14) + scroll.getPaddingRight(), px(10));
            scroll.setClipToPadding(true);
        }
        scroll.addView(body);
        // (more than a few: they scroll with the message, else they and the buttons would not fit a phone held
        // sideways, the GamePad device's menu)
        boolean scrollToggles = toggles.size() > 3;
        boolean scrolls = !bare && (!inline || scrollToggles);
        this.scroll = scrolls ? scroll : null;
        ReaderView figure = reader && game && scrolls ? ReaderView.create(c) : null;
        LinearLayout.LayoutParams scrollLp = new LinearLayout.LayoutParams(-1, -2, 1);
        if (figure != null) {
            LinearLayout pair = new LinearLayout(c);
            LinearLayout.LayoutParams beside = new LinearLayout.LayoutParams(-2, -2);
            beside.leftMargin = px(READER_GAP);
            beside.gravity = Gravity.BOTTOM;
            LinearLayout.LayoutParams words = new LinearLayout.LayoutParams(0, -2, 1);
            words.gravity = Gravity.CENTER_VERTICAL;
            pair.addView(scroll, words);
            pair.addView(figure, beside);
            card.addView(pair, scrollLp);
        } else if (scrolls) card.addView(scroll, scrollLp);
        for (Object[] t : toggles) {
            View r = toggleRow(t);
            rows.add(r);
            if (scrollToggles) body.addView(r);
            else card.addView(r);
        }

        View buttonRows = null;
        if (!buttons.isEmpty()) {
            // right-aligned like before; buttons that don't fit go on to a second row (never cut off)
            GameUi.ButtonRows row = game ? null : new GameUi.ButtonRows(c, px(12));
            if (!game) row.centre = centred || bare;
            java.util.Set<Integer> drawRed = DialogLook.red(cancels, red);
            for (int i = 0; i < buttons.size(); i++) {
                Object[] b = buttons.get(i);
                Runnable run = (Runnable) b[1];
                // the last button confirms: green (a lone OK too)
                GameUi.OutlinedText v = new GameUi.OutlinedText(c);
                v.setText((String) b[0]);
                boolean cancel = cancels.contains(i);
                v.setOnClickListener(x -> {
                    sound(cancel ? MenuSounds.CANCEL : MenuSounds.DECIDE);
                    dismiss();
                    if (run != null) run.run();
                });
                if (within == null && gameArt()) {
                    int kind = DialogLook.kind(cancel, closes.contains(i), drawRed.contains(i), !cancels.isEmpty());
                    if (kind == DialogLook.DISMISS) GameUi.gamePill(v, GameIcons.BACK, GameIcons.BACK_DOWN, 0xFF1E1E1E);
                    else if (kind == DialogLook.DESTRUCTIVE) GameUi.gamePill(v, GameIcons.QUIT, GameIcons.QUIT_DOWN, GameUi.CORAL.dark);
                    else GameUi.gameValue(v);
                    GameUi.corners(v);
                    v.setMinHeight(0);
                } else {
                    GameUi.artButton(v, i == primaryIndex());
                    if (drawRed.contains(i)) GameUi.redButton(v);
                    v.outlines = GameUi.valueEdge(i == primaryIndex() && !drawRed.contains(i));
                }
                v.setMaxLines(1);
                if (game || within != null) v.fit = 0.5f;
                v.setPadding(v.getPaddingLeft(), 0, v.getPaddingRight(), 0);
                if (game) v.setPadding(Math.round(buttonH() * 0.6f), 0, Math.round(buttonH() * 0.6f), 0);
                v.setMinWidth(px(130));
                int bw = -2;
                if (b.length > 3) {
                    android.graphics.drawable.Drawable art = c.getDrawable((Integer) b[3]);
                    v.setText("");
                    v.setContentDescription((String) b[0]);
                    v.setBackground(art);
                    v.setBackgroundTintMode(android.graphics.PorterDuff.Mode.MULTIPLY);
                    v.setBackgroundTintList(GameUi.pressTint());
                    bw = (game ? buttonH() : px(52)) * art.getIntrinsicWidth() / art.getIntrinsicHeight();
                    v.setMinWidth(bw);
                }
                if (!(Boolean) b[2]) {
                    v.setEnabled(false);
                    v.setFocusable(false);
                    v.setAlpha(0.4f);
                }
                buttonViews.add(v);
                if (!game) row.addView(v, new android.view.ViewGroup.LayoutParams(bw, px(52)));
            }
            toggled();
            LinearLayout.LayoutParams rowLp = new LinearLayout.LayoutParams(-1, -2);
            rowLp.topMargin = px(18);
            card.addView(buttonRows = game ? gameButtons(maxW - card.getPaddingLeft() - card.getPaddingRight()) : row, rowLp);
        }
        if (within == null) {
            int inner = 0;
            if (messageView != null) inner = (int) Math.ceil(android.text.Layout.getDesiredWidth(message, messageView.getPaint()));
            for (int i = 0; i < card.getChildCount(); i++) {
                View v = card.getChildAt(i);
                if (v == scroll || v == scroll.getParent()) continue;
                v.measure(View.MeasureSpec.UNSPECIFIED, View.MeasureSpec.UNSPECIFIED);
                inner = Math.max(inner, v.getMeasuredWidth());
            }
            if (content != null) {
                content.measure(View.MeasureSpec.UNSPECIFIED, View.MeasureSpec.UNSPECIFIED);
                inner = Math.max(inner, content.getMeasuredWidth());
            }
            int wanted = inner + card.getPaddingLeft() + card.getPaddingRight() + scroll.getPaddingLeft() + scroll.getPaddingRight();
            clp.width = bare ? Math.min(maxW, wanted) : Math.max(Math.min(maxW, px(420)), Math.min(maxW, wanted));
        }
        if (figure != null) {
            figure.measure(View.MeasureSpec.UNSPECIFIED, View.MeasureSpec.UNSPECIFIED);
            clp.width = Math.min(maxW, clp.width + figure.getMeasuredWidth() + px(READER_GAP));
            root.measure(View.MeasureSpec.makeMeasureSpec(screenW, View.MeasureSpec.EXACTLY), View.MeasureSpec.makeMeasureSpec(screenH, View.MeasureSpec.EXACTLY));
            if (scroll.getMeasuredWidth() < READER_EMS * m.getTextSize() || body.getMeasuredHeight() > scroll.getMeasuredHeight()
                    || figure.getMeasuredHeight() > ((View) figure.getParent()).getMeasuredHeight()) figure.setVisibility(View.GONE);
        }
        if (game && buttonRows != null && scrolls) moreRoom(root, card, clp, buttonRows, body, m, maxW, screenW, screenH);
        wordsOnly = rows.isEmpty() && !buttonViews.isEmpty() && !body.hasFocusable();
        if (wordsOnly) scroll.setFocusable(false);
        return root;
    }

    private static final int READER_GAP = 16, READER_EMS = 14, LEAST_LINES = 4;

    private int buttonH() { return px(56); }

    private void moreRoom(View root, LinearLayout card, FrameLayout.LayoutParams clp, View rows, View body, TextView m, int maxW, int screenW, int screenH) {
        Runnable measure = () -> root.measure(View.MeasureSpec.makeMeasureSpec(screenW, View.MeasureSpec.EXACTLY), View.MeasureSpec.makeMeasureSpec(screenH, View.MeasureSpec.EXACTLY));
        measure.run();
        int seen = scroll.getMeasuredHeight(), all = body.getMeasuredHeight();
        if (m == null || seen >= Math.min(all, LEAST_LINES * m.getLineHeight())) return;
        List<TextView> list = new ArrayList<>();
        for (View v : buttonViews) {
            ((ViewGroup) v.getParent()).removeView(v);
            list.add((TextView) v);
        }
        ButtonGrid grid = new ButtonGrid(getContext(), list, 3, buttonH(), px(10));
        int at = card.indexOfChild(rows);
        ViewGroup.LayoutParams lp = rows.getLayoutParams();
        card.removeView(rows);
        card.addView(grid, at, lp);
        clp.width = maxW;
        for (int h = 56; h >= 44; h -= 4) {
            grid.tall(px(h));
            measure.run();
            if (scroll.getMeasuredHeight() >= body.getMeasuredHeight()) break;
        }
    }

    private View gameButtons(int room) {
        Context c = getContext();
        int gap = px(16), h = buttonH();
        int[] natural = new int[buttonViews.size()], fixed = new int[buttonViews.size()];
        boolean some = false;
        for (View v : buttonViews) some |= ((TextView) v).getText().length() > 0 && GameFont.covers(((TextView) v).getText().toString());
        for (View v : buttonViews) {
            GameUi.OutlinedText t = (GameUi.OutlinedText) v;
            if (!some || GameFont.covers(t.getText().toString())) continue;
            int most = room - t.getCompoundPaddingLeft() - t.getCompoundPaddingRight();
            t.setTextSize(android.util.TypedValue.COMPLEX_UNIT_PX, Math.max(t.getTextSize(), GameUi.shrunk(t, h * t.fit * GameUi.PLAIN_SIZE, most)));
        }
        for (int i = 0; i < natural.length; i++) {
            View v = buttonViews.get(i);
            if (buttons.get(i).length > 3) {
                fixed[i] = Math.min(((TextView) v).getMinWidth(), Math.max(1, room));
                natural[i] = fixed[i];
            } else {
                v.measure(View.MeasureSpec.UNSPECIFIED, View.MeasureSpec.makeMeasureSpec(h, View.MeasureSpec.EXACTLY));
                natural[i] = v.getMeasuredWidth();
            }
        }
        int[] grid = DialogLook.buttonGrid(natural, gap, room);
        LinearLayout column = new LinearLayout(c);
        column.setOrientation(LinearLayout.VERTICAL);
        LinearLayout line = null;
        for (int i = 0; i < natural.length; i++) {
            if (i % grid[1] == 0) {
                line = new LinearLayout(c);
                line.setGravity(Gravity.CENTER);
                LinearLayout.LayoutParams llp = new LinearLayout.LayoutParams(-1, -2);
                if (i > 0) llp.topMargin = gap / 2;
                column.addView(line, llp);
            }
            LinearLayout.LayoutParams blp = new LinearLayout.LayoutParams(fixed[i] > 0 ? fixed[i] : grid[0], h);
            if (i % grid[1] > 0) blp.leftMargin = gap;
            line.addView(buttonViews.get(i), blp);
        }
        return column;
    }

    private View toggleRow(Object[] t) {
        Context c = getContext();
        boolean[] on = (boolean[]) t[1];
        LinearLayout r = new LinearLayout(c);
        r.setGravity(Gravity.CENTER_VERTICAL);
        r.setPadding(px(18), px(8), px(14), px(8));
        r.setMinimumHeight(px(54));
        r.setFocusable(true);
        r.setBackground(GameUi.slotStates(c));
        TextView l = new TextView(c);
        l.setText((CharSequence) t[0]);
        l.setTextColor(GameUi.INK);
        l.setTextSize(17);
        r.addView(l, new LinearLayout.LayoutParams(0, -2, 1));
        TextView[] pill = {GameUi.pill(c, on[0])};  // (the one shown: each tap replaces it)
        r.addView(pill[0], new LinearLayout.LayoutParams(px(92), px(38)));
        r.setOnClickListener(v -> {
            sound(MenuSounds.DECIDE);
            on[0] = !on[0];
            ((Toggle) t[2]).set(on[0]);
            toggled();
            r.removeView(pill[0]);
            pill[0] = GameUi.pill(c, on[0]);
            r.addView(pill[0], new LinearLayout.LayoutParams(px(92), px(38)));
        });
        LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(-1, -2);
        lp.topMargin = px(8);
        r.setLayoutParams(lp);
        return r;
    }

    // A and B pressed here: a release whose press came before the dialog (one shown by a press)
    // does nothing
    private final java.util.Set<Integer> downHere = new java.util.HashSet<>();

    @Override
    public boolean onKeyDown(int code, KeyEvent e) {
        if (acts(code, e)) {  // acted on release
            if (e.getRepeatCount() == 0) downHere.add(code);
            return true;
        }
        return super.onKeyDown(code, e) || GameUi.moveFocus(getWindow(), e);
    }

    @Override
    public boolean onKeyUp(int code, KeyEvent e) {
        boolean here = downHere.remove(code);
        if (acts(code, e) && !here) return true;
        if (code == InputMapper.menuBack(e.getDevice())) {  // the Wii U's B: cancel
            if (cancelable) {
                sound(MenuSounds.CANCEL);
                cancel();
            }
            return true;
        }
        if (code == InputMapper.menuSelect(e.getDevice())) {  // the Wii U's A: the selected button or row
            View f = getCurrentFocus();
            if (f != null) f.performClick();
            return true;
        }
        return ab(code) || super.onKeyUp(code, e);
    }

    private static boolean ab(int code) { return code == KeyEvent.KEYCODE_BUTTON_A || code == KeyEvent.KEYCODE_BUTTON_B; }

    private static boolean acts(int code, KeyEvent e) { return ab(code) || KeyEvent.isGamepadButton(code) && code == InputMapper.menuBack(e.getDevice()); }
}
