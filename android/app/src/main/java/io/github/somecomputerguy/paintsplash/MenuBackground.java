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

import java.io.DataInputStream;
import java.io.File;
import java.io.FileInputStream;
import java.io.IOException;
import java.nio.ByteBuffer;
import java.nio.ByteOrder;
import java.util.ArrayList;
import java.util.Arrays;
import java.util.List;

final class MenuBackground {
    private MenuBackground() {}

    private static final int VERSION = 2, CAST = 5;
    static final int TEXT = 0xFF1A1A1A, HINT = 0xFF2C2C2C;
    private static final Object MAKE = new Object();
    private static boolean building;
    private static Art shown;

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

    static void build(File filesDir, String gameDir) {
        synchronized (MenuBackground.class) {
            if (building) return;
            building = true;
        }
        Thread t = new Thread(() -> {
            try {
                make(filesDir, gameDir);
            } catch (Throwable e) {
                android.util.Log.w("paintsplash", "menu background: build failed", e);
            } finally {
                synchronized (MenuBackground.class) {
                    building = false;
                }
            }
        }, "menu-bg");
        t.setPriority(Thread.MIN_PRIORITY);
        t.start();
    }

    static void make(File filesDir, String gameDir) {
        synchronized (MAKE) {
            File dir = dir(filesDir);
            String key = sourceKey(gameDir);
            File failed = new File(dir, "failed");
            if (key.equals(GameIcons.marker(dir)) || key.equals(GameIcons.marker(failed))) return;
            synchronized (MenuBackground.class) {
                shown = null;
            }
            File[] old = dir.getParentFile().listFiles();
            if (old != null) for (File f : old) Backup.deleteTree(f);
            if (!dir.isDirectory() && !dir.mkdirs()) android.util.Log.w("paintsplash", "menu background: cannot create " + dir);
            else if (Native.buildMenuBackground(gameDir, dir.getAbsolutePath())) GameIcons.mark(dir, key);
            else {
                android.util.Log.w("paintsplash", "menu background: cannot build from " + gameDir + "; again when the game files change");
                if (failed.mkdirs()) GameIcons.mark(failed, key);
            }
        }
    }

    static Art load(File filesDir, String gameDir) {
        File dir = dir(filesDir);
        if (!sourceKey(gameDir).equals(GameIcons.marker(dir))) return null;
        int[] box = new int[6];
        Bitmap bg = read(new File(dir, "bg.rgba"), box);
        if (bg == null) return null;
        Art art = new Art(bg);
        for (int i = 0; i < CAST; i++) {
            art.seen[i] = new int[6];
            if ((art.cast[i] = read(new File(dir, "c" + i + ".rgba"), art.seen[i])) == null || art.seen[i][2] <= art.seen[i][0]) return null;
        }
        return art;
    }

    private static Bitmap read(File f, int[] box) {
        try (DataInputStream in = new DataInputStream(new FileInputStream(f))) {
            byte[] hdr = new byte[8];
            in.readFully(hdr);
            ByteBuffer h = ByteBuffer.wrap(hdr).order(ByteOrder.LITTLE_ENDIAN);
            int w = h.getInt(), ht = h.getInt();
            if (w <= 0 || ht <= 0 || w > 4096 || ht > 4096) return null;
            byte[] px = new byte[w * ht * 4];
            in.readFully(px);
            System.arraycopy(visible(px, w, ht), 0, box, 0, 6);
            Bitmap b = Bitmap.createBitmap(w, ht, Bitmap.Config.ARGB_8888);
            b.copyPixelsFromBuffer(ByteBuffer.wrap(px));
            return b;
        } catch (IOException e) {
            return null;
        }
    }

    static int[] visible(byte[] rgba, int w, int h) {
        int l = w, t = h, r = 0, b = 0;
        for (int y = 0; y < h; y++)
            for (int x = 0; x < w; x++)
                if (rgba[(y * w + x) * 4 + 3] != 0) {
                    l = Math.min(l, x);
                    t = Math.min(t, y);
                    r = Math.max(r, x + 1);
                    b = Math.max(b, y + 1);
                }
        return new int[] {l, t, r, b, w, h};
    }

    static void prepare(File filesDir, String gameDir, Runnable whenDone) {
        if (get() != null) {
            whenDone.run();
            return;
        }
        new Thread(() -> {
            try {
                Art b = load(filesDir, gameDir);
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
