package io.github.somecomputerguy.paintsplash;

import android.graphics.Bitmap;
import android.os.Handler;
import android.os.Looper;

import java.io.BufferedReader;
import java.io.DataInputStream;
import java.io.File;
import java.io.FileInputStream;
import java.io.FileReader;
import java.io.IOException;
import java.nio.ByteBuffer;
import java.nio.ByteOrder;
import java.util.ArrayList;
import java.util.HashMap;
import java.util.List;
import java.util.Map;

final class GameFont {
    private GameFont() {}

    static final String FONT = "mario";
    private static final int VERSION = 2;

    static final class Glyph { int sheet, x, y, left, w, advance; }

    static final class Font {
        int cellW, cellH, sheetW, sheetH;
        byte[][] letter, edge;
        final Map<Character, Glyph> glyphs = new HashMap<>();
    }

    private static Font font;
    private static final List<Runnable> waiting = new ArrayList<>();
    private static boolean started;
    private static final Map<String, Bitmap> labels = new HashMap<>();

    static synchronized void prepare(MainActivity a, Runnable whenDone) {
        if (font != null) {
            whenDone.run();
            return;
        }
        waiting.add(whenDone);
        start(a, false);
    }

    static synchronized void preload(MainActivity a) {
        if (font == null) start(a, true);
    }

    private static void start(MainActivity a, boolean cachedOnly) {
        if (started) return;
        started = true;
        File dir = new File(a.getFilesDir(), "game_font/v" + VERSION);
        String gameDir = a.gameDir();
        new Thread(() -> {
            Backup.deleteOtherVersions(dir);
            String key = GameIcons.sourceKey(gameDir + "/content/fonts/" + FONT + ".bffnt.lz");
            if (!key.equals(GameIcons.marker(dir))) {
                synchronized (GameFont.class) {
                    if (cachedOnly && waiting.isEmpty()) {
                        started = false;
                        return;
                    }
                }
                Backup.deleteTree(dir);
                if (dir.mkdirs() && Native.extractUiFont(gameDir, dir.getAbsolutePath(), FONT)) GameIcons.mark(dir, key);
            }
            Font f = key.equals(GameIcons.marker(dir)) ? load(dir, FONT) : null;
            List<Runnable> run;
            synchronized (GameFont.class) {
                font = f;
                started = f != null;
                run = new ArrayList<>(waiting);
                waiting.clear();
            }
            Handler h = new Handler(Looper.getMainLooper());
            for (Runnable r : run) h.post(r);
        }, "game-font").start();
    }

    static Font load(File dir, String name) {
        try (BufferedReader r = new BufferedReader(new FileReader(new File(dir, name + ".txt")))) {
            String[] cell = r.readLine().split(" ");
            Font f = new Font();
            f.cellW = Integer.parseInt(cell[1]);
            f.cellH = Integer.parseInt(cell[2]);
            int cols = Integer.parseInt(cell[4]), rows = Integer.parseInt(cell[5]), n = Integer.parseInt(cell[8]);
            f.sheetW = Integer.parseInt(cell[6]);
            f.sheetH = Integer.parseInt(cell[7]);
            if (f.cellW < 1 || f.cellH < 1 || cols < 1 || rows < 1 || n < 1 || n > 255 || f.sheetW > 4096 || f.sheetH > 4096
                    || cols * (f.cellW + 1) > f.sheetW || rows * (f.cellH + 1) > f.sheetH) return null;
            f.letter = new byte[n][];
            f.edge = new byte[n][];
            for (int i = 0; i < n; i++)
                if (!loadSheet(f, i, new File(dir, name + "_" + i + ".rgba"))) return null;
            String line;
            while ((line = r.readLine()) != null) {
                String[] v = line.split(" ");
                int index = Integer.parseInt(v[1]), per = cols * rows, k = index % per;
                Glyph g = new Glyph();
                g.sheet = index / per;
                g.x = (k % cols) * (f.cellW + 1) + 1;
                g.y = (k / cols) * (f.cellH + 1) + 1;
                g.left = Integer.parseInt(v[2]);
                g.w = Integer.parseInt(v[3]);
                g.advance = Integer.parseInt(v[4]);
                if (index >= 0 && g.sheet < n && g.w >= 0 && g.w <= f.cellW && g.advance >= 0 && g.advance <= 4 * f.cellW)
                    f.glyphs.put((char) Integer.parseInt(v[0]), g);
            }
            return f;
        } catch (IOException | RuntimeException e) {
            return null;
        }
    }

    private static boolean loadSheet(Font f, int i, File file) throws IOException {
        try (DataInputStream in = new DataInputStream(new FileInputStream(file))) {
            byte[] hdr = new byte[8];
            in.readFully(hdr);
            ByteBuffer h = ByteBuffer.wrap(hdr).order(ByteOrder.LITTLE_ENDIAN);
            if (h.getInt() != f.sheetW || h.getInt() != f.sheetH) return false;
            byte[] px = new byte[f.sheetW * f.sheetH * 4];
            in.readFully(px);
            f.letter[i] = new byte[f.sheetW * f.sheetH];
            f.edge[i] = new byte[f.sheetW * f.sheetH];
            for (int y = 0; y < f.sheetH; y++)
                for (int x = 0; x < f.sheetW; x++) {
                    int s = ((f.sheetH - 1 - y) * f.sheetW + x) * 4, d = y * f.sheetW + x;
                    f.letter[i][d] = px[s];
                    f.edge[i][d] = px[s + 3];
                }
            return true;
        }
    }

    static synchronized boolean covers(String s) {
        if (font == null) return false;
        for (int i = 0; i < s.length(); i++)
            if (!font.glyphs.containsKey(s.charAt(i))) return false;
        return true;
    }

    static synchronized int cellHeight() { return font.cellH; }

    static synchronized float width(String s) { return widthOf(font, s); }

    static int widthOf(Font f, String s) {
        int w = 0;
        for (int i = 0; i < s.length(); i++) w += f.glyphs.get(s.charAt(i)).advance;
        return w;
    }

    static synchronized Bitmap label(String s, int fill, int outline) {
        String key = s + "|" + fill + "|" + outline;
        Bitmap b = labels.get(key);
        if (b != null) return b;
        int w = widthOf(font, s) + font.cellW;
        b = Bitmap.createBitmap(labelPixels(font, s, fill, outline), w, font.cellH, Bitmap.Config.ARGB_8888);
        if (labels.size() > 32) labels.clear();
        labels.put(key, b);
        return b;
    }

    static int[] labelPixels(Font f, String s, int fill, int outline) {
        int w = widthOf(f, s) + f.cellW, h = f.cellH;
        int[] lum = new int[w * h], alpha = new int[w * h];
        int x = f.cellW / 2;
        for (int i = 0; i < s.length(); i++) {
            Glyph g = f.glyphs.get(s.charAt(i));
            for (int y = 0; y < h; y++)
                for (int gx = 0; gx < g.w; gx++) {
                    int dx = x + g.left + gx;
                    if (dx < 0 || dx >= w) continue;
                    int src = (g.y + y) * f.sheetW + g.x + gx, dst = y * w + dx;
                    lum[dst] = Math.max(lum[dst], f.letter[g.sheet][src] & 0xFF);
                    alpha[dst] = Math.max(alpha[dst], f.edge[g.sheet][src] & 0xFF);
                }
            x += g.advance;
        }
        int[] argb = new int[w * h];
        for (int i = 0; i < argb.length; i++) {
            int t = lum[i], c = 0;
            for (int k = 0; k < 24; k += 8) {
                int o = (outline >> k) & 0xFF, fl = (fill >> k) & 0xFF;
                c |= (o + (fl - o) * t / 255) << k;
            }
            argb[i] = alpha[i] << 24 | c;
        }
        return argb;
    }
}
