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
    private long generation; private Runnable recovery;
    private int failedDisplay = -1, invalidShows;
    private boolean wanted, invalidRetryPending;

    DrcDisplay(MainActivity a, Listener l) {
        activity = a;
        listener = l;
        DEBUG = a.debuggable();
        displays = (DisplayManager) a.getSystemService(Context.DISPLAY_SERVICE);
        displays.registerDisplayListener(this, new Handler(Looper.getMainLooper()));
    }

    /** a second display the GamePad picture can use, or null */
    Display available() {
        int mainId = activity.getDisplay() != null ? activity.getDisplay().getDisplayId() : Display.DEFAULT_DISPLAY;
        return Displays.gamePad(activity, mainId, mainId != Display.DEFAULT_DISPLAY, activity.tvRole());
    }

    boolean active() { return (screen != null && !screen.tv) || remote != null; }

    // the second display shows the game picture instead (a TV by casting or a cable): this device shows the GamePad's
    private boolean tvPicture;

    /** the game picture on the second display (true) or the GamePad picture (false) */
    void setTvPicture(boolean tv) {
        if (tv == tvPicture) return;
        tvPicture = tv;
        if (screen != null) {
            screen.setTv(tv);
            listener.onDrcDisplayChanged(!tv);
        }
        update();
    }

    /** the game picture is on the second display now */
    boolean tvShown() { return screen != null && screen.tv; }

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

    /** the second display's window while the GamePad picture is on it, else null */
    FrameLayout pictureWindow() { return screen != null && !screen.tv ? screen.findViewById(android.R.id.content) : null; }

    private boolean keepOn = true;

    void setKeepScreenOn(boolean on) {
        keepOn = on;
        if (screen != null) screen.getWindow().setFlags(on ? WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON : 0, WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON);
    }

    /** show the GamePad picture there whenever possible (false: keep it in the main window) */
    void setWanted(boolean w) {
        if (w != wanted || (w && invalidShows >= 4)) clearFailure();
        wanted = w;
        update();
    }

    private int menuPlace;

    void setMenuPlace(int place) {
        menuPlace = place;
        menuChanged();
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

    boolean extended() { return DrcExtend.applies(activity.drcShape(), tvPicture, remote != null); }

    void menuChanged() {
        if (screen != null) screen.menuChanged();
        else {
            MenuLineup.release();
            DrcExtend.release();
        }
    }

    private Banner banner;
    private boolean bannerWanted, black, bannerBlack;
    private int bannerFailed = -1;

    void setupArt() { if (banner != null) banner.setupArt(true); }

    MenuLineup.View setupLineup() { return banner == null ? null : banner.lineup; }

    void setBanner(boolean on) {
        bannerWanted = on;
        update();
    }

    void setBlack(boolean on) {
        if (on == black) return;
        black = on;
        update();
    }

    private void updateBanner() {
        Display d = (bannerWanted || black) && screen == null ? available() : null;
        if (banner != null && (d == null || black != bannerBlack || banner.getDisplay().getDisplayId() != d.getDisplayId())) {
            Presentation old = banner;
            banner = null;
            handler.post(() -> leave(old));
        }
        if (banner != null || d == null || d.getDisplayId() == bannerFailed) return;
        bannerBlack = black;
        Banner p = new Banner(activity, d, black);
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

    private void leave(Presentation old) {
        if (screen == null || screen.getDisplay().getDisplayId() != old.getDisplay().getDisplayId()) {
            old.dismiss();
            return;
        }
        screen.getWindow().getDecorView().getViewTreeObserver().registerFrameCommitCallback(() -> handler.post(old::dismiss));
        handler.postDelayed(old::dismiss, 1000);
    }

    void release() {
        wanted = false;
        bannerWanted = black = false;
        clearFailure();
        update();
        displays.unregisterDisplayListener(this);
    }

    private void publishNull(Screen s) {
        if (s.tv) Native.setTvPhysical(0, 0); else if (remote == null) Native.setDrcPhysical(0, 0);
        if (s.tv) Native.tvOutSurfaceChanged(null); else if (remote == null) Native.drcSurfaceChanged(null);
    }

    private void dismissScreen(Screen s) { if (screen == s) screen = null; s.letGo(); ++generation; publishNull(s); s.dismiss(); menuChanged(); }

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
        Display d = wanted && remote == null ? available() : null;
        if (screen != null && (d == null || screen.getDisplay().getDisplayId() != d.getDisplayId())) {
            dismissScreen(screen);
            listener.onDrcDisplayChanged(false);
        }
        if (screen == null && d != null && remote == null) {
            if (failedDisplay == d.getDisplayId() && (invalidRetryPending || invalidShows >= 4)) return;
            if (failedDisplay != d.getDisplayId()) invalidShows = 0;
            final long token = generation;
            try {
                Screen s = new Screen(activity, d, () -> remote != null, tvPicture, token);
                s.setOnDismissListener(x -> {
                    if (screen == s) {
                        screen = null;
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
        private final boolean black;
        private MenuLineup.View lineup;

        Banner(Context outer, Display d, boolean black) {
            super(outer, d);
            this.black = black;
        }

        void setupArt(boolean fade) {
            SetupArt.Look look = SetupArt.look();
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
            if (!black) art.setImageResource(R.drawable.pause_banner);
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
            getWindow().getDecorView().setBackgroundColor(Color.BLACK);
            WindowInsetsController c = getWindow().getInsetsController();
            if (c != null) {
                c.hide(WindowInsets.Type.systemBars());
                c.setSystemBarsBehavior(WindowInsetsController.BEHAVIOR_SHOW_TRANSIENT_BARS_BY_SWIPE);
            }
        }
    }

    /** the presentation: a black window with the picture surface over the whole display */
    private final class Screen extends Presentation implements SurfaceHolder.Callback {
        private int w, h;
        private android.view.Surface surface;
        private final java.util.function.BooleanSupplier remoteActive;
        private final long token;
        private final float[] pic = new float[4], uv = new float[2], menu = new float[4], placed = new float[4], back = new float[4];
        private View menuView;
        private MenuLineup.View lineView;
        private DrcExtend.View extendView;
        private final android.graphics.Paint art = new android.graphics.Paint(android.graphics.Paint.FILTER_BITMAP_FLAG);
        private final android.graphics.Paint clear = new android.graphics.Paint(android.graphics.Paint.ANTI_ALIAS_FLAG),
                label = new android.graphics.Paint(android.graphics.Paint.ANTI_ALIAS_FLAG);
        private boolean menuShown, menuDown;
        private int touchPointer = -1;
        private float lastX, lastY;
        boolean tv;

        Screen(Context outer, Display d, java.util.function.BooleanSupplier remoteActive, boolean tv, long token) {
            super(outer, d);
            this.remoteActive = remoteActive; this.tv = tv; this.token = token;
        }

        @Override
        protected void onCreate(Bundle state) {
            super.onCreate(state);
            // touches only: keys and controllers stay with the game's window (a dialog would also
            // take a controller's B as Back and close itself)
            setCancelable(false);
            getWindow().addFlags((keepOn ? WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON : 0) | WindowManager.LayoutParams.FLAG_NOT_FOCUSABLE);
            SurfaceView v = new SurfaceView(getContext());
            v.setBackgroundColor(Color.TRANSPARENT);
            v.getHolder().addCallback(this);
            v.setOnTouchListener((view, e) -> touch(e));
            FrameLayout root = new FrameLayout(getContext());
            root.addView(v, new FrameLayout.LayoutParams(-1, -1));
            Context inGameLanguage = AppLanguage.context(getContext());
            extendView = new DrcExtend.View(inGameLanguage, this::sendTouch, new DrcExtend.Settings() {
                @Override public void down() { MenuSounds.play(activity, MenuSounds.BUTTON_TOUCH); }

                @Override public void open() {
                    MenuSounds.play(activity, MenuSounds.BUTTON_RELEASE);
                    activity.onMenu();
                }

                @Override public float seen() { return settingsSeen(); }
            });
            mapChanged();
            root.addView(extendView, new FrameLayout.LayoutParams(-1, -1));
            lineView = new MenuLineup.View(getContext());
            root.addView(lineView, new FrameLayout.LayoutParams(-1, -1));
            menuView = new View(inGameLanguage) {
                @Override protected void onDraw(Canvas c) { drawMenu(c); drawPerf(c); }
                @Override protected void onSizeChanged(int w, int h, int ow, int oh) { menuChanged(); }
                @Override public boolean onTouchEvent(MotionEvent e) { return menuTouch(e); }
            };
            root.addView(menuView, new FrameLayout.LayoutParams(-1, -1));
            setContentView(root);
            getWindow().getDecorView().setBackgroundColor(Color.BLACK);
            WindowInsetsController c = getWindow().getInsetsController();
            if (c != null) {
                c.hide(WindowInsets.Type.systemBars());
                c.setSystemBarsBehavior(WindowInsetsController.BEHAVIOR_SHOW_TRANSIENT_BARS_BY_SWIPE);
            }
        }

        @Override
        public void surfaceCreated(SurfaceHolder holder) {}

        @Override
        public void surfaceChanged(SurfaceHolder holder, int format, int width, int height) {
            if (generation != token) return; surface = holder.getSurface(); w = width; h = height;
            if (tv) {  // the game picture: it takes this display's shape (renderer)
                Native.setTvPhysical(width, height);
                Native.tvOutSurfaceChanged(holder.getSurface());
                return;
            }
            if (remoteActive.getAsBoolean()) return;
            Native.setDrcPhysical(width, height);
            Native.drcSurfaceChanged(holder.getSurface());
        }

        @Override
        public void surfaceDestroyed(SurfaceHolder holder) {
            if (generation != token) return; surface = null;
            if (tv) {
                Native.setTvPhysical(0, 0);
                Native.tvOutSurfaceChanged(null);
                return;
            }
            if (!remoteActive.getAsBoolean()) {
                Native.drcSurfaceChanged(null);
                Native.setDrcPhysical(0, 0);
            }
        }

        void setTv(boolean now) {
            if (tv == now) return;
            tv = now;
            menuChanged();
            if (surface != null && now) { Native.drcSurfaceChanged(null); Native.setDrcPhysical(0, 0); Native.setTvPhysical(w, h); Native.tvOutSurfaceChanged(surface); }
            else if (surface != null) { Native.setTvPhysical(0, 0); Native.tvOutSurfaceChanged(null); Native.setDrcPhysical(w, h); Native.drcSurfaceChanged(surface); }
            if (now) letGo();
        }

        void mapChanged() {
            if (extendView != null) extendView.hud(LevelHud.on(activity.prefs) ? new LevelHud(activity, extendView::invalidate) : null);
        }

        void letGo() {
            if (touchPointer != -1) { touchPointer = -1; sendTouch(false, lastX, lastY); }
        }

        void menuChanged() {
            int vw = menuView == null ? 0 : menuView.getWidth(), vh = menuView == null ? 0 : menuView.getHeight();
            boolean on = false, extend = DrcExtend.applies(activity.drcShape(), tv, remoteActive.getAsBoolean());
            if (!tv && !remoteActive.getAsBoolean() && vw > 0 && vh > 0) {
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
        }

        private void extendChanged(boolean extend) {
            if (extendView == null) return;
            if (!extend) {
                extendView.show(null, null, null);
                DrcExtend.release();
                if (!lineWanted()) MenuLineup.release();
                return;
            }
            Runnable show = () -> {
                if (screen != Screen.this) return;
                int vw = menuView.getWidth(), vh = menuView.getHeight();
                if (!DrcExtend.applies(activity.drcShape(), tv, remoteActive.getAsBoolean())) return;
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

        private boolean lineWanted() { return screen == Screen.this && activity.menuOpen() && !tv && !remoteActive.getAsBoolean() && lineView != null; }

        private void lineChanged() {
            if (!lineWanted()) {
                if (lineView != null) {
                    lineView.show(null, null);
                    extendView.behind(false);
                }
                long now = android.os.SystemClock.uptimeMillis();
                if (!lift.moving(now)) lift.go(0, now, 0);
                if (!DrcExtend.applies(activity.drcShape(), tv, remoteActive.getAsBoolean())) MenuLineup.release();
                return;
            }
            MenuArt.prepare(activity, () -> {
                if (lineWanted() && MenuArt.canDraw(MenuArt.get())) MenuLineup.prepare(activity, this::lineShow);
            });
        }

        private void lineShow() {
            if (screen != Screen.this) return;
            MenuArt.Art look = MenuArt.get();
            boolean on = lineWanted() && MenuArt.canDraw(look), in = on && lineView.getVisibility() != View.VISIBLE;
            lineView.show(on ? MenuLineup.get() : null, on ? look.space : null);
            if (lineView.getVisibility() != View.VISIBLE) extendView.behind(false);
            if (in) {
                OptionsMenu.slide(lineView, activity.inFront() ? OptionsMenu.slideSide * menuView.getWidth() : 0, 0, MenuRules.OPEN_FRAMES, () -> {
                    if (lineWanted() && lineView.getVisibility() == View.VISIBLE) extendView.behind(true);
                });
                lift.go(1, android.os.SystemClock.uptimeMillis(), activity.inFront() ? MenuRules.frames(MenuRules.OPEN_FRAMES) : 0);
            }
            if (!on && !lift.moving(android.os.SystemClock.uptimeMillis())) lift.go(0, android.os.SystemClock.uptimeMillis(), 0);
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
            if (line == null || line.isEmpty() || tv || remoteActive.getAsBoolean() || vw == 0 || vh == 0) return null;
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

        private final MenuArt.Pacer menuPacer = new MenuArt.Pacer(() -> { if (menuView != null) menuView.invalidate(); });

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
            if (extendView != null) extendView.settingsHere(extendWanted && up <= 0 && !lineUp, placed, extendWanted);
            extendPill = false;
            if (!menuShown) return;
            if (!extendHere) System.arraycopy(placed, 0, closed, 0, 4);
            boolean moving = up > 0 || lineUp;
            if (!moving && extendHere) {
                System.arraycopy(closed, 0, menu, 0, 4);
                extendPill = true;
                return;
            }
            boolean openLaid = moving && MenuArt.hasButton(look) && lineView != null && lineView.back(DrcMenu.GAME_WIDE, back);
            if (openLaid && extendHere) DrcMenu.resize(back, closed[2] - closed[0], closed[3] - closed[1]);
            if (openLaid) {
                back[0] -= lineView.getTranslationX();
                back[2] -= lineView.getTranslationX();
            }
            float alpha = DrcMenu.lerp(seen.value(now) * (1 - DrcExtend.dark(Native.drcFade()) / (float) DrcExtend.BLACK), 1, up);
            if (seen.moving(now) || (Native.gameState & Native.STATE_FADING) != 0) menuPacer.next();
            if (alpha <= 0) return;
            DrcMenu.between(closed, openLaid ? back : closed, openLaid ? up : 0, menu);
            android.graphics.RectF box = new android.graphics.RectF(menu[0], menu[1], menu[2], menu[3]);
            boolean extend = extendView != null && extendView.covered();
            if (MenuArt.hasButton(look) && (moving || extend)) {
                float t = MenuArt.seconds(now);
                art.setAlpha(Math.round(255 * alpha));
                MenuArt.drawButton(c, box, look, menuDown, menuView.getContext().getString(R.string.menu_button_settings), menuView.getContext().getString(R.string.menu_button_back),
                        openLaid ? up : 0, art, label, MenuArt.idle(t));
                art.setAlpha(255);
                if (moving || extend || seen.moving(now) || MenuArt.idleMoving(t)) menuPacer.next();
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

        private boolean extendPill, extendWanted;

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
            if (tv || generation != token || w == 0 || h == 0) return false;
            DrcShape.pictureRect(activity.drcShape(), Native.drcPictureAspect(), w, h, pic);
            pic[1] -= Native.drcTitleLift() * pic[3];
            int a = e.getActionMasked();
            if (a == MotionEvent.ACTION_DOWN) {
                if (touchPointer != -1) return true;
                if (!DrcShape.toPicture(pic, e.getX(0), e.getY(0), uv)) return false;
                touchPointer = e.getPointerId(0);
                sendTouch(true, uv[0], uv[1]);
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
                DrcShape.toPicture(pic, e.getX(i), e.getY(i), uv);
                sendTouch(true, Math.max(0, Math.min(1, uv[0])), Math.max(0, Math.min(1, uv[1])));
            }
            return true;
        }

        private void sendTouch(boolean down, float tx, float ty) {
            lastX = tx; lastY = ty;
            Native.setDrcTouch(down, tx, ty);
            float pa16 = Native.drcPictureAspect(), kx = pa16 > 16f / 9f ? pa16 / (16f / 9f) : 1f,
                    ky = pa16 > 0.1f && pa16 < 16f / 9f ? (16f / 9f) / pa16 : 1f;
            ControlsView.fingerX = (tx - 0.5f) * kx + 0.5f;
            ControlsView.fingerY = (ty - 0.5f) * ky + 0.5f;
            if (DEBUG) android.util.Log.d("paintsplash", "GamePad display touch " + (down ? "down" : "up") + " " + tx + "," + ty);
        }
    }
}
