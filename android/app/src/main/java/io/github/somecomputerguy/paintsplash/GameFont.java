package io.github.somecomputerguy.paintsplash;

import android.graphics.Bitmap;
import android.graphics.Canvas;
import android.graphics.Paint;
import android.graphics.RectF;
import android.os.Handler;
import android.os.Looper;

import java.io.BufferedReader;
import java.io.File;
import java.io.FileInputStream;
import java.io.FileReader;
import java.io.IOException;
import java.nio.ByteBuffer;
import java.nio.channels.FileChannel;
import java.util.ArrayList;
import java.util.HashMap;
import java.util.LinkedHashMap;
import java.util.List;
import java.util.Map;

final class GameFont {
    private GameFont() {}

    static final String FONT = "mario", POP = "pop", POP_L = "popL", POP_O = "popO", JP = "jp";
    static final String[] FONTS = {FONT, POP, POP_L, POP_O, JP};
    static final int SHADOW = 1, BOLD = 2;
    private static final int VERSION = 5, PAD = 5;

    static final class Glyph {
        int index, left, advance, ink0 = -1, ink1 = -1;
        Glyph jp;
    }

    static final class Font {
        int cellW, cellH, baseline, planes, top, end, outer;
        ByteBuffer cells;
        final Map<Character, Glyph> glyphs = new HashMap<>();
        Font japanese, jp;
        float zoom;
        int rim, shift;
    }

    private static final class Tile {
        int x, y, w, h;
        byte[] letter, edge;
    }

    private static Font font;
    private static final Map<String, Font> fonts = new HashMap<>();
    private static final List<Runnable> waiting = new ArrayList<>();
    private static boolean started;
    private static final int KEPT_BYTES = 4 << 20;
    private static final Map<String, Bitmap> labels = new LinkedHashMap<>(64, 0.75f, true);
    private static int labelBytes;

    static File dir(File filesDir) { return new File(filesDir, "game_font/v" + VERSION); }

    static String[] files(String gameDir) {
        String[] paths = new String[FONTS.length];
        for (int i = 0; i < FONTS.length; i++) paths[i] = gameDir + "content/fonts/" + FONTS[i] + ".bffnt.lz";
        return paths;
    }

    static String sourceKey(String gameDir) { return GameIcons.sourceKey(files(gameDir + "/")); }

    static synchronized void forget() {
        font = null;
        fonts.clear();
        forgetLabels();
        started = false;
    }

    static synchronized void forgetLabels() {
        labels.clear();
        labelBytes = 0;
    }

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
        File dir = dir(a.getFilesDir());
        String gameDir = SetupArt.source(a.gameDir());
        new Thread(() -> {
            Backup.deleteOtherVersions(dir);
            String key = sourceKey(gameDir);
            if (!key.equals(GameIcons.marker(dir))) {
                synchronized (GameFont.class) {
                    if (cachedOnly && waiting.isEmpty()) {
                        started = false;
                        return;
                    }
                }
                Backup.deleteTree(dir);
                if (dir.mkdirs() && Native.extractUiFont(gameDir, dir.getAbsolutePath(), FONT)) {
                    for (int i = 1; i < FONTS.length; i++) Native.extractUiFont(gameDir, dir.getAbsolutePath(), FONTS[i]);
                    GameIcons.mark(dir, key);
                }
            }
            Map<String, Font> got = new HashMap<>();
            if (key.equals(GameIcons.marker(dir)))
                for (String n : FONTS) {
                    Font f = load(dir, n);
                    if (f != null) got.put(n, f);
                }
            Font jp = got.remove(JP), pop = got.get(POP);
            setLike(got.get(POP_O), pop);
            for (Font f : got.values()) f.japanese = japanese(f, jp == null ? pop : jp, pop);
            List<Runnable> run;
            synchronized (GameFont.class) {
                fonts.clear();
                fonts.putAll(got);
                font = got.get(FONT);
                started = font != null;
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
            f.baseline = Integer.parseInt(cell[3]);
            int n = Integer.parseInt(cell[4]);
            f.planes = Integer.parseInt(cell[5]);
            f.top = Integer.parseInt(cell[6]);
            f.end = Integer.parseInt(cell[7]);
            f.outer = Integer.parseInt(cell[8]);
            if (f.cellW < 1 || f.cellH < 1 || f.cellW > 255 || f.cellH > 255 || n < 1 || n > 0xFFFF || f.planes < 1 || f.planes > 2) return null;
            try (FileInputStream in = new FileInputStream(new File(dir, name + ".cells")); FileChannel c = in.getChannel()) {
                if (c.size() != (long) plane(f) * f.planes * n) return null;
                f.cells = c.map(FileChannel.MapMode.READ_ONLY, 0, c.size());
            }
            String line;
            while ((line = r.readLine()) != null) {
                String[] v = line.split(" ");
                Glyph g = new Glyph();
                g.index = Integer.parseInt(v[1]);
                g.left = Integer.parseInt(v[2]);
                g.advance = Integer.parseInt(v[3]);
                g.ink0 = Integer.parseInt(v[4]);
                g.ink1 = Integer.parseInt(v[5]);
                if (g.index >= 0 && g.index < n && g.advance >= 0 && g.ink1 < f.cellW) f.glyphs.put((char) Integer.parseInt(v[0]), g);
            }
            Glyph space = f.glyphs.get(' ');
            if (space != null && !name.equals(JP)) for (char c : new char[] {'\u00a0', '\u202f'}) f.glyphs.putIfAbsent(c, space);
            return f.baseline > 0 && f.baseline <= f.cellH ? f : null;
        } catch (IOException | RuntimeException e) {
            return null;
        }
    }

    /** The file gives some letters of the outlined font (all Russian ones) one wide advance: they stand as in the font without the line. */
    static void setLike(Font f, Font plain) {
        if (f == null || plain == null) return;
        for (Map.Entry<Character, Glyph> e : f.glyphs.entrySet()) {
            Glyph g = e.getValue(), p = plain.glyphs.get(e.getKey());
            if (p == null || p.advance == g.advance || g.ink0 < 0) continue;
            g.left = p.left + p.ink0 - g.ink0 - (f.top - f.outer);
            g.advance = p.advance;
        }
    }

    private static int plane(Font f) { return f.cellW * f.cellH * 4; }

    static Font japanese(Font f, Font jp, Font pop) {
        if (jp == null || pop == null || !covers(f, "H") || !covers(jp, "H") || !covers(pop, "H") || pop.end <= pop.top) return null;
        Font j = new Font();
        j.cellW = f.cellW;
        j.cellH = f.cellH;
        j.baseline = f.baseline;
        j.planes = f.planes;
        j.cells = f.cells;
        j.jp = jp;
        j.zoom = (f.end - f.top) / (float) (pop.end - pop.top);
        j.rim = f.top - f.outer;
        j.shift = f.end - Math.round(jp.end * j.zoom);
        j.glyphs.putAll(f.glyphs);
        for (Map.Entry<Character, Glyph> e : jp.glyphs.entrySet()) {
            if (jp == pop && e.getKey() < 0xE000) continue;
            Glyph from = e.getValue(), g = new Glyph();
            g.jp = from;
            g.advance = Math.round(from.advance * j.zoom);
            if (from.ink0 >= 0) {
                g.left = Math.round((from.left + from.ink0) * j.zoom) - j.rim;
                g.ink0 = 0;
                g.ink1 = (int) Math.ceil((from.ink1 + 1 - from.ink0) * j.zoom) + 2 * j.rim - 1;
            }
            j.glyphs.put(e.getKey(), g);
        }
        return j;
    }

    private static Tile tile(Font f, Glyph g, int x, int pad, float k) {
        if (g.jp == null) return tile(f, g, (x + g.left) * k, pad * k, k, 0);
        Tile t = tile(f.jp, g.jp, (x + g.left + f.rim - g.jp.ink0 * f.zoom) * k, (pad + f.shift) * k, k * f.zoom, f.rim * k);
        if (f.rim == 0) return t;
        t.letter = t.edge;
        t.edge = grown(t.letter, t.w, t.h, (f.rim - 0.5f) * k + 0.5f);
        return t;
    }

    private static Tile tile(Font f, Glyph g, float left, float up, float k, float spare) {
        Tile t = new Tile();
        int around = (int) Math.ceil(spare), parts = k < 1 ? 2 : 1, w = 2 * f.cellW, h = 2 * f.cellH;
        t.x = (int) Math.floor(left + (g.ink0 - 1) * k) - around;
        t.y = (int) Math.floor(up - k) - around;
        t.w = (int) Math.ceil(left + (g.ink1 + 2) * k) + around - t.x;
        t.h = (int) Math.ceil(up + (f.cellH + 1) * k) + around - t.y;
        float gain = Math.max(1, k * parts);
        float[] across = near(t.x, t.w, left, k, parts), down = near(t.y, t.h, up, k, parts);
        byte[] from = new byte[w * h];
        float[] sum = new float[t.w];
        float[][] rows = new float[3][across.length];
        ByteBuffer cells = f.cells.duplicate();
        cells.position((g.index * f.planes) * plane(f));
        for (int p = 0; p < f.planes; p++) {
            cells.get(from);
            byte[] to = new byte[t.w * t.h];
            int[] held = {-2, -2};
            for (int y = 0; y < t.h; y++) {
                java.util.Arrays.fill(sum, 0);
                for (int j = y * parts; j < (y + 1) * parts; j++) {
                    int sy = (int) Math.floor(down[j]);
                    if (sy < -1 || sy >= h) continue;
                    float part = down[j] - sy;
                    float[] a = row(from, w, h, sy, across, rows, held), b = row(from, w, h, sy + 1, across, rows, held);
                    for (int i = 0; i < across.length; i++) sum[i / parts] += Math.max(0, Math.min(255, (a[i] + (b[i] - a[i]) * part - 127.5f) * gain + 127.5f));
                }
                for (int x = 0; x < t.w; x++) to[y * t.w + x] = (byte) (sum[x] / (parts * parts) + 0.5f);
            }
            if (p + 1 < f.planes) t.letter = to;
            else t.edge = to;
        }
        if (f.planes == 1) {
            t.letter = new byte[t.w * t.h];
            java.util.Arrays.fill(t.letter, (byte) 255);
        }
        return t;
    }

    private static float[] row(byte[] from, int w, int h, int y, float[] across, float[][] rows, int[] held) {
        if (y < 0 || y >= h) return rows[2];
        float[] out = rows[y & 1];
        if (held[y & 1] == y) return out;
        held[y & 1] = y;
        for (int i = 0; i < across.length; i++) {
            int x = (int) Math.floor(across[i]), at = y * w + x;
            float part = across[i] - x;
            out[i] = (x >= 0 && x < w ? (from[at] & 0xFF) * (1 - part) : 0) + (x >= -1 && x + 1 < w ? (from[at + 1] & 0xFF) * part : 0);
        }
        return out;
    }

    private static float[] near(int from, int count, float origin, float k, int parts) {
        float[] at = new float[count * parts];
        for (int i = 0; i < at.length; i++) at[i] = (from + (i + 0.5f) / parts - origin) / k * 2 - 0.5f;
        return at;
    }

    private static byte[] grown(byte[] ink, int w, int h, float reach) {
        byte[] edge = ink.clone();
        int r = (int) Math.ceil(reach);
        int[] near = new int[(2 * r + 1) * (2 * r + 1)];
        for (int i = 0; i < near.length; i++)
            near[i] = Math.round(256 * Math.max(0, Math.min(1, reach + 0.5f - (float) Math.hypot(i % (2 * r + 1) - r, i / (2 * r + 1) - r))));
        for (int y = 0; y < h; y++)
            for (int x = 0; x < w; x++) {
                int v = ink[y * w + x] & 0xFF;
                if (v == 0 || x > 0 && x < w - 1 && y > 0 && y < h - 1 && (ink[y * w + x - 1] & 0xFF) >= v && (ink[y * w + x + 1] & 0xFF) >= v
                        && (ink[(y - 1) * w + x] & 0xFF) >= v && (ink[(y + 1) * w + x] & 0xFF) >= v) continue;
                for (int dy = Math.max(-r, -y); dy <= Math.min(r, h - 1 - y); dy++)
                    for (int dx = Math.max(-r, -x); dx <= Math.min(r, w - 1 - x); dx++) {
                        int i = (y + dy) * w + x + dx, a = v * near[(dy + r) * (2 * r + 1) + dx + r] >> 8;
                        if (a > (edge[i] & 0xFF)) edge[i] = (byte) a;
                    }
            }
        return edge;
    }

    static synchronized boolean covers(String s) { return pick(font, s) != null; }

    static String sign(String mark) {
        String s = mark.equals("+") ? "\uE045" : mark.equals("−") || mark.equals("–") ? "\uE046" : mark.equals("R") ? "\uE084" : mark;
        return covers(s) ? s : mark;
    }

    static Font pick(Font f, String s) { return covers(f, s) ? f : f != null && covers(f.japanese, s) ? f.japanese : null; }

    static boolean covers(Font f, String s) {
        if (f == null) return false;
        for (int i = 0; i < s.length(); i++)
            if (!f.glyphs.containsKey(s.charAt(i))) return false;
        return true;
    }

    static synchronized Font get(String name) { return fonts.get(name); }

    static synchronized int cellHeight() { return font.cellH; }

    static synchronized float width(String s) { return widthOf(pick(font, s), s); }

    static int widthOf(Font f, String s) {
        int w = 0;
        for (int i = 0; i < s.length(); i++) w += f.glyphs.get(s.charAt(i)).advance;
        return w;
    }

    private static final String NOT_FIRST = "、。，．,・：；:;？！?!）)」』】〕〉》］｝”’ー～…％%々ぁぃぅぇぉっゃゅょゎァィゥェォッャュョヮヵヶ";
    private static final String NOT_LAST = "（(「『【〔〈《［｛“‘";

    private static List<String> pieces(String para) {
        List<String> out = new ArrayList<>();
        int from = 0;
        for (int i = 1; i < para.length(); i++) {
            char a = para.charAt(i - 1), b = para.charAt(i);
            boolean hyphen = a == '-' && i > 1 && Character.isLetter(para.charAt(i - 2)) && Character.isLetter(b);
            if (!hyphen && b != ' ' && (a == ' ' || a < 0x3000 && b < 0x3000 || NOT_FIRST.indexOf(b) >= 0 || NOT_LAST.indexOf(a) >= 0)) continue;
            out.add(para.substring(from, i));
            from = i;
        }
        out.add(para.substring(from));
        return out;
    }

    static int widestWord(Font f, String s) {
        int w = 0;
        for (String para : s.split("\n", -1)) for (String piece : pieces(para)) w = Math.max(w, widthOf(f, piece.trim()));
        return w;
    }

    static List<String> wrap(GameFont.Font f, String s, float room) {
        List<String> out = new ArrayList<>();
        for (String para : s.split("\n", -1)) {
            StringBuilder line = new StringBuilder();
            for (String piece : pieces(para)) {
                String word = piece.startsWith(" ") ? piece.substring(1) : piece, next = line.length() == 0 ? word : line + piece;
                if (line.length() > 0 && widthOf(f, next) > room) {
                    out.add(line.toString());
                    line.setLength(0);
                } else if (line.length() > 0) {
                    line.append(piece);
                    continue;
                }
                if (widthOf(f, word) <= room) {
                    line.append(word);
                    continue;
                }
                int w = 0;
                for (int i = 0; i < word.length(); i++) {
                    char c = word.charAt(i);
                    int adv = f.glyphs.get(c).advance;
                    if (line.length() > 0 && w + adv > room) {
                        out.add(line.toString());
                        line.setLength(0);
                        w = 0;
                    }
                    line.append(c);
                    w += adv;
                }
            }
            out.add(line.toString());
        }
        return out;
    }

    static Bitmap label(String s, int fill, int outline, float k) { return label(shown(s), s, fill, outline, 0, k); }

    static synchronized Font shown(String s) { return pick(font, s); }

    static synchronized int labelLeft(String s) { return box(pick(font, s), s, 0)[2]; }

    private static String key(Font f, String s, int fill, int outline, int style, float k) {
        return System.identityHashCode(f) + "|" + style + "|" + s + "|" + fill + "|" + outline + "|" + k;
    }

    static synchronized Bitmap kept(Font f, String s, int fill, int outline, int style, float k) { return labels.get(key(f, s, fill, outline, style, k)); }

    static Bitmap label(Font f, String s, int fill, int outline, int style, float k) {
        Bitmap b = kept(f, s, fill, outline, style, k);
        if (b != null) return b;
        b = render(f, s, fill, outline, style, k);
        synchronized (GameFont.class) {
            Bitmap old = labels.put(key(f, s, fill, outline, style, k), b);
            labelBytes += b.getByteCount() - (old == null ? 0 : old.getByteCount());
            for (java.util.Iterator<Bitmap> i = labels.values().iterator(); labelBytes > KEPT_BYTES && labels.size() > 1; ) {
                labelBytes -= i.next().getByteCount();
                i.remove();
            }
        }
        return b;
    }

    static Bitmap render(Font f, String s, int fill, int outline, int style, float k) {
        int[] box = box(f, s, style);
        return Bitmap.createBitmap(labelPixels(f, s, fill, outline, style, k), pixels(box[0], k), pixels(box[1], k), Bitmap.Config.ARGB_8888);
    }

    static void draw(Canvas c, Bitmap b, float x, float y, Paint p) {
        float left = Math.round(x), top = Math.round(y);
        c.drawBitmap(b, null, new RectF(left, top, left + b.getWidth(), top + b.getHeight()), p);
    }

    static int pixels(int units, float k) { return Math.max(1, (int) Math.ceil(units * k)); }

    static int[] box(Font f, String s, int style) {
        int pad = (style & SHADOW) != 0 ? PAD : 0, bold = (style & BOLD) != 0 ? 1 : 0, x = 0, lo = 0, hi = 0;
        for (int i = 0; i < s.length(); i++) {
            Glyph g = f.glyphs.get(s.charAt(i));
            if (g.ink0 >= 0) {
                lo = Math.min(lo, x + g.left + g.ink0);
                hi = Math.max(hi, x + g.left + g.ink1 + bold);
            }
            x += g.advance;
        }
        int left = Math.max(f.cellW / 3 + 2, 2 - lo) + pad;
        return new int[] {Math.max(left + x, left + hi + 3) + pad, f.cellH + 2 * pad, left, pad};
    }

    static int[] labelPixels(Font f, String s, int fill, int outline, int style, float k) {
        int[] box = box(f, s, style);
        int w = pixels(box[0], k), h = pixels(box[1], k);
        int[] lum = new int[w * h], alpha = new int[w * h];
        lay(f, s, style, k, box, w, h, lum, alpha);
        int[] shade = (style & SHADOW) != 0 ? shade(f, s, style, k, box, w, h) : null;
        int[] argb = new int[w * h];
        for (int i = 0; i < argb.length; i++) {
            int t = lum[i], c = 0, a = alpha[i], out = shade == null ? a : a + shade[i] * (255 - a) / 255;
            if (out == 0) continue;
            for (int b = 0; b < 24; b += 8) {
                int o = (outline >> b) & 0xFF, fl = (fill >> b) & 0xFF, v = o + (fl - o) * t / 255;
                c |= v * a / out << b;
            }
            argb[i] = out << 24 | c;
        }
        return argb;
    }

    private static void lay(Font f, String s, int style, float k, int[] box, int w, int h, int[] lum, int[] alpha) {
        int thick = (style & BOLD) != 0 ? Math.max(1, Math.round(k)) : 0, x = box[2];
        for (int i = 0; i < s.length(); i++) {
            Glyph g = f.glyphs.get(s.charAt(i));
            if (g.ink0 >= 0) {
                Tile t = tile(f, g, x, box[3], k);
                for (int b = 0; b <= thick; b++)
                    for (int ty = Math.max(0, -t.y); ty < t.h && ty + t.y < h; ty++)
                        for (int tx = Math.max(0, -t.x - b); tx < t.w && tx + t.x + b < w; tx++) {
                            int src = ty * t.w + tx, dst = (ty + t.y) * w + tx + t.x + b;
                            lum[dst] = Math.max(lum[dst], t.letter[src] & 0xFF);
                            alpha[dst] = Math.max(alpha[dst], t.edge[src] & 0xFF);
                        }
            }
            x += g.advance;
        }
    }

    private static int[] shade(Font f, String s, int style, float k, int[] box, int w, int h) {
        int sw = box[0], sh = box[1];
        int[] alpha = new int[sw * sh];
        lay(f, s, style, 1, box, sw, sh, new int[sw * sh], alpha);
        int[] soft = shadow(alpha, sw, sh), out = new int[w * h];
        for (int y = 0; y < h; y++) {
            float fy = Math.max(0, Math.min(sh - 1, (y + 0.5f) / k - 0.5f));
            int y0 = (int) fy, y1 = Math.min(y0 + 1, sh - 1);
            for (int x = 0; x < w; x++) {
                float fx = Math.max(0, Math.min(sw - 1, (x + 0.5f) / k - 0.5f));
                int x0 = (int) fx, x1 = Math.min(x0 + 1, sw - 1);
                float a = soft[y0 * sw + x0] + (soft[y0 * sw + x1] - soft[y0 * sw + x0]) * (fx - x0), b = soft[y1 * sw + x0] + (soft[y1 * sw + x1] - soft[y1 * sw + x0]) * (fx - x0);
                out[y * w + x] = Math.round(a + (b - a) * (fy - y0));
            }
        }
        return out;
    }

    private static int[] shadow(int[] alpha, int w, int h) {
        int[] s = new int[w * h], t = new int[w * h];
        for (int y = 2; y < h; y++) System.arraycopy(alpha, (y - 2) * w, s, y * w, w);
        for (int pass = 0; pass < 2; pass++) {
            for (int y = 0; y < h; y++)
                for (int x = 0; x < w; x++) {
                    int sum = 0;
                    for (int d = -2; d <= 2; d++) sum += s[y * w + Math.max(0, Math.min(w - 1, x + d))];
                    t[y * w + x] = sum / 5;
                }
            for (int y = 0; y < h; y++)
                for (int x = 0; x < w; x++) {
                    int sum = 0;
                    for (int d = -2; d <= 2; d++) sum += t[Math.max(0, Math.min(h - 1, y + d)) * w + x];
                    s[y * w + x] = sum / 5;
                }
        }
        for (int i = 0; i < s.length; i++) s[i] = s[i] * 45 / 100;
        return s;
    }
}
