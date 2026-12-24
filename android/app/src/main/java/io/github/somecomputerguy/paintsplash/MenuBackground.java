package io.github.somecomputerguy.paintsplash;

import android.graphics.Bitmap;
import android.graphics.Canvas;
import android.graphics.ColorFilter;
import android.graphics.Paint;
import android.graphics.PixelFormat;
import android.graphics.Rect;
import android.graphics.RectF;
import android.graphics.drawable.Drawable;
import android.os.Handler;
import android.os.Looper;

import java.io.File;
import java.io.IOException;
import java.nio.ByteBuffer;
import java.nio.ByteOrder;
import java.nio.channels.FileChannel;
import java.nio.file.StandardOpenOption;
import java.util.ArrayList;
import java.util.Arrays;
import java.util.List;
import java.util.Random;

final class MenuBackground {
    private MenuBackground() {}

    private static final int VERSION = 5, CAST = 5, WIDE = 1920, HIGH = 1080, MAX_SCALE = 2;
    static final int TEXT = 0xFF1A1A1A, HINT = 0xFF2C2C2C;
    private static final Object MAKE = new Object();
    private static Art shown;
    private static final Random PICK = new Random();

    static final class Art {
        final Bitmap bg;
        final Bitmap[] cast = new Bitmap[CAST];
        final int[][] seen = new int[CAST][];

        Art(Bitmap bg) { this.bg = bg; }
    }

    static File dir(File filesDir) { return new File(filesDir, "menu_bg/v" + VERSION); }

    static String sourceKey(String gameDir) {
        String content = gameDir + "/content/";
        List<String> paths = new ArrayList<>(Arrays.asList(content + "Graphics/UI/WorldTran/TN_Bg.bfres.lz",
                content + "arc/COMMON.lzarc", content + "arc/COMMON_PLAYER.lzarc", content + "arc/Fld_TN.lzarc"));
        String[] title = new File(content + "Graphics/UI/Title").list((d, n) -> n.startsWith("BootBg.") && n.endsWith(".bfres.lz"));
        if (title != null) {
            Arrays.sort(title);
            for (String n : title) paths.add(content + "Graphics/UI/Title/" + n);
        }
        return GameIcons.sourceKey(paths.toArray(new String[0]));
    }

    static int[] cardSize(int[][] displays) {
        float k = 0;
        for (int[] d : displays) k = Math.max(k, Math.max((float) Math.max(d[0], d[1]) / WIDE, (float) Math.min(d[0], d[1]) / HIGH));
        k = k > 0 ? Math.min(k, MAX_SCALE) : 1;
        return new int[] {Math.round(WIDE * k), Math.round(HIGH * k)};
    }

    static String card(int[] size) { return "card " + size[0] + "x" + size[1]; }

    static int[] built(String marker, String key) {
        if (!marker.startsWith(key)) return null;
        String[] wh = marker.substring(key.length()).replace("card ", "").split("x");
        try {
            return wh.length == 2 ? new int[] {Integer.parseInt(wh[0]), Integer.parseInt(wh[1])} : null;
        } catch (NumberFormatException e) {
            return null;
        }
    }

    private static boolean covers(String marker, String key, int[] size) {
        int[] b = built(marker, key);
        return b != null && b[0] >= size[0] && b[1] >= size[1];
    }

    static void build(File filesDir, String gameDir, int[] size) {
        Thread t = new Thread(() -> {
            try {
                make(filesDir, gameDir, size);
            } catch (Throwable e) {
                android.util.Log.w("paintsplash", "menu background: build failed", e);
            }
        }, "menu-bg");
        t.setPriority(Thread.MIN_PRIORITY);
        t.start();
    }

    static void make(File filesDir, String gameDir, int[] size) {
        synchronized (MAKE) {
            File dir = dir(filesDir);
            String key = sourceKey(gameDir);
            File failed = new File(dir, "failed");
            if (covers(GameIcons.marker(dir), key, size) || covers(GameIcons.marker(failed), key, size)) return;
            synchronized (MenuBackground.class) {
                shown = null;
            }
            File[] old = dir.getParentFile().listFiles();
            if (old != null) for (File f : old) Backup.deleteTree(f);
            if (!dir.isDirectory() && !dir.mkdirs()) android.util.Log.w("paintsplash", "menu background: cannot create " + dir);
            else if (Native.buildMenuBackground(gameDir, dir.getAbsolutePath(), size[0], size[1])) GameIcons.mark(dir, key + card(size));
            else {
                android.util.Log.w("paintsplash", "menu background: cannot build from " + gameDir + "; again when the game files change");
                if (failed.mkdirs()) GameIcons.mark(failed, key + card(size));
            }
        }
    }

    static File pose(File dir, int character, int pose) { return new File(dir, "c" + character + "_" + pose + ".img"); }

    static int[] poses(File dir) {
        int[] n = new int[CAST];
        for (int i = 0; i < CAST; i++)
            while (pose(dir, i, n[i]).isFile()) n[i]++;
        return n;
    }

    static int[] pick(int[] poses, Random r) {
        int[] p = new int[poses.length];
        for (int i = 0; i < poses.length; i++) p[i] = r.nextInt(poses[i]);
        return p;
    }

    static Art load(File filesDir, String gameDir, Random r) {
        File dir = dir(filesDir);
        if (built(GameIcons.marker(dir), sourceKey(gameDir)) == null) return null;
        int[] n = poses(dir);
        for (int c : n) if (c == 0) return null;
        Bitmap bg = null;
        if (!MenuArt.canDraw(MenuArt.get()) && (bg = read(new File(dir, "bg.img"), null)) == null) return null;
        return cast(dir, new Art(bg), n, r);
    }

    private static Art cast(File dir, Art art, int[] n, Random r) {
        int[] p = pick(n, r);
        for (int i = 0; i < CAST; i++) {
            art.seen[i] = new int[6];
            if ((art.cast[i] = read(pose(dir, i, p[i]), art.seen[i])) == null || art.seen[i][2] <= art.seen[i][0]) return null;
        }
        return art;
    }

    static void repose(File filesDir, Runnable whenDone) {
        Art old = get();
        if (old == null) return;
        new Thread(() -> {
            try {
                File dir = dir(filesDir);
                Art b = cast(dir, new Art(old.bg), poses(dir), PICK);
                synchronized (MenuBackground.class) {
                    if (b == null || shown != old) return;
                    shown = b;
                }
                new Handler(Looper.getMainLooper()).post(whenDone);
            } catch (Throwable e) {
                android.util.Log.w("paintsplash", "menu background: cannot change poses", e);
            }
        }, "menu-bg-pose").start();
    }

    private static Bitmap read(File f, int[] box) {
        try (FileChannel in = FileChannel.open(f.toPath(), StandardOpenOption.READ)) {
            ByteBuffer h = ByteBuffer.allocate(8).order(ByteOrder.LITTLE_ENDIAN);
            if (in.read(h, 0) != 8) return null;
            int w = h.getInt(0), ht = h.getInt(4);
            if (w <= 0 || ht <= 0 || w > 4096 || ht > 4096) return null;
            Bitmap b = Bitmap.createBitmap(w, ht, Bitmap.Config.ARGB_8888);
            int[] seen = {0, 0, 0, 0, w, ht};
            if (!Native.readMenuImage(f.getPath(), b, seen)) {
                b.recycle();
                return null;
            }
            if (box != null) System.arraycopy(seen, 0, box, 0, 6);
            return b;
        } catch (IOException e) {
            return null;
        }
    }

    static void prepare(File filesDir, String gameDir, Runnable whenDone) {
        if (get() != null) {
            whenDone.run();
            return;
        }
        new Thread(() -> {
            try {
                Art b = load(filesDir, gameDir, PICK);
                synchronized (MenuBackground.class) {
                    if (b != null) shown = b;
                }
            } catch (Throwable e) {
                android.util.Log.w("paintsplash", "menu background: cannot load", e);
            } finally {
                new Handler(Looper.getMainLooper()).post(whenDone);
            }
        }, "menu-bg-load").start();
    }

    static synchronized Art get() { return shown; }

    static synchronized void release() { shown = null; }

    static float[] place(int bw, int bh, float w, float h) {
        float k = Math.max(w / bw, h / bh), dw = bw * k, dh = bh * k;
        return new float[] {(w - dw) / 2, h - dh, (w + dw) / 2, h};
    }

    static float[][] row(int[][] seen, float left, float right, float bottom, float height, float minGap) {
        float tallest = 0, widths = 0;
        for (int[] v : seen) {
            tallest = Math.max(tallest, v[3] - v[1]);
            widths += v[2] - v[0];
        }
        float room = right - left - (seen.length + 1) * minGap, k = Math.min(height / tallest, room / widths);
        if (!(k > 0)) return null;
        float gap = (right - left - widths * k) / (seen.length + 1), x = left + gap;
        float[][] out = new float[seen.length][];
        for (int i = 0; i < seen.length; i++) {
            int[] v = seen[i];
            float x0 = x - v[0] * k, y0 = bottom - v[3] * k;
            out[i] = new float[] {x0, y0, x0 + v[4] * k, y0 + v[5] * k};
            x += (v[2] - v[0]) * k + gap;
        }
        return out;
    }

    static final class Cover extends Drawable {
        private final Bitmap art;
        private final Paint paint = new Paint(Paint.FILTER_BITMAP_FLAG);

        Cover(Bitmap art) { this.art = art; }

        @Override
        public void draw(Canvas canvas) {
            Rect b = getBounds();
            float[] r = place(art.getWidth(), art.getHeight(), b.width(), b.height());
            canvas.save();
            canvas.clipRect(b);
            canvas.drawBitmap(art, null, new RectF(b.left + r[0], b.top + r[1], b.left + r[2], b.top + r[3]), paint);
            canvas.restore();
        }

        @Override public void setAlpha(int alpha) {}
        @Override public void setColorFilter(ColorFilter cf) {}
        @Override public int getOpacity() { return PixelFormat.OPAQUE; }
    }
}
