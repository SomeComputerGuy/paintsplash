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
import java.util.Arrays;
import java.util.HashSet;
import java.util.Set;

/** Shows the level map's page, which is laid out and drawn in runtime/src/ui/level_hud.cpp. */
final class LevelHud {
    static final String MAP = "level_map", ALL = "level_map_all";
    private static final int READY = 1, LOADING = 2, AWAY = 4, DRAWN = 8, WORKING = 16;
    private static final int PRESS = 0, RELEASE = 1, DROP = 2;
    private static final int VALUES = 15, UNUSED = 120;
    private static final int PAPER = 0xFFE6D9B4;
    private static final long UNCOVER = 200_000_000;

    static boolean on(SharedPreferences p) {
        String test = System.getenv("PAINTSPLASH_LEVEL_MAP");
        return test == null ? p.getBoolean(MAP, true) : !"0".equals(test);
    }

    static boolean all(SharedPreferences p) {
        String test = System.getenv("PAINTSPLASH_LEVEL_MAP");
        return test == null ? p.getBoolean(ALL, false) : "all".equals(test);
    }

    private static final class Picture {
        Bitmap image;
        int drawn;
    }

    private final MainActivity activity;
    private final SparseArray<Picture> pictures = new SparseArray<>();
    private final Paint paint = new Paint(Paint.FILTER_BITMAP_FLAG);
    private final Rect from = new Rect();
    private final RectF to = new RectF();
    private final float[] spots = new float[15];
    final RectF game = new RectF(), settings = new RectF(), free = new RectF();
    private long page;
    private int w, h, state = AWAY, frame;
    private boolean held, closed;
    private long bare = System.nanoTime() - UNCOVER;

    LevelHud(MainActivity a, Runnable changed) {
        activity = a;
        String game = a.gameDir(), folder = a.getFilesDir().getPath(), fonts = GameFont.dir(a.getFilesDir()).getPath(), language = a.gameLanguage();
        boolean all = all(a.prefs);
        String[] signs = a.getResources().getStringArray(R.array.level_map_signs);
        Thread t = new Thread(() -> {
            long opened = Native.levelPageOpen(this, game, folder, fonts, language, all, signs);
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

    private static String roomsKey(String course) { return "level_rooms_" + course; }

    @SuppressWarnings("unused")
    String[] seen(String course) {
        Set<String> rooms = activity.prefs.getStringSet(roomsKey(course), Set.of());
        return rooms.toArray(new String[0]);
    }

    @SuppressWarnings("unused")
    void remember(String course, String[] rooms) { activity.prefs.edit().putStringSet(roomsKey(course), new HashSet<>(Arrays.asList(rooms))).apply(); }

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

    void spare() {
        if (page == 0) return;
        Native.levelPageSpare(page);
        tidy(1);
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

    boolean down(float x, float y) { return touch(PRESS, x, y); }

    void up(float x, float y) { touch(RELEASE, x, y); }

    void drop() { touch(DROP, 0, 0); }

    boolean held() { return held; }

    private boolean touch(int action, float x, float y) {
        held = page != 0 && Native.levelPageTouch(page, action, x / w, y / h);
        return held;
    }
}
