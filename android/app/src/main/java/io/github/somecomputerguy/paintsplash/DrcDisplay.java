package io.github.somecomputerguy.paintsplash;

import android.app.Presentation;
import android.content.Context;
import android.graphics.Color;
import android.hardware.display.DisplayManager;
import android.os.Bundle;
import android.os.Handler;
import android.os.Looper;
import android.view.Display;
import android.view.MotionEvent;
import android.view.SurfaceHolder;
import android.view.SurfaceView;
import android.widget.FrameLayout;
import android.view.View;
import android.graphics.Canvas;
import android.view.WindowInsets;
import android.view.WindowInsetsController;
import android.view.WindowManager;

/**
 * The GamePad picture on a second display: the lower screen of dual-screen devices (AYN Thor and
 * the like), or any other presentation display. An Android Presentation on that display holds a
 * surface the renderer presents the GamePad image to (runtime/src/vk/vk_device.cpp,
 * present_drc_window); touches there are the GamePad's touch screen. Without a second display, or
 * with the option off, the GamePad picture stays in the main window's layout.
 */
final class DrcDisplay implements DisplayManager.DisplayListener {
    private static boolean DEBUG;  // debuggable build: log touches
    interface Listener {
        /** the GamePad picture moved to the second display (true) or back to the main window */
        void onDrcDisplayChanged(boolean active);
    }

    private final MainActivity activity;
    private final Listener listener;
    private final DisplayManager displays;
    private final Handler handler = new Handler(Looper.getMainLooper());
    private Screen screen;
    private static final int EDGE_MS = 100, HANDED = 1, SHOWN = 2;
    private long generation; private Runnable recovery;
    private int failedDisplay = -1, invalidShows;
    private boolean wanted, invalidRetryPending, asleep;

    DrcDisplay(MainActivity a, Listener l) {
        activity = a;
        listener = l;
        DEBUG = a.debuggable();
        displays = (DisplayManager) a.getSystemService(Context.DISPLAY_SERVICE);
        displays.registerDisplayListener(this, new Handler(Looper.getMainLooper()));
    }

    boolean active() { return screen != null || remote != null; }

    boolean joined() { return remote != null; }

    // a phone as the GamePad (PadHost): the picture goes into its video encoder's surface instead of a display
    private android.view.Surface remote;

    /** the GamePad picture into `s` (another device as the GamePad), null: back to a display or the main window */
    void setRemote(android.view.Surface s) {
        if (s == remote) return;
        if (remote != null) {
            remote = null;
            Native.drcSurfaceChanged(null);
            listener.onDrcDisplayChanged(false);
        }
        if (s != null) {
            if (screen != null) dismissScreen(screen);
            remote = s;
            Native.drcSurfaceChanged(s);
            listener.onDrcDisplayChanged(true);
        }
        update();
    }

    boolean remote() { return remote != null; }

    /** the second display's window while the GamePad picture is on it, else null */
    FrameLayout pictureWindow() { return screen != null ? screen.root : null; }

    private boolean keepOn = true;

    void setKeepScreenOn(boolean on) {
        keepOn = on;
        if (screen != null && screen.window != null) screen.window.getWindow().setFlags(on ? WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON : 0, WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON);
    }

    private Display padDisplay, artDisplay;
    private FrameLayout below;
    private Cover cover;

    private static int id(Display d) { return d == null ? -1 : d.getDisplayId(); }

    void show(Display pad, Display art, FrameLayout under, boolean there) {
        if (cover != null && cover.getParent() != under) dropCover();
        if (under != null && !there && cover == null) under.addView(cover = new Cover(activity), new FrameLayout.LayoutParams(-1, -1));
        boolean w = pad != null || there;
        if (w != wanted || id(pad) != id(padDisplay) || (w && invalidShows >= 4)) clearFailure();
        wanted = w;
        padDisplay = pad;
        below = there ? under : null;
        artDisplay = art;
        update();
        if (!w && screen == null && activity.inFront()) dropArt();
    }

    private int menuPlace;

    void setMenuPlace(int place) {
        menuPlace = place;
        menuChanged();
    }

    void setPointer(boolean shown, boolean down, float u, float v) {
        if (screen != null) screen.setPointer(shown, down, u, v);
    }

    void setChoice(float[] box) {
        if (screen != null) screen.setChoice(box);
    }

    boolean perfHere() { return screen != null && screen.perfPlaced() != null; }

    void perfChanged() { if (screen != null && screen.menuView != null) screen.menuView.invalidate(); }

    void menuClosing() {
        if (screen != null) screen.lineOut();
    }

    void settingsWanted() { if (screen != null) screen.settingsWanted(); }

    void mapChanged() {
        if (screen != null) screen.mapChanged();
    }

    private boolean memoryLow;

    void memory(boolean low) {
        memoryLow = low;
        if (low && screen == null) dropArt();
        if (!low || screen == null) return;
        if (screen.extendView != null) screen.extendView.spare();
        if (!extended() && !screen.lineWanted()) MenuLineup.release();
    }

    boolean extended() { return DrcExtend.applies(activity.drcShape(), false, remote != null); }

    void menuChanged() {
        if (screen != null) screen.menuChanged();
        else if (activity.inFront()) dropArt();
        else MenuLineup.trim();
    }

    private static void dropArt() {
        MenuLineup.release();
        DrcExtend.release();
    }

    private Banner banner;
    private int bannerFailed = -1;

    void setupArt(boolean fade) { if (banner != null) banner.setupArt(fade); }

    MenuLineup.View setupLineup() { return banner == null ? null : banner.lineup; }

    private void updateBanner() {
        Display d = screen == null ? artDisplay : null;
        if (banner != null && (d == null || banner.getDisplay().getDisplayId() != d.getDisplayId())) {
            Presentation old = banner;
            banner = null;
            leaving = old;
            handler.post(() -> leave(old));
        }
        if (banner != null || d == null || d.getDisplayId() == bannerFailed) return;
        Banner p = new Banner(activity, d);
        p.setOnDismissListener(x -> {
            if (banner != p) return;
            banner = null;
            handler.post(this::update);
        });
        try {
            banner = p;
            p.show();
        } catch (WindowManager.InvalidDisplayException | WindowManager.BadTokenException | SecurityException e) {
            banner = null;
            bannerFailed = d.getDisplayId();
        }
    }

    private Presentation leaving;

    private void leave(Presentation old) {
        if (screen == null || screen.displayId() != old.getDisplay().getDisplayId()) {
            left(old);
            return;
        }
        screen.root.getViewTreeObserver().registerFrameCommitCallback(() -> handler.post(() -> left(old)));
        handler.postDelayed(() -> left(old), 1000);
    }

    private void left(Presentation old) {
        old.dismiss();
        if (leaving == old) leaving = null;
    }

    void release() {
        wanted = false;
        padDisplay = artDisplay = null;
        below = null;
        clearFailure();
        update();
        dropCover();
        displays.unregisterDisplayListener(this);
        if (!activity.isChangingConfigurations()) dropArt();
    }

    private void publishNull(Screen s) {
        if (remote != null) return;
        Native.setDrcPhysical(0, 0);
        Native.drcSurfaceChanged(null);
    }

    private void dismissScreen(Screen s) { if (screen == s) screen = null; s.letGo(); ++generation; publishNull(s); s.dismiss(); if (leaving != null) leaving.dismiss(); leaving = null; menuChanged(); }

    private void clearFailure() {
        failedDisplay = -1; invalidShows = 0;
        if (invalidRetryPending) { handler.removeCallbacks(recovery); recovery = null; invalidRetryPending = false; }
    }

    private void scheduleRecovery(long token, long delayMs) {
        handler.removeCallbacks(recovery); recovery = () -> { recovery = null; invalidRetryPending = false; if (wanted && generation == token && screen == null && remote == null) update(); };
        handler.postDelayed(recovery, delayMs);
    }

    private void update() {
        updateBanner();
        Display d = remote == null ? padDisplay : null;
        FrameLayout under = remote == null && d == null ? below : null;
        if (screen != null && (screen.below != under || screen.displayId() != id(d))) {
            dismissScreen(screen);
            listener.onDrcDisplayChanged(false);
        }
        if (screen == null && under != null) {
            if (cover == null) under.addView(cover = new Cover(activity), new FrameLayout.LayoutParams(-1, -1));
            screen = new Screen(activity, null, under, () -> remote != null, generation);
            screen.show();
            listener.onDrcDisplayChanged(true);
        }
        if (screen == null && d != null && remote == null) {
            if (failedDisplay == d.getDisplayId() && (invalidRetryPending || invalidShows >= 4)) return;
            if (failedDisplay != d.getDisplayId()) invalidShows = 0;
            final long token = generation;
            try {
                SecondWindow p = new SecondWindow(activity, d);
                Screen s = new Screen(p.getContext(), p, null, () -> remote != null, token);
                p.setOnDismissListener(x -> {
                    if (screen == s) {
                        screen = null;
                        s.letGo();
                        ++generation;
                        publishNull(s);
                        menuChanged();
                        listener.onDrcDisplayChanged(false);
                        scheduleRecovery(generation, 500);
                    }
                });
                screen = s;
                s.show();
                failedDisplay = -1;
                invalidShows = 0;
                listener.onDrcDisplayChanged(true);
            } catch (WindowManager.InvalidDisplayException | WindowManager.BadTokenException | SecurityException e) {
                if (screen != null) dismissScreen(screen); failedDisplay = d.getDisplayId(); ++invalidShows;
                if (d.isValid() && invalidShows < 4) { scheduleRecovery(generation, invalidShows * 500L); invalidRetryPending = true; }
            }
        }
        boolean off = screen != null && screen.window != null && screen.window.getDisplay().getState() == Display.STATE_OFF;
        if (off != asleep) Native.setOption("drc_asleep", (asleep = off) ? 1 : 0);
    }

    private void displayEvent(int id) {
        if (id == failedDisplay) clearFailure();
        if (id == bannerFailed) bannerFailed = -1;
        update();
        activity.displaysChanged();
    }

    @Override
    public void onDisplayAdded(int id) {
        displayEvent(id);
        activity.menuBackground();
    }

    @Override
    public void onDisplayRemoved(int id) { displayEvent(id); }

    @Override
    public void onDisplayChanged(int id) { displayEvent(id); }

    private static final class Banner extends Presentation {
        private MenuLineup.View lineup;
        private SetupArt.Look look;

        Banner(Context outer, Display d) { super(outer, d); }

        void setupArt(boolean fade) {
            look = SetupArt.look();
            boolean shown = lineup.getVisibility() == View.VISIBLE;
            lineup.show(look == null ? null : look.lineup, look == null ? null : look.space, look == null ? 0 : look.since);
            if (fade && look != null && !shown) SetupArt.fadeIn(lineup, null);
        }

        @Override
        protected void onCreate(Bundle state) {
            super.onCreate(state);
            setCancelable(false);
            getWindow().addFlags(WindowManager.LayoutParams.FLAG_NOT_FOCUSABLE);
            android.widget.ImageView art = new android.widget.ImageView(getContext());
            art.setImageResource(R.drawable.pause_banner);
            art.setScaleType(android.widget.ImageView.ScaleType.MATRIX);
            art.addOnLayoutChangeListener((v, l, t, r, b, ol, ot, or, ob) -> {
                android.graphics.drawable.Drawable img = art.getDrawable();
                if (img == null || img.getIntrinsicWidth() <= 0) return;
                float[] p = BannerFit.keep(r - l, b - t);
                float s = p[0] * BannerFit.IMAGE_W / img.getIntrinsicWidth();
                android.graphics.Matrix m = new android.graphics.Matrix();
                m.setScale(s, s);
                m.postTranslate(p[1], p[2]);
                art.setImageMatrix(m);
            });
            lineup = new MenuLineup.View(getContext());
            FrameLayout root = new FrameLayout(getContext());
            root.addView(art);
            root.addView(lineup);
            setContentView(root);
            setupArt(false);
            SetupArt.awaited(getWindow().getDecorView());
            getWindow().getDecorView().setBackgroundColor(Color.BLACK);
            WindowInsetsController c = getWindow().getInsetsController();
            if (c != null) {
                c.hide(WindowInsets.Type.systemBars());
                c.setSystemBarsBehavior(WindowInsetsController.BEHAVIOR_SHOW_TRANSIENT_BARS_BY_SWIPE);
            }
        }
    }

    private void dropCover() {
        if (cover == null) return;
        ((android.view.ViewGroup) cover.getParent()).removeView(cover);
        cover = null;
    }

    private final class Cover extends View {
        private static final int LOOK_MS = 30, LEAST_MS = 100, PATIENCE_MS = 10000, FADE_MS = 200;
        private long since;
        private boolean lifting;

        Cover(Context c) {
            super(c);
            setBackgroundColor(Color.BLACK);
            setClickable(true);
            MenuArt.prepare(activity, () -> {
                MenuArt.Art art = MenuArt.get();
                if (MenuArt.canDraw(art)) setBackground(new MenuArt.SpaceDrawable(art.space));
            });
            handler.postDelayed(this::look, LOOK_MS);
        }

        private void look() {
            if (cover != this || lifting) return;
            handler.postDelayed(this::look, LOOK_MS);
            if (screen == null || screen.below == null || !Native.gameShown()) return;
            long now = android.os.SystemClock.uptimeMillis();
            if (since == 0) since = now;
            if (now - since < LEAST_MS || now - since < PATIENCE_MS && !screen.settled()) return;
            lifting = true;
            animate().alpha(0).setDuration(FADE_MS).withEndAction(() -> { if (cover == this) dropCover(); });
        }
    }

    private final class SecondWindow extends Presentation {
        private Screen content;

        SecondWindow(Context outer, Display d) { super(outer, d); }

        @Override
        protected void onCreate(Bundle state) {
            super.onCreate(state);
            // touches only: keys and controllers stay with the game's window (a dialog would also
            // take a controller's B as Back and close itself)
            setCancelable(false);
            getWindow().addFlags((keepOn ? WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON : 0) | WindowManager.LayoutParams.FLAG_NOT_FOCUSABLE);
            setContentView(content.root);
            getWindow().getDecorView().setBackgroundColor(Color.BLACK);
            WindowInsetsController c = getWindow().getInsetsController();
            if (c != null) {
                c.hide(WindowInsets.Type.systemBars());
                c.setSystemBarsBehavior(WindowInsetsController.BEHAVIOR_SHOW_TRANSIENT_BARS_BY_SWIPE);
            }
        }
    }

    /** the presentation: a black window with the picture surface over the whole display */
    private final class Screen implements SurfaceHolder.Callback {
        private final Context context;
        private final SecondWindow window;
        private final FrameLayout below, root;
        private int w, h, backing = -1;
        private android.view.Surface surface;
        private final java.util.function.BooleanSupplier remoteActive;
        private final long token;
        private final float[] pic = new float[4], uv = new float[2], menu = new float[4], placed = new float[4], back = new float[4];
        private View menuView;
        private MenuLineup.View lineView;
        private DrcExtend.View extendView;
        private DrcLatch latch;
        private final android.graphics.Paint art = new android.graphics.Paint(android.graphics.Paint.FILTER_BITMAP_FLAG);
        private final android.graphics.Paint clear = new android.graphics.Paint(android.graphics.Paint.ANTI_ALIAS_FLAG),
                label = new android.graphics.Paint(android.graphics.Paint.ANTI_ALIAS_FLAG);
        private boolean menuShown, menuDown;
        private int touchPointer = -1;
        private float touchDown;
        private float lastX, lastY;

        Screen(Context context, SecondWindow window, FrameLayout below, java.util.function.BooleanSupplier remoteActive, long token) {
            this.context = context;
            this.window = window;
            this.below = below;
            this.remoteActive = remoteActive; this.token = token;
            root = new FrameLayout(context);
            if (window != null) window.content = this;
        }

        private Context getContext() { return context; }

        boolean settled() { return Native.drcReady() >= 0 && (!extendWanted || extendView.settled()); }

        int displayId() { return window == null ? -1 : id(window.getDisplay()); }

        void show() {
            fill();
            if (window != null) window.show();
            else below.addView(root, 0, new FrameLayout.LayoutParams(-1, -1));
        }

        void dismiss() {
            if (window != null) window.dismiss();
            else below.removeView(root);
        }

        private void fill() {
            SurfaceView v = new SurfaceView(getContext());
            v.setBackgroundColor(Color.TRANSPARENT);
            v.getHolder().addCallback(this);
            v.setOnTouchListener((view, e) -> touch(e));
            latch = new DrcLatch(then -> DrcLatch.next(v, then));
            root.addView(v, new FrameLayout.LayoutParams(-1, -1));
            Context inGameLanguage = AppLanguage.context(getContext());
            extendView = new DrcExtend.View(inGameLanguage, this::sendTouch, new DrcExtend.Settings() {
                @Override public void down() { MenuSounds.play(activity, MenuSounds.BUTTON_TOUCH); }

                @Override public void open() {
                    MenuSounds.play(activity, MenuSounds.BUTTON_RELEASE);
                    activity.onMenu();
                }

                @Override public float seen() { return settingsSeen(); }

                @Override public void covered(int rgb) {
                    if (rgb != backing) Native.setDrcBack(backing = rgb);
                }

                @Override public int passed() { return Native.drcCovered(); }

                @Override public boolean drawn() {
                    int state = Native.drcReady();
                    return state >= 0 && (latch.done(state == HANDED) || state == SHOWN);
                }
            });
            mapChanged();
            root.addView(extendView, new FrameLayout.LayoutParams(-1, -1));
            root.addView(pointerView = new PointerView(getContext()), new FrameLayout.LayoutParams(-1, -1));
            pointerView.setPlace(at -> DrcShape.pictureRect(activity.drcShape(), Native.drcPictureAspect(), pointerView.getWidth(), pointerView.getHeight(), at));
            lineView = new MenuLineup.View(getContext());
            root.addView(lineView, new FrameLayout.LayoutParams(-1, -1));
            menuView = new View(inGameLanguage) {
                @Override protected void onDraw(Canvas c) { drawMenu(c); drawPerf(c); }
                @Override protected void onSizeChanged(int w, int h, int ow, int oh) { menuChanged(); }
                @Override public boolean onTouchEvent(MotionEvent e) { return menuTouch(e); }
            };
            root.addView(menuView, new FrameLayout.LayoutParams(-1, -1));
            if (leaving instanceof Banner b && b.getDisplay().getDisplayId() == displayId() && b.look != null && extended()) {
                MenuLineup.View before = new MenuLineup.View(getContext());
                before.show(b.look.lineup, b.look.space, b.look.since);
                root.addView(before, new FrameLayout.LayoutParams(-1, -1));
                extendView.whenThere(() -> root.removeView(before));
            }
        }

        @Override
        public void surfaceCreated(SurfaceHolder holder) {}

        @Override
        public void surfaceChanged(SurfaceHolder holder, int format, int width, int height) {
            if (generation != token) return; surface = holder.getSurface();
            if (w > 0 && (w != width || h != height) && !remoteActive.getAsBoolean()) {
                latch.reset();
                extendView.turned(extendView.wantsEdge() ? edge(surface) : null, w, h);
            }
            w = width; h = height;
            if (remoteActive.getAsBoolean()) return;
            Native.setDrcPhysical(width, height);
            Native.drcSurfaceChanged(holder.getSurface());
        }

        private android.graphics.Bitmap edge(android.view.Surface from) {
            android.graphics.Bitmap out = android.graphics.Bitmap.createBitmap(1, 128, android.graphics.Bitmap.Config.ARGB_8888);
            android.os.HandlerThread wait = new android.os.HandlerThread("picture edge");
            java.util.concurrent.CountDownLatch done = new java.util.concurrent.CountDownLatch(1);
            boolean[] good = new boolean[1];
            wait.start();
            try {
                android.view.PixelCopy.request(from, new android.graphics.Rect(0, Math.round(h * (1 - DrcExtend.EDGE)), 4, h), out, r -> {
                    good[0] = r == android.view.PixelCopy.SUCCESS;
                    done.countDown();
                }, new Handler(wait.getLooper()));
                return done.await(EDGE_MS, java.util.concurrent.TimeUnit.MILLISECONDS) && good[0] ? out : null;
            } catch (IllegalArgumentException | InterruptedException e) {
                return null;
            } finally {
                wait.quit();
            }
        }

        @Override
        public void surfaceDestroyed(SurfaceHolder holder) {
            if (generation != token) return; surface = null;
            if (!remoteActive.getAsBoolean()) {
                Native.drcSurfaceChanged(null);
                Native.setDrcPhysical(0, 0);
            }
        }

        void mapChanged() {
            if (extendView != null) extendView.hud(LevelHud.on(activity.prefs) ? new LevelHud(activity, extendView::mapChanged) : null);
        }

        private PointerView pointerView;

        void setPointer(boolean shown, boolean down, float u, float v) {
            if (pointerView != null) pointerView.set(shown, down, u, v);
        }

        void setChoice(float[] box) {
            if (pointerView != null) pointerView.setChoice(box);
        }

        void letGo() {
            if (touchPointer != -1) { touchPointer = -1; sendTouch(false, lastX, lastY); }
        }

        void menuChanged() {
            if (pointerView != null) pointerView.settle();
            int vw = menuView == null ? 0 : menuView.getWidth(), vh = menuView == null ? 0 : menuView.getHeight();
            boolean on = false, extend = DrcExtend.applies(activity.drcShape(), false, remoteActive.getAsBoolean());
            if (!remoteActive.getAsBoolean() && vw > 0 && vh > 0) {
                float d = getContext().getResources().getDisplayMetrics().density;
                DrcShape.pictureRect(activity.drcShape(), Native.drcPictureAspect(), vw, vh, pic);
                float size = Math.max(Math.min(vw, vh) * 0.6f / 7f, 40 * d) * (extend ? DrcMenu.GAME_SIZE : 1);
                on = DrcMenu.place(extend ? DrcExtend.MENU_PLACE : menuPlace, vw, vh, pic, size, 28 * d, extend ? DrcMenu.GAME_WIDE : DrcMenu.WIDE, placed);
                if (extend) {
                    DrcExtend.topPill(vw, vh, placed);
                    on = true;
                }
                System.arraycopy(placed, 0, menu, 0, 4);
            }
            menuShown = on;
            settingsWanted();
            if (!on) menuDown = false;
            extendWanted = on && extend;
            if (on) {
                MenuArt.prepare(activity, menuView::invalidate);
                GameFont.prepare(activity, menuView::invalidate);
            }
            if (menuView != null) menuView.invalidate();
            lineChanged();
            extendChanged(extend);
            if (extendWanted) extendView.await(lineWanted() && lineView.getVisibility() != View.VISIBLE);
        }

        private void extendChanged(boolean extend) {
            if (extendView == null) return;
            if (!extend) {
                extendView.show(null, null, null);
                DrcExtend.release();
                if (!lineWanted()) lineKept();
                return;
            }
            Runnable show = () -> {
                if (screen != Screen.this) return;
                int vw = menuView.getWidth(), vh = menuView.getHeight();
                if (!DrcExtend.applies(activity.drcShape(), false, remoteActive.getAsBoolean())) return;
                float[] fit = new float[4];
                DrcShape.pictureRect(DrcShape.FIT, Native.drcPictureAspect(), vw, vh, fit);
                extendView.show(DrcExtend.get(), MenuArt.get(), fit);
                menuView.invalidate();
            };
            MenuArt.prepare(activity, () -> {
                if (screen != Screen.this) return;
                GameFont.prepare(activity, () -> {
                    if (screen != Screen.this) return;
                    DrcExtend.prepare(activity, () -> {
                        if (screen != Screen.this) return;
                        show.run();
                        if (MenuArt.canDraw(MenuArt.get())) MenuLineup.prepare(activity, () -> {});
                    });
                });
            });
        }

        private boolean openBefore = activity.menuOpen();

        private boolean lineWanted() { return window != null && screen == Screen.this && activity.menuOpen() && !remoteActive.getAsBoolean() && lineView != null; }

        private void lineChanged() {
            if (!lineWanted()) {
                openBefore = false;
                if (lineView != null) {
                    lineView.show(null, null);
                    extendView.behind(false);
                }
                lift.drop(android.os.SystemClock.uptimeMillis());
                return;
            }
            MenuArt.prepare(activity, () -> {
                if (lineWanted() && MenuArt.canDraw(MenuArt.get())) MenuLineup.prepare(activity, this::lineShow);
            });
        }

        private void lineKept() {
            if (memoryLow || !menuShown) MenuLineup.release();
            else if (MenuLineup.get() != null) MenuLineup.trim();
            else MenuArt.prepare(activity, () -> {
                if (screen != Screen.this || !MenuArt.canDraw(MenuArt.get())) return;
                MenuLineup.prepare(activity, () -> {
                    if (screen == Screen.this && !lineWanted() && !extended()) MenuLineup.trim();
                });
            });
        }

        private void lineShow() {
            if (screen != Screen.this) return;
            MenuArt.Art look = MenuArt.get();
            boolean on = lineWanted() && MenuArt.canDraw(look), in = on && lineView.getVisibility() != View.VISIBLE;
            lineView.show(on ? MenuLineup.get() : null, on ? look.space : null);
            if (extendWanted) extendView.await(false);
            if (lineView.getVisibility() != View.VISIBLE) extendView.behind(false);
            if (in) {
                boolean slide = activity.inFront() && !openBefore;
                openBefore = false;
                OptionsMenu.slide(lineView, slide ? OptionsMenu.slideSide * menuView.getWidth() : 0, 0, MenuRules.OPEN_FRAMES, () -> {
                    if (lineWanted() && lineView.getVisibility() == View.VISIBLE) extendView.behind(true);
                });
                lift.go(1, android.os.SystemClock.uptimeMillis(), slide ? MenuRules.frames(MenuRules.OPEN_FRAMES) : 0);
            }
            if (!on) lift.drop(android.os.SystemClock.uptimeMillis());
            menuView.invalidate();
        }

        void lineOut() {
            if (lineView == null || lineView.getVisibility() != View.VISIBLE) return;
            extendView.behind(false);
            OptionsMenu.slide(lineView, lineView.getTranslationX(), OptionsMenu.slideSide * menuView.getWidth(), MenuRules.CLOSE_FRAMES, null);
            lift.go(0, android.os.SystemClock.uptimeMillis(), MenuRules.frames(MenuRules.CLOSE_FRAMES));
            menuView.invalidate();
        }

        private final android.graphics.Paint perfText = ControlsView.perfPaint(), perfBg = new android.graphics.Paint(android.graphics.Paint.ANTI_ALIAS_FLAG);
        private final float[] perfPic = new float[4], perfGeo = new float[10], perfBlockGeo = new float[10];
        private String perfBlockLine, perfBlockItems;
        private java.util.List<String> perfBlockRows;
        private final float[] perfBlockBox = new float[5];

        java.util.List<String> perfPlaced() {
            ControlsView cv = activity.controlsView();
            String line = cv == null || !activity.perfBottom() ? null : cv.perfLine();
            int vw = menuView == null ? 0 : menuView.getWidth(), vh = menuView == null ? 0 : menuView.getHeight();
            if (line == null || line.isEmpty() || remoteActive.getAsBoolean() || vw == 0 || vh == 0) return null;
            DrcShape.pictureRect(activity.drcShape(), Native.drcPictureAspect(), vw, vh, perfPic);
            return perfBlock(line, vw, vh);
        }

        private java.util.List<String> perfBlock(String line, int vw, int vh) {
            float[] g = perfGeo;
            g[0] = vw; g[1] = vh;
            System.arraycopy(perfPic, 0, g, 2, 4);
            for (int i = 0; i < 4; i++) g[6 + i] = menuShown ? menu[i] : -1;
            boolean geo = java.util.Arrays.equals(g, perfBlockGeo);
            if (!line.equals(perfBlockLine) || !geo) {
                String items = line.replaceAll("[0-9]", "");
                java.util.List<String> kept = null;
                if (geo && perfBlockRows != null && items.equals(perfBlockItems)) {
                    perfText.setTextSize(perfBlockBox[4]);
                    kept = PerfLine.keep(line, perfBlockRows, perfText::measureText, vw, menuShown ? menu : null, perfBlockBox);
                }
                if (kept == null) {
                    float size = PerfLine.textSize(vw, vh);
                    perfText.setTextSize(size);
                    kept = PerfLine.block(line, perfText::measureText, size, vw, vh, perfPic, menuShown ? menu : null, perfBlockBox);
                }
                perfBlockRows = kept;
                perfBlockLine = line;
                perfBlockItems = items;
                System.arraycopy(g, 0, perfBlockGeo, 0, g.length);
            }
            return perfBlockRows;
        }

        private void drawPerf(Canvas c) {
            java.util.List<String> rows = perfPlaced();
            if (rows != null) ControlsView.drawPerfRows(c, rows, perfBlockBox, perfBlockBox[4], perfText, perfBg);
        }

        private final MenuArt.Pacer menuPacer = new MenuArt.Pacer(() -> { if (menuView != null) menuView.invalidate(); }, true);

        private final DrcMenu.Lift lift = new DrcMenu.Lift();
        private final DrcMenu.Lift seen = new DrcMenu.Lift();
        private boolean useful;
        private final float[] closed = new float[4];

        void settingsWanted() {
            boolean on = (Native.gameState & Native.STATE_SETTINGS) != 0;
            if (menuView != null) menuView.invalidate();
            if (on == useful) return;
            useful = on;
            if (!on) menuDown = false;
            seen.go(on ? 1 : 0, android.os.SystemClock.uptimeMillis(), on ? DrcMenu.IN_MS : DrcMenu.OUT_MS);
        }

        private float settingsSeen() { return seen.value(android.os.SystemClock.uptimeMillis()); }

        private boolean menuUsable() { return useful || lift.value(android.os.SystemClock.uptimeMillis()) > 0; }

        private void drawMenu(Canvas c) {
            MenuArt.Art look = MenuArt.get();
            long now = android.os.SystemClock.uptimeMillis();
            float up = lift.value(now);
            boolean lineUp = lineView != null && lineView.getVisibility() == View.VISIBLE;
            if (lineView != null) lineView.backShown(menuShown && MenuArt.hasButton(look));
            boolean extendHere = extendWanted && extendView != null && extendView.pill(closed);
            boolean moving = up > 0 || lineUp, onPage = extendWanted && !moving, handed = onPage && !buttonOnPage;
            buttonOnPage = extendWanted;
            if (extendView != null) extendView.settingsHere(onPage, extendWanted && moving, placed, extendWanted);
            extendPill = false;
            if (!menuShown) return;
            if (extendWanted && extendView.waits()) {
                menuPacer.next();
                return;
            }
            if (!extendHere) System.arraycopy(placed, 0, closed, 0, 4);
            if (!moving && extendHere && !handed) {
                System.arraycopy(closed, 0, menu, 0, 4);
                extendPill = true;
                return;
            }
            boolean openLaid = moving && MenuArt.hasButton(look) && lineView != null && lineView.back(DrcMenu.GAME_WIDE, back);
            if (openLaid && extendHere) DrcMenu.resize(back, closed[2] - closed[0], closed[3] - closed[1]);
            if (moving && extendHere) {
                if (!openLaid) {
                    java.util.Arrays.fill(menu, 0);
                    menuPacer.next();
                    return;
                }
                up = 1;
            } else if (openLaid) {
                back[0] -= lineView.getTranslationX();
                back[2] -= lineView.getTranslationX();
            }
            float alpha = DrcMenu.lerp(seen.value(now) * (1 - DrcExtend.dark(Native.drcFade()) / (float) DrcExtend.BLACK), 1, up);
            if (seen.moving(now) || (Native.gameState & Native.STATE_FADING) != 0) menuPacer.next();
            if (alpha <= 0) return;
            DrcMenu.between(closed, openLaid ? back : closed, openLaid ? up : 0, menu);
            android.graphics.RectF box = new android.graphics.RectF(menu[0], menu[1], menu[2], menu[3]);
            boolean extend = extendView != null && extendView.covered();
            if (MenuArt.hasButton(look) && (moving || extend || handed)) {
                float t = MenuArt.seconds(now);
                art.setAlpha(Math.round(255 * alpha));
                MenuArt.drawButton(c, box, look, menuDown, menuView.getContext().getString(R.string.menu_button_settings), menuView.getContext().getString(R.string.menu_button_back),
                        openLaid ? up : 0, art, label, MenuArt.idle(t));
                art.setAlpha(255);
                if (moving || extend || handed || seen.moving(now) || MenuArt.idleMoving(t)) menuPacer.next();
                else menuView.postInvalidateDelayed(MenuArt.idleWait(t));
                return;
            }
            if (extend) menuPacer.next();
            art.setAlpha(255);
            float r = Math.min(box.width(), box.height()) / 2;
            clear.setColor(menuDown ? 0xA0303030 : 0x73303030);
            clear.setAlpha(Math.round(clear.getAlpha() * alpha));
            c.drawCircle(box.centerX(), box.centerY(), r, clear);
            art.setAlpha(Math.round(153 * alpha));
            GameUi.drawFit(c, GameUi.bitmap(getContext(), R.drawable.ctl_menu_overlay), box.centerX(), box.centerY(), 2 * r, art);
            art.setAlpha(255);
        }

        private boolean extendPill, extendWanted, buttonOnPage;

        private boolean menuTouch(MotionEvent e) {
            if (!menuShown || extendPill) return false;
            boolean in = menuUsable() && e.getX() >= menu[0] && e.getX() <= menu[2] && e.getY() >= menu[1] && e.getY() <= menu[3];
            int a = e.getActionMasked();
            if (a == MotionEvent.ACTION_DOWN) {
                if (!in) return false;
                menuDown = true;
                MenuSounds.play(activity, MenuSounds.BUTTON_TOUCH);
            } else if (a == MotionEvent.ACTION_MOVE) {
                if (menuDown == in) return true;
                menuDown = in;
            } else if (a == MotionEvent.ACTION_UP || a == MotionEvent.ACTION_CANCEL) {
                boolean open = menuDown && in && a == MotionEvent.ACTION_UP;
                menuDown = false;
                if (open) {
                    MenuSounds.play(activity, MenuSounds.BUTTON_RELEASE);
                    activity.onMenu();
                }
            } else return true;
            menuView.invalidate();
            return true;
        }

        private boolean touch(MotionEvent e) {
            if (generation != token || w == 0 || h == 0) return false;
            DrcShape.pictureRect(activity.drcShape(), Native.drcPictureAspect(), w, h, pic);
            pic[1] -= Native.drcTitleLift() * pic[3];
            int a = e.getActionMasked();
            if (a == MotionEvent.ACTION_DOWN) {
                if (touchPointer != -1) return true;
                float down = DrcShape.touch(pic, Native.drcTitleIcon(), e.getX(0), e.getY(0), uv);
                if (down < 0 && !activity.cutOnTop()) return false;
                touchDown = Math.max(0, down);
                touchPointer = e.getPointerId(0);
                sendTouch(true, Math.max(0, Math.min(1, uv[0])), Math.max(0, Math.min(1, uv[1])));
                return true;
            }
            if (touchPointer == -1) return false;
            int i = e.findPointerIndex(touchPointer);
            boolean up = a == MotionEvent.ACTION_CANCEL || a == MotionEvent.ACTION_UP
                    || (a == MotionEvent.ACTION_POINTER_UP && e.getPointerId(e.getActionIndex()) == touchPointer)
                    || i < 0;
            if (up) {
                touchPointer = -1;
                sendTouch(false, lastX, lastY);
                return true;
            }
            if (a == MotionEvent.ACTION_MOVE) {
                DrcShape.toPicture(pic, e.getX(i), e.getY(i) + touchDown, uv);
                sendTouch(true, Math.max(0, Math.min(1, uv[0])), Math.max(0, Math.min(1, uv[1])));
            }
            return true;
        }

        private void sendTouch(boolean down, float tx, float ty) {
            lastX = tx; lastY = ty;
            Native.setDrcTouch(down, tx, ty);
            activity.touchBelow(down, tx, ty);
            float pa16 = Native.drcPictureAspect(), kx = pa16 > 16f / 9f ? pa16 / (16f / 9f) : 1f,
                    ky = pa16 > 0.1f && pa16 < 16f / 9f ? (16f / 9f) / pa16 : 1f;
            ControlsView.fingerX = (tx - 0.5f) * kx + 0.5f;
            ControlsView.fingerY = (ty - 0.5f) * ky + 0.5f;
            if (DEBUG) android.util.Log.d("paintsplash", "GamePad display touch " + (down ? "down" : "up") + " " + tx + "," + ty);
        }
    }
}
