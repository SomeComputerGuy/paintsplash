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

    static final String FONT = "mario", POP = "pop", POP_L = "popL", POP_O = "popO", JP = "jp";
    static final String[] FONTS = {FONT, POP, POP_L, POP_O, JP};
    static final int SHADOW = 1, BOLD = 2;
    private static final int VERSION = 4, PAD = 5;

    static final class Glyph {
        int sheet, x, y, left, w, advance, ink0 = -1, ink1 = -1;
        Glyph jp;
    }

    static final class Font {
        int cellW, cellH, baseline, sheetW, sheetH;
        byte[][] letter, edge;
        final Map<Character, Glyph> glyphs = new HashMap<>();
        Font japanese, jp;
        float zoom;
        int rim, shift;
    }

    private static Font font;
    private static final Map<String, Font> fonts = new HashMap<>();
    private static final List<Runnable> waiting = new ArrayList<>();
    private static boolean started;
    private static final Map<String, Bitmap> labels = new HashMap<>();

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
        labels.clear();
        started = false;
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
            for (Font f : got.values()) f.japanese = japanese(f, jp, pop);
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
                if (index >= 0 && g.sheet < n && g.w >= 0 && g.w <= f.cellW && g.advance >= 0 && g.advance <= 4 * f.cellW
                        && g.y + f.cellH <= f.sheetH && g.x + f.cellW <= f.sheetW) {
                    ink(f, g);
                    f.glyphs.put((char) Integer.parseInt(v[0]), g);
                }
            }
            Glyph space = f.glyphs.get(' ');
            if (space != null && !name.equals(JP)) for (char c : new char[] {'\u00a0', '\u202f'}) f.glyphs.putIfAbsent(c, space);
            return f.baseline > 0 && f.baseline <= f.cellH ? f : null;
        } catch (IOException | RuntimeException e) {
            return null;
        }
    }

    private static void ink(Font f, Glyph g) {
        for (int x = 0; x < f.cellW; x++)
            for (int y = 0; y < f.cellH; y++)
                if (f.edge[g.sheet][(g.y + y) * f.sheetW + g.x + x] != 0) {
                    if (g.ink0 < 0) g.ink0 = x;
                    g.ink1 = x;
                    break;
                }
    }

    static Font japanese(Font f, Font jp, Font pop) {
        if (jp == null || pop == null || !covers(f, "H") || !covers(jp, "H") || !covers(pop, "H")) return null;
        int[] h = rows(f), own = rows(jp), base = rows(pop);
        Font j = new Font();
        j.cellW = f.cellW;
        j.cellH = f.cellH;
        j.baseline = f.baseline;
        j.sheetW = f.sheetW;
        j.sheetH = f.sheetH;
        j.letter = f.letter;
        j.edge = f.edge;
        j.jp = jp;
        j.zoom = (h[1] - h[0]) / (float) (base[1] - base[0]);
        j.rim = h[0] - h[2];
        j.shift = h[1] - Math.round(own[1] * j.zoom);
        j.glyphs.putAll(f.glyphs);
        for (Map.Entry<Character, Glyph> e : jp.glyphs.entrySet()) {
            Glyph from = e.getValue(), g = new Glyph();
            g.jp = from;
            g.advance = Math.round(from.advance * j.zoom);
            if (from.ink0 >= 0) {
                g.left = Math.round((from.left + from.ink0) * j.zoom) - j.rim;
                g.w = (int) Math.ceil((from.ink1 + 1 - from.ink0) * j.zoom) + 2 * j.rim;
                g.ink0 = 0;
                g.ink1 = g.w - 1;
            }
            j.glyphs.put(e.getKey(), g);
        }
        return j;
    }

    private static int[] rows(Font f) {
        Glyph g = f.glyphs.get('H');
        int top = -1, end = 0, edge = -1;
        for (int y = 0; y < f.cellH; y++)
            for (int x = 0; x < f.cellW; x++) {
                int i = (g.y + y) * f.sheetW + g.x + x, e = f.edge[g.sheet][i] & 0xFF;
                if (e > 127 && edge < 0) edge = y;
                if (Math.min(e, f.letter[g.sheet][i] & 0xFF) <= 127) continue;
                if (top < 0) top = y;
                end = y + 1;
            }
        return new int[] {top, end, edge};
    }

    private static byte[][] zoomed(Font f, Glyph g) {
        int w = g.w, h = f.cellH, r = f.rim;
        byte[] ink = new byte[w * h];
        for (int y = 0; y < h; y++)
            for (int x = 0; x < w; x++)
                ink[y * w + x] = (byte) crisp(f.zoom, sample(f.jp, g.jp, g.jp.ink0 + (x - r + 0.5f) / f.zoom - 0.5f, (y - f.shift + 0.5f) / f.zoom - 0.5f));
        byte[] edge = ink.clone();
        if (r == 0) {
            java.util.Arrays.fill(ink, (byte) 255);
            return new byte[][] {ink, edge};
        }
        int[] near = new int[(2 * r + 1) * (2 * r + 1)];
        for (int i = 0; i < near.length; i++)
            near[i] = Math.round(256 * Math.max(0, Math.min(1, r + 0.5f - (float) Math.hypot(i % (2 * r + 1) - r, i / (2 * r + 1) - r))));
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
        return new byte[][] {ink, edge};
    }

    private static int crisp(float k, float v) { return Math.round(Math.max(0, Math.min(255, (v - 110) * k + 110))); }

    private static float sample(Font f, Glyph g, float x, float y) {
        int x0 = (int) Math.floor(x), y0 = (int) Math.floor(y);
        float v = 0;
        for (int j = 0; j < 2; j++)
            for (int i = 0; i < 2; i++) {
                int px = x0 + i, py = y0 + j;
                if (px < 0 || px >= f.cellW || py < 0 || py >= f.cellH) continue;
                v += (i == 0 ? x0 + 1 - x : x - x0) * (j == 0 ? y0 + 1 - y : y - y0) * (f.edge[g.sheet][(g.y + py) * f.sheetW + g.x + px] & 0xFF);
            }
        return v;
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

    static synchronized boolean covers(String s) { return pick(font, s) != null; }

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

    static synchronized Bitmap label(String s, int fill, int outline) { return label(pick(font, s), s, fill, outline, 0); }

    static synchronized int labelLeft(String s) { return box(pick(font, s), s, 0)[2]; }

    static synchronized Bitmap label(Font f, String s, int fill, int outline, int style) {
        String key = System.identityHashCode(f) + "|" + style + "|" + s + "|" + fill + "|" + outline;
        Bitmap b = labels.get(key);
        if (b != null) return b;
        b = render(f, s, fill, outline, style);
        if (labels.size() > 64) labels.clear();
        labels.put(key, b);
        return b;
    }

    static Bitmap render(Font f, String s, int fill, int outline, int style) {
        int[] box = box(f, s, style);
        return Bitmap.createBitmap(labelPixels(f, s, fill, outline, style), box[0], box[1], Bitmap.Config.ARGB_8888);
    }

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

    static int[] labelPixels(Font f, String s, int fill, int outline, int style) {
        int[] box = box(f, s, style);
        int w = box[0], h = box[1], bold = (style & BOLD) != 0 ? 1 : 0;
        int[] lum = new int[w * h], alpha = new int[w * h];
        int x = box[2];
        for (int i = 0; i < s.length(); i++) {
            Glyph g = f.glyphs.get(s.charAt(i));
            byte[][] own = g.jp == null ? null : zoomed(f, g);
            byte[] letter = own == null ? f.letter[g.sheet] : own[0], edge = own == null ? f.edge[g.sheet] : own[1];
            int cols = own == null ? f.cellW : g.w, row = own == null ? f.sheetW : cols, at = own == null ? g.y * row + g.x : 0;
            for (int y = 0; y < f.cellH; y++)
                for (int gx = 0; gx < cols; gx++)
                    for (int b = 0; b <= bold; b++) {
                        int dx = x + g.left + gx + b;
                        if (dx < 0 || dx >= w) continue;
                        int src = at + y * row + gx, dst = (box[3] + y) * w + dx;
                        lum[dst] = Math.max(lum[dst], letter[src] & 0xFF);
                        alpha[dst] = Math.max(alpha[dst], edge[src] & 0xFF);
                    }
            x += g.advance;
        }
        int[] shade = (style & SHADOW) != 0 ? shadow(alpha, w, h) : null;
        int[] argb = new int[w * h];
        for (int i = 0; i < argb.length; i++) {
            int t = lum[i], c = 0, a = alpha[i], out = shade == null ? a : a + shade[i] * (255 - a) / 255;
            for (int k = 0; k < 24; k += 8) {
                int o = (outline >> k) & 0xFF, fl = (fill >> k) & 0xFF, v = o + (fl - o) * t / 255;
                c |= (out == 0 ? 0 : v * a / out) << k;
            }
            argb[i] = out << 24 | c;
        }
        return argb;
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
