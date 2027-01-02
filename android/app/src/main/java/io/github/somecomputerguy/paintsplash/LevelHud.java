package io.github.somecomputerguy.paintsplash;

import android.content.SharedPreferences;
import android.graphics.Bitmap;
import android.graphics.Canvas;
import android.graphics.Paint;
import android.graphics.Rect;
import android.graphics.RectF;
import android.os.Handler;
import android.os.Looper;
import android.util.SparseArray;
import android.view.MotionEvent;
import java.util.Arrays;
import java.util.HashSet;
import java.util.Set;

/** Shows the level map's page, which is laid out and drawn in runtime/src/ui/level_hud.cpp. */
final class LevelHud {
    static final String MAP = "level_map", ALL = "level_map_all";
    private static final int READY = 1, LOADING = 2, AWAY = 4, DRAWN = 8, WORKING = 16;
    private static final int PRESS = 0, RELEASE = 1, DROP = 2, HELD = 1;
    /** What was let go: any button, and the one that closes the page. */
    static final int CLOSE = 2, HIT = 4;
    private static final int ZOOM = 0, MOVE = 1, TURN_OVER = 2, CENTRE = 3, DOOR = 4, FILTER = 5, GUIDE = 6, BACK = 7, CORNER = 8, HIDE = 9;
    /** What the page has in its corner: LevelHud::Corner. */
    static final int HOST = 1, CLOSE_BUTTON = 2, NONE = 3;
    static final float LEAST = 18;
    private static final int VALUES = 15, UNUSED = 120;
    private static final int PAPER = 0xFFE6D9B4;
    private static final long UNCOVER = 200_000_000;

    static boolean on(SharedPreferences p) {
        String test = System.getenv("PAINTSPLASH_LEVEL_MAP");
        return test == null ? SafeStart.used(MAP, p.getBoolean(MAP, true)) : !"0".equals(test);
    }

    static boolean all(SharedPreferences p) {
        String test = System.getenv("PAINTSPLASH_LEVEL_MAP");
        return test == null ? p.getBoolean(ALL, false) : "all".equals(test);
    }

    private static final class Picture {
        Bitmap image;
        int drawn;
    }

    static final class Rooms {
        private final SharedPreferences prefs;

        Rooms(SharedPreferences p) { prefs = p; }

        private static String key(String course) { return "level_rooms_" + course; }

        @SuppressWarnings("unused")
        String[] seen(String course) { return prefs.getStringSet(key(course), Set.of()).toArray(new String[0]); }

        @SuppressWarnings("unused")
        void remember(String course, String[] rooms) { prefs.edit().putStringSet(key(course), new HashSet<>(Arrays.asList(rooms))).apply(); }
    }

    private static Rooms noting;

    /** The rooms Mario goes through are noted without a page too. */
    static void note(SharedPreferences p) {
        if (on(p)) {
            if (noting == null) noting = new Rooms(p);
            Native.levelRoomsLook(noting);
        } else if (noting != null) {
            noting = null;
            Native.levelRoomsLook(null);
        }
    }

    private final SparseArray<Picture> pictures = new SparseArray<>();
    private final Paint paint = new Paint(Paint.FILTER_BITMAP_FLAG);
    private final Rect from = new Rect();
    private final RectF to = new RectF();
    private final float[] spots = new float[16];
    final RectF game = new RectF(), settings = new RectF(), free = new RectF();
    private long page;
    private int w, h, state = AWAY, frame;
    private boolean held, closed;
    private long bare = System.nanoTime() - UNCOVER;

    LevelHud(MainActivity a, Runnable changed) { this(a, HOST, LEAST, changed); }

    LevelHud(MainActivity a, int corner, float least, Runnable changed) {
        Rooms rooms = new Rooms(a.prefs);
        String game = a.gameDir(), folder = a.getFilesDir().getPath(), fonts = GameFont.dir(a.getFilesDir()).getPath(), language = a.gameLanguage();
        boolean all = all(a.prefs);
        String[] signs = a.getResources().getStringArray(R.array.level_map_signs), names = a.getResources().getStringArray(R.array.level_map_names);
        Thread t = new Thread(() -> {
            long opened = Native.levelPageOpen(rooms, game, folder, fonts, language, all, signs, names, corner, least);
            new Handler(Looper.getMainLooper()).post(() -> {
                page = opened;
                if (closed) close();
                else changed.run();
            });
        }, "level-map-open");
        t.setPriority(Thread.MIN_PRIORITY);
        GameFont.prepare(a, t::start);
    }

    void close() {
        closed = true;
        long p = page;
        page = 0;
        state = AWAY;
        pictures.clear();
        if (p != 0) new Thread(() -> Native.levelPageClose(p), "level-map-close").start();
    }

    boolean ready(int width, int height) {
        if (page == 0) {
            state = !closed && Native.levelCourse() != 0 ? LOADING : AWAY;
            return false;
        }
        w = width;
        h = height;
        state = Native.levelPageStep(page, w, h);
        return (state & READY) != 0;
    }

    boolean loading(int width, int height) { return !ready(width, height) && (state & LOADING) != 0; }

    /** More is on its way, which ready() takes. */
    boolean working() { return page == 0 ? state == LOADING : (state & WORKING) != 0; }

    boolean away() { return (state & AWAY) != 0; }

    boolean whole() { return page != 0 && (state & DRAWN) != 0; }

    boolean drawable() { return whole() || (state & LOADING) != 0; }

    float unit() { return spots[12]; }

    void draw(Canvas c, float dt) {
        if (!whole()) {
            c.drawColor(PAPER);
            bare = System.nanoTime();
            return;
        }
        float[] all = Native.levelPageDraw(page, dt);
        Native.levelPageSpots(page, spots);
        float wide = spots[13], high = spots[14], k = Math.min(c.getWidth() / wide, c.getHeight() / high), x = (c.getWidth() - wide * k) / 2, y = (c.getHeight() - high * k) / 2;
        boolean turning = wide != c.getWidth() || high != c.getHeight();
        if (turning) {
            c.drawColor(PAPER);
            c.save();
            c.translate(x, y);
            c.scale(k, k);
        }
        paint(c, all, 255);
        if (turning) c.restore();
        place(game, 0, k, x, y);
        place(settings, 4, k, x, y);
        place(free, 8, k, x, y);
        if (spots[15] != 0) forget();
        frame++;
        if (frame % UNUSED == 0) tidy(UNUSED);
        long since = System.nanoTime() - bare;
        if (since < UNCOVER) c.drawColor((int) (255 * (UNCOVER - since) / UNCOVER) << 24 | PAPER & 0xFFFFFF);
    }

    /** Pictures that were not drawn lately go, but not one whose only copy is here. */
    private void tidy(int unused) {
        int[] size = new int[3];
        for (int i = pictures.size() - 1; i >= 0; i--)
            if (frame - pictures.valueAt(i).drawn > unused && !(Native.levelPageImage(page, pictures.keyAt(i), size, null) && size[2] != 0)) pictures.removeAt(i);
    }

    /** Pictures the page has no more, such as those of an earlier part of the enlarged map. */
    private void forget() {
        int[] size = new int[3];
        for (int i = pictures.size() - 1; i >= 0; i--) {
            if (Native.levelPageImage(page, pictures.keyAt(i), size, null)) continue;
            pictures.valueAt(i).image.recycle();
            pictures.removeAt(i);
        }
    }

    void spare() {
        if (page == 0) return;
        Native.levelPageSpare(page);
        tidy(1);
    }

    /** What draw() will need, while nothing is seen. */
    void prepare() {
        if (!whole()) return;
        float[] all = Native.levelPageDraw(page, 0.1f);
        for (int i = 0; i + VALUES <= all.length && page != 0; i += VALUES) image((int) all[i]);
        if (page == 0) return;
        Native.levelPageSpots(page, spots);
        if (spots[15] != 0) forget();
        if (++frame % UNUSED == 0) tidy(UNUSED);
    }

    private void place(RectF r, int at, float k, float x, float y) { r.set(x + spots[at] * k, y + spots[at + 1] * k, x + spots[at + 2] * k, y + spots[at + 3] * k); }

    boolean drawButton(Canvas c, RectF at, boolean down, Paint p) {
        if (!whole() || at != game && at != settings) return false;
        paint(c, Native.levelPageButton(page, at == game, down, at.left, at.top, at.width(), at.height()), p.getAlpha());
        return true;
    }

    private void paint(Canvas c, float[] all, int alpha) {
        for (int i = 0; i + VALUES <= all.length; i += VALUES) {
            Bitmap b = image((int) all[i]);
            if (b == null) continue;
            float x = all[i + 5], y = all[i + 6], wide = all[i + 7], tall = all[i + 8], turn = all[i + 9];
            boolean clipped = all[i + 11] > 0 || all[i + 12] > 0;
            if (clipped || turn != 0) c.save();
            if (clipped) c.clipRect(all[i + 11], all[i + 12], all[i + 13], all[i + 14]);
            if (turn != 0) c.rotate(turn, x, y);
            from.set(Math.round(all[i + 1]), Math.round(all[i + 2]), Math.round(all[i + 3]), Math.round(all[i + 4]));
            to.set(x - wide / 2, y - tall / 2, x + wide / 2, y + tall / 2);
            paint.setAlpha(Math.round(all[i + 10] * alpha / 255));
            c.drawBitmap(b, from, to, paint);
            if (clipped || turn != 0) c.restore();
        }
    }

    private Bitmap image(int id) {
        Picture p = pictures.get(id);
        if (p == null) {
            int[] size = new int[3];
            if (page == 0 || !Native.levelPageImage(page, id, size, null)) return null;
            p = new Picture();
            try {
                Bitmap b = Bitmap.createBitmap(size[0], size[1], Bitmap.Config.ARGB_8888);
                if (!Native.levelPageImage(page, id, null, b)) return null;
                Bitmap gpu = b.copy(Bitmap.Config.HARDWARE, false);
                p.image = gpu == null ? b : gpu;
                if (gpu != null) b.recycle();
            } catch (OutOfMemoryError e) {  // the game goes on without the map
                close();
                return null;
            }
            pictures.put(id, p);
        }
        p.drawn = frame;
        return p.image;
    }

    boolean down(float x, float y) { return (touch(PRESS, x, y) & HELD) != 0; }

    int up(float x, float y) { return touch(RELEASE, x, y); }

    void drop() { touch(DROP, 0, 0); }

    boolean held() { return held; }

    private int touch(int action, float x, float y) {
        int is = page == 0 ? 0 : Native.levelPageTouch(page, action, x / w, y / h);
        held = (is & HELD) != 0;
        return is;
    }

    /** All fingers, while the map is held. */
    void fingers(MotionEvent e) {
        if (page == 0) return;
        int gone = e.getActionMasked() == MotionEvent.ACTION_POINTER_UP ? e.getActionIndex() : -1, n = 0;
        float[] xy = new float[2 * e.getPointerCount()];
        for (int i = 0; i < e.getPointerCount(); i++) {
            if (i == gone) continue;
            xy[2 * n] = e.getX(i) / w;
            xy[2 * n++ + 1] = e.getY(i) / h;
        }
        Native.levelPageFingers(page, xy, n);
    }

    void zoom(float factor) { act(ZOOM, factor, 0); }

    void move(float dx, float dy) { act(MOVE, dx, dy); }

    void turnOver() { act(TURN_OVER, 0, 0); }

    void centre() { act(CENTRE, 0, 0); }

    void door(int step) { act(DOOR, step, 0); }

    void filter(int step) { act(FILTER, step, 0); }

    void guide() { act(GUIDE, 0, 0); }

    /** False: there is nothing to leave but the map. */
    boolean back() { return act(BACK, 0, 0); }

    void corner(int now) { act(CORNER, now, 0); }

    /** The buttons, while the game waits for the map. Below the game's picture the page shows that it has them; over it: how much of the page is to be seen. */
    float step(float seconds, boolean below) {
        if (page != 0) return Native.levelPagePad(page, (state & READY) != 0, w, seconds, below);
        if (closed && Native.levelMapOpen) Native.levelMapClose();
        return 0;
    }

    /** The page is not seen any more. */
    void hide() {
        held = false;
        act(HIDE, 0, 0);
    }

    private boolean act(int action, float a, float b) { return page != 0 && Native.levelPageDo(page, action, a, b); }
}
