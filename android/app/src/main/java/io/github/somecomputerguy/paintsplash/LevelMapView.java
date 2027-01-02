package io.github.somecomputerguy.paintsplash;

import android.graphics.Canvas;
import android.os.SystemClock;
import android.view.MotionEvent;

/** The level map over the game, where one display shows everything. Kept ready while it is not seen. */
final class LevelMapView extends SeeThroughView {
    private static final int PREPARE_MS = 1000;

    private final MainActivity activity;
    private final MenuArt.Pacer pacer = new MenuArt.Pacer(this::invalidate, true);
    private LevelHud hud;
    private float share;
    private long last, prepared;
    private boolean low;

    LevelMapView(MainActivity a) {
        super(a);
        activity = a;
        renew();
    }

    void renew() {
        close();
        hud = new LevelHud(activity, corner(), LevelHud.LEAST, this::invalidate);
    }

    void close() {
        if (hud != null) hud.close();
        hud = null;
    }

    void memory(boolean low) {
        this.low = low;
        if (low && share <= 0) hud.spare();
    }

    private static int corner() { return MainActivity.firstController() != null ? LevelHud.NONE : LevelHud.CLOSE_BUTTON; }

    /** Called a few times a second. */
    void prepare() {
        hud.corner(corner());
        if (share > 0 || Native.levelMapOpen || getWidth() == 0) return;
        boolean ready = hud.ready(getWidth(), getHeight());
        long now = SystemClock.uptimeMillis();
        if (!ready || low || !hud.working() && now - prepared < PREPARE_MS) return;
        prepared = now;
        hud.prepare();
    }

    @Override
    protected void onDraw(Canvas c) {
        if (hud == null) return;
        long now = SystemClock.uptimeMillis();
        float dt = Math.min(0.1f, (now - last) / 1000f);
        last = now;
        hud.ready(getWidth(), getHeight());
        share = hud.step(dt, false);
        if (share > 0) {
            drewAnywhere();
            int layer = share < 1 ? c.saveLayerAlpha(0, 0, getWidth(), getHeight(), Math.round(255 * share)) : c.save();
            hud.draw(c, dt);
            c.restoreToCount(layer);
        } else {
            if (hud.held()) hud.drop();
            drewNothing();
        }
        if (share > 0 || Native.levelMapOpen) pacer.next();
    }

    @Override
    public boolean onTouchEvent(MotionEvent e) {
        if (hud == null) return false;
        int act = e.getActionMasked();
        if (hud.held()) {
            if (act == MotionEvent.ACTION_CANCEL) hud.drop();
            else if (act != MotionEvent.ACTION_UP) hud.fingers(e);
            else {
                int let = hud.up(e.getX(), e.getY());
                if ((let & LevelHud.HIT) != 0) MenuSounds.play(activity, MenuSounds.BUTTON_RELEASE);
                if ((let & LevelHud.CLOSE) != 0) Native.levelMapClose();
            }
            return true;
        }
        if (share <= 0) return false;
        if (act == MotionEvent.ACTION_DOWN && share > 0.5f && Native.levelMapOpen && hud.down(e.getX(), e.getY())) MenuSounds.play(activity, MenuSounds.BUTTON_TOUCH);
        return true;
    }
}
