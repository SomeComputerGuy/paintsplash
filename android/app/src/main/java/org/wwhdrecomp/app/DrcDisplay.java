package org.wwhdrecomp.app;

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
import android.graphics.RectF;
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
    private boolean fill;    // the GamePad picture takes the display's shape (else 16:9 with bars)

    DrcDisplay(MainActivity a, Listener l) {
        activity = a;
        listener = l;
        DEBUG = a.debuggable();
        displays = (DisplayManager) a.getSystemService(Context.DISPLAY_SERVICE);
        displays.registerDisplayListener(this, new Handler(Looper.getMainLooper()));
    }

    /** a second display the GamePad picture can use, or null */
    Display available() {
        Display[] d = displays.getDisplays(DisplayManager.DISPLAY_CATEGORY_PRESENTATION);
        Display pick = null;
        int mainId = activity.getDisplay() != null ? activity.getDisplay().getDisplayId() : Display.DEFAULT_DISPLAY;
        for (Display x : d) { if (x.getDisplayId() == mainId || !x.isValid()) continue; if (pick == null || x.getDisplayId() < pick.getDisplayId()) pick = x; }
        return pick;
    }

    boolean active() { return (screen != null && !screen.tv) || remote != null; }

    /** the GamePad picture goes to a GamePad device (PadHost), not to a display of this device */
    boolean remoteOnly() { return remote != null; }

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
    private float remoteAspect;  // the video's shape

    /** the GamePad picture into `s` (another device as the GamePad), null: back to a display or the main window */
    void setRemote(android.view.Surface s, float aspect) {
        remoteAspect = aspect;
        if (s == remote) return;
        if (remote != null) {
            remote = null;
            Native.drcSurfaceChanged(null);
            applyAspect();
            listener.onDrcDisplayChanged(false);
        }
        if (s != null) {
            if (screen != null) dismissScreen(screen);
            remote = s;
            Native.drcSurfaceChanged(s);
            applyAspect();
            listener.onDrcDisplayChanged(true);
        }
        update();
    }

    /** show the GamePad picture there whenever possible (false: keep it in the main window) */
    void setWanted(boolean w) {
        if (w != wanted || (w && invalidShows >= 4)) clearFailure();
        wanted = w;
        update();
    }

    /** the GamePad picture in the display's shape (the game draws it so), or 16:9 with bars */
    void setFill(boolean f) { fill = f; applyAspect(); }

    private void applyAspect() {
        Screen s = screen;
        if (s != null && s.tv) return;  // (the game picture there: the GamePad picture's shape is the main window's)
        Native.setDrcAspect(remote != null ? (fill ? remoteAspect : 0) : (fill && s != null && s.w > 0 && s.h > 0 ? s.w / (float) s.h : 0));
    }

    void release() {
        wanted = false;
        clearFailure();
        update();
        displays.unregisterDisplayListener(this);
    }

    private void publishNull(Screen s) {
        if (s.tv) Native.setTvPhysical(0, 0); else if (remote == null) Native.setDrcPhysical(0, 0);
        if (s.tv) Native.tvOutSurfaceChanged(null); else if (remote == null) Native.drcSurfaceChanged(null);
    }

    private void dismissScreen(Screen s) { if (screen == s) screen = null; ++generation; publishNull(s); s.dismiss(); }

    private void clearFailure() {
        failedDisplay = -1; invalidShows = 0;
        if (invalidRetryPending) { handler.removeCallbacks(recovery); recovery = null; invalidRetryPending = false; }
    }

    private void scheduleRecovery(long token, long delayMs) {
        handler.removeCallbacks(recovery); recovery = () -> { recovery = null; invalidRetryPending = false; if (wanted && generation == token && screen == null && remote == null) update(); };
        handler.postDelayed(recovery, delayMs);
    }

    private void update() {
        Display d = wanted && remote == null ? available() : null;
        if (screen != null && (d == null || screen.getDisplay().getDisplayId() != d.getDisplayId())) {
            dismissScreen(screen);
            applyAspect();
            listener.onDrcDisplayChanged(false);
        }
        if (screen == null && d != null && remote == null) {
            if (failedDisplay == d.getDisplayId() && (invalidRetryPending || invalidShows >= 4)) return;
            if (failedDisplay != d.getDisplayId()) invalidShows = 0;
            final long token = generation;
            try {
                Screen s = new Screen(activity, d, this::applyAspect, () -> remote != null, tvPicture, token);
                s.setOnDismissListener(x -> {
                    if (screen == s) {
                        screen = null;
                        ++generation;
                        publishNull(s);
                        applyAspect();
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
        update();
    }

    @Override
    public void onDisplayAdded(int id) { displayEvent(id); }

    @Override
    public void onDisplayRemoved(int id) { displayEvent(id); }

    @Override
    public void onDisplayChanged(int id) { displayEvent(id); }

    /** the presentation: a black window with the picture surface over the whole display */
    private final class Screen extends Presentation implements SurfaceHolder.Callback {
        private int w, h;
        private android.view.Surface surface;
        private final Runnable sizeChanged;
        private final java.util.function.BooleanSupplier remoteActive;
        private final long token;
        private final RectF pic = new RectF();
        private int touchPointer = -1;
        private float lastX, lastY;
        boolean tv;

        Screen(Context outer, Display d, Runnable sizeChanged, java.util.function.BooleanSupplier remoteActive, boolean tv, long token) {
            super(outer, d);
            this.sizeChanged = sizeChanged; this.remoteActive = remoteActive; this.tv = tv; this.token = token;
        }

        @Override
        protected void onCreate(Bundle state) {
            super.onCreate(state);
            // touches only: keys and controllers stay with the game's window (a dialog would also
            // take a controller's B as Back and close itself)
            setCancelable(false);
            getWindow().addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON | WindowManager.LayoutParams.FLAG_NOT_FOCUSABLE);
            SurfaceView v = new SurfaceView(getContext());
            v.setBackgroundColor(Color.TRANSPARENT);
            v.getHolder().addCallback(this);
            v.setOnTouchListener((view, e) -> touch(e));
            // over the picture: the progress marks on the game's sea chart (ChartMarks)
            marks = new View(getContext()) {
                private final RectF pic = new RectF();
                @Override
                protected void onDraw(Canvas c) { if (!tv && pictureRect(pic)) ChartMarks.I.draw(c, pic, getContext(), this); }
            };
            marks.setWillNotDraw(false); if (!tv) ChartMarks.I.attach(marks);
            FrameLayout root = new FrameLayout(getContext());
            root.addView(v, new FrameLayout.LayoutParams(-1, -1));
            root.addView(marks, new FrameLayout.LayoutParams(-1, -1));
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
            sizeChanged.run();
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

        private View marks;

        @Override
        protected void onStop() {
            if (marks != null) ChartMarks.I.detach(marks);
            super.onStop();
        }

        void setTv(boolean now) {
            if (tv == now) return;
            tv = now;
            if (surface != null && now) { Native.drcSurfaceChanged(null); Native.setDrcPhysical(0, 0); Native.setTvPhysical(w, h); Native.tvOutSurfaceChanged(surface); }
            else if (surface != null) { Native.setTvPhysical(0, 0); Native.tvOutSurfaceChanged(null); Native.setDrcPhysical(w, h); Native.drcSurfaceChanged(surface); sizeChanged.run(); }
            if (now && touchPointer != -1) { touchPointer = -1; sendTouch(false, lastX, lastY); }
            if (marks != null) { if (now) ChartMarks.I.detach(marks); else ChartMarks.I.attach(marks); }
        }

        /** where the picture lies on the display (as touch fits it), false before the surface has a size */
        private boolean pictureRect(RectF out) {
            if (w == 0 || h == 0) return false;
            float pa = Native.drcPictureAspect();
            if (!(pa > 0.1f)) pa = 16f / 9f;
            float pw = w, ph = h;
            if (pw / ph > pa) pw = ph * pa;
            else ph = pw / pa;
            out.set((w - pw) / 2, (h - ph) / 2, (w + pw) / 2, (h + ph) / 2);
            return true;
        }

        // the GamePad picture fills the display in its own shape (16:9, or the display's when the
        // game draws it so), bars where the shapes differ
        private boolean touch(MotionEvent e) {
            if (tv || generation != token || w == 0 || h == 0) return false;
            if (!pictureRect(pic)) return false;
            float pw = pic.width(), ph = pic.height(), px = pic.left, py = pic.top;
            int a = e.getActionMasked();
            if (a == MotionEvent.ACTION_DOWN) {
                if (touchPointer != -1) return true;
                float fx = (e.getX(0) - px) / pw, fy = (e.getY(0) - py) / ph;
                if (fx < 0 || fx > 1 || fy < 0 || fy > 1) return false;
                touchPointer = e.getPointerId(0);
                sendTouch(true, fx, fy);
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
                float fx = Math.max(0, Math.min(1, (e.getX(i) - px) / pw));
                float fy = Math.max(0, Math.min(1, (e.getY(i) - py) / ph));
                sendTouch(true, fx, fy);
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
            if (DEBUG) android.util.Log.d("wwhd", "GamePad display touch " + (down ? "down" : "up") + " " + tx + "," + ty);
        }
    }
}
