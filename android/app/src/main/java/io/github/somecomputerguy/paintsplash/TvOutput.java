package io.github.somecomputerguy.paintsplash;

import android.app.Presentation;
import android.content.Context;
import android.graphics.Color;
import android.hardware.display.DisplayManager;
import android.os.Bundle;
import android.os.Handler;
import android.os.Looper;
import android.util.Log;
import android.view.Display;
import android.view.Surface;
import android.view.SurfaceHolder;
import android.view.SurfaceView;
import android.view.WindowInsets;
import android.view.WindowInsetsController;
import android.view.WindowManager;

final class TvOutput implements DisplayManager.DisplayListener {
    private final MainActivity activity;
    private final DisplayManager displays;
    private Window window;

    TvOutput(MainActivity a) {
        activity = a;
        displays = a.getSystemService(DisplayManager.class);
        displays.registerDisplayListener(this, new Handler(Looper.getMainLooper()));
    }

    private int here() { return activity.getDisplay() == null ? Display.DEFAULT_DISPLAY : activity.getDisplay().getDisplayId(); }

    boolean elsewhere() { return here() != Display.DEFAULT_DISPLAY; }

    Display display() { return elsewhere() ? activity.getDisplay() : Displays.tv(activity, here()); }

    boolean showing() { return window != null && window.surface != null; }

    /** its window's content while the picture is there, else null */
    android.widget.FrameLayout frame() { return showing() ? window.findViewById(android.R.id.content) : null; }

    Surface surface() { return window == null ? null : window.surface; }

    int width() { return window.w; }

    int height() { return window.h; }

    void update(boolean playing, boolean menuOpen) {
        Display tv = Displays.tv(activity, here());
        boolean there = Displays.gameThere(tv != null, elsewhere(), activity.tvRole(), playing, menuOpen);
        if (window != null && (!there || window.getDisplay().getDisplayId() != tv.getDisplayId())) close();
        if (window == null && there) open(tv);
    }

    void setKeepScreenOn(boolean on) {
        if (window != null) window.getWindow().setFlags(on ? WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON : 0, WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON);
    }

    void setChoice(float[] box) {
        if (window != null) window.pointer.setChoice(box);
    }

    void setPointer(boolean shown, boolean down, float u, float v) {
        if (window != null) window.pointer.set(shown, down, u, v);
    }

    private void open(Display tv) {
        Window w = new Window(activity, tv);
        window = w;
        w.setOnDismissListener(x -> { if (window == w) { close(); activity.tvGone(); } });
        try {
            w.show();
        } catch (WindowManager.InvalidDisplayException | WindowManager.BadTokenException | SecurityException e) {
            Log.w("paintsplash", "no window on the TV", e);
            window = null;
        }
    }

    private void close() {
        Window w = window;
        window = null;
        activity.tvShown();
        w.dismiss();
    }

    void release() {
        displays.unregisterDisplayListener(this);
        Window w = window;
        if (w == null) return;
        window = null;
        activity.routePictures();
        w.dismiss();
    }

    private void changed() {
        boolean had = window != null;
        activity.tvChanged();
        if (had && window == null && Displays.tv(activity, here()) == null) activity.tvGone();
    }

    @Override
    public void onDisplayAdded(int id) { changed(); }

    @Override
    public void onDisplayRemoved(int id) { changed(); }

    @Override
    public void onDisplayChanged(int id) { changed(); }

    private final class Window extends Presentation implements SurfaceHolder.Callback {
        private Surface surface;
        private int w, h;
        private PointerView pointer;

        Window(Context outer, Display d) { super(outer, d); }

        @Override
        protected void onCreate(Bundle state) {
            super.onCreate(state);
            setCancelable(false);
            WindowManager.LayoutParams lp = getWindow().getAttributes();
            lp.flags |= WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON | WindowManager.LayoutParams.FLAG_NOT_FOCUSABLE;
            lp.preferredDisplayModeId = activity.tvMode(getDisplay());
            getWindow().setAttributes(lp);
            getWindow().getDecorView().setBackgroundColor(Color.BLACK);
            SurfaceView v = new SurfaceView(getContext());
            v.getHolder().addCallback(this);
            android.widget.FrameLayout root = new android.widget.FrameLayout(getContext());
            root.addView(v);
            root.addView(pointer = new PointerView(getContext()));
            setContentView(root);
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
            Display.Mode m = getDisplay().getMode();
            int lines = activity.tvLines(m.getPhysicalHeight());
            if (height > lines) {
                holder.setFixedSize(Math.round((float) width * lines / height / 2) * 2, lines);
                return;
            }
            w = width;
            h = height;
            surface = holder.getSurface();
            Log.i("paintsplash", "TV picture " + width + "x" + height + " on " + m.getPhysicalWidth() + "x" + m.getPhysicalHeight() + " " + m.getRefreshRate() + " Hz");
            activity.tvShown();
        }

        @Override
        public void surfaceDestroyed(SurfaceHolder holder) {
            surface = null;
            if (window == this) activity.tvShown();
        }
    }
}
