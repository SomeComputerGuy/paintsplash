package io.github.somecomputerguy.paintsplash;

import android.graphics.Bitmap;
import android.graphics.Canvas;
import android.graphics.Color;
import android.graphics.Paint;
import android.graphics.RectF;
import java.nio.ByteBuffer;
import java.util.concurrent.ExecutorService;
import java.util.concurrent.Executors;

final class LevelEntry {
    static final float WIDE = 1280, TALL = 720, FOLDED = 740;
    private static final ExecutorService WORK = Executors.newSingleThreadExecutor(r -> new Thread(r, "level-entry"));

    private static final class Scene {
        int level;
        Bitmap torn;
        Bitmap[] layers;
        float[] speed;
        int[] fold, top;
    }

    private final Paint paint = new Paint(Paint.FILTER_BITMAP_FLAG), ring = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final RectF at = new RectF();
    private final float[] read = new float[5];
    private volatile Scene loaded;
    private Scene scene;
    private int level, asked;
    private float circle = 2, travel;
    private boolean shown;

    LevelEntry() {
        ring.setColor(Color.BLACK);
        ring.setStyle(Paint.Style.STROKE);
    }

    void step() { step(MainActivity.instance.gameDir(), Native.levelEntry(read), read[0], read[1], read[2], read[3], read[4] != 0); }

    void step(String gameDir, int now, float hole, float fold, float tear, float far, boolean game) {
        level = now;
        circle = hole;
        read[1] = fold;
        read[2] = tear;
        travel = far;
        shown = game;
        if (level == 0) {
            asked = 0;
            scene = loaded = null;
            return;
        }
        if (level != asked) {
            asked = level;
            scene = loaded = null;
            int want = level;
            WORK.execute(() -> {
                Scene s = null;
                try {
                    s = load(gameDir, want);
                } catch (Throwable e) {
                    android.util.Log.w("paintsplash", "level entry: cannot load", e);
                }
                loaded = s;
            });
        }
        Scene s = loaded;
        if (scene == null && s != null && s.level == level && tear == 0 && (circle <= 0 || circle >= 1)) scene = s;
    }

    boolean active() { return level != 0 || circle <= 1; }

    boolean shown() { return shown; }

    boolean covers() { return circle <= 0 || ((shown || scene != null) && read[2] == 0); }

    float game(int w, int h) { return !shown || (scene == null && read[2] > 0) ? 0 : read[2] == 0 ? w : Math.max(0, Math.min(w, edge(w, h))); }

    private static float scale(int w, int h) { return Math.max(h / TALL, w / WIDE); }

    private float edge(int w, int h) { return w / 2f + (WIDE / 2 - read[2]) * scale(w, h); }

    void draw(Canvas c, int w, int h) {
        if (scene != null && circle > 0) scene(c, w, h);
        float middle = level != 0 ? h - TALL / 2 * scale(w, h) : h / 2f, corner = (float) Math.hypot(w / 2f, Math.max(middle, h - middle)) + 1;
        if (circle <= 0) {
            c.drawColor(Color.BLACK);
        } else if (circle < 1) {
            ring.setStrokeWidth(corner);
            c.drawCircle(w / 2f, middle, circle * corner + corner / 2, ring);
        }
    }

    private void scene(Canvas c, int w, int h) {
        float k = scale(w, h), left = (w - WIDE * k) / 2, up = h - TALL * k, tear = read[2], from = game(w, h);
        float edge = Math.min(w, edge(w, h)), torn = scene.torn.getWidth() * k;
        if (edge > from) {
            c.save();
            c.clipRect(from, 0, edge, h);
            tile(c, scene.layers[0], left - (travel * scene.speed[0] + tear) * k, up, k, w);
            for (int i = 1; i < scene.layers.length; i++)
                if (read[1] < FOLDED) tile(c, scene.layers[i], left - travel * scene.speed[i] * k, up + (scene.top[i] + scene.fold[i] * read[1]) * k, k, w);
            c.restore();
        }
        if (tear > 0) {
            edge = edge(w, h);
            at.set(edge, up, edge + torn, up + TALL * k);
            c.drawBitmap(scene.torn, null, at, paint);
        }
    }

    private void tile(Canvas c, Bitmap b, float x, float y, float k, int w) {
        float wide = b.getWidth() * k;
        for (x -= (float) Math.ceil(x / wide) * wide; x < w; x += wide) {
            at.set(x, y, x + wide, y + b.getHeight() * k);
            c.drawBitmap(b, null, at, paint);
        }
    }

    private static Scene load(String gameDir, int level) {
        String[] names = Native.levelSceneLayers(gameDir, "" + (char) (level >> 8) + (char) (level & 255));
        if (names.length == 0) return null;
        Scene s = new Scene();
        s.level = level;
        s.layers = new Bitmap[names.length];
        s.speed = new float[names.length];
        s.fold = new int[names.length];
        s.top = new int[names.length];
        int[] top = new int[1];
        s.torn = texture(gameDir, names[0], true, top);
        if (s.torn == null) return null;
        for (int i = 0; i < names.length; i++) {
            s.layers[i] = texture(gameDir, names[i], false, top);
            if (s.layers[i] == null) return null;
            s.top[i] = top[0];
            char depth = names[i].charAt(names[i].length() - 1);
            s.speed[i] = s.layers[i].getWidth() / (i == 0 ? 10000f : depth == 'B' ? 9000f : depth == 'M' ? 2500f : 1000f);
            s.fold[i] = names[i].contains("_U_") ? -1 : 1;
        }
        return s;
    }

    private static Bitmap texture(String gameDir, String layer, boolean torn, int[] top) {
        int[] size = new int[2];
        byte[] px = Native.levelSceneTexture(gameDir, layer, torn, size);
        if (px == null) return null;
        int row = size[0] * 4, from = 0, to = size[1];
        if (!torn) {
            while (from < to - 1 && empty(px, from * row, row)) from++;
            while (to > from + 1 && empty(px, (to - 1) * row, row)) to--;
        }
        top[0] = from;
        Bitmap b = Bitmap.createBitmap(size[0], to - from, Bitmap.Config.ARGB_8888);
        b.setHasAlpha(torn || !layer.endsWith("_Bg"));
        b.copyPixelsFromBuffer(ByteBuffer.wrap(px, from * row, (to - from) * row).slice());
        b.prepareToDraw();
        return b;
    }

    private static boolean empty(byte[] px, int at, int row) {
        for (int i = at + 3; i < at + row; i += 4)
            if (px[i] != 0) return false;
        return true;
    }
}
