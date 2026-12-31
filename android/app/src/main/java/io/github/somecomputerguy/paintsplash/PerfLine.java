package io.github.somecomputerguy.paintsplash;

import java.util.ArrayList;
import java.util.List;
import java.util.Locale;

final class PerfLine {
    static final int FPS = 1, FRAME = 2, CPU = 4, GPU = 8, TEMP_CPU = 16, TEMP_GPU = 32, TEMP_BAT = 64, SETTINGS = 128, BATTERY = 256, POWER = 512, USUAL = 255;
    static final String SEP = " · ";

    private PerfLine() {}

    private static boolean ok(float v) { return !Float.isNaN(v) && v >= 0; }

    private static String f(String fmt, float v) { return String.format(Locale.ROOT, fmt, v); }

    private static String part(String name, float load, boolean showLoad, float temp, boolean showTemp) {
        StringBuilder b = new StringBuilder(name);
        if (showLoad && ok(load)) b.append(' ').append(f("%.0f", load)).append('%');
        if (showTemp && ok(temp)) b.append(' ').append(f("%.0f", temp)).append("°C");
        return b.length() == name.length() ? name + " –" : b.toString();
    }

    static String text(int items, float fps, float avgFps, float shownFps, float frameMs, float frameMaxMs, String res,
                       float cpu, float gpu, float fgGpuMs, float cpuTemp, float gpuTemp, float batTemp, float batPercent, float batWatts, List<String> settings) {
        List<String> s = new ArrayList<>();
        if ((items & FPS) != 0) {
            String n = ok(fps) ? f("%.0f", fps) : "–", shown = ok(shownFps) ? f("%.0f", shownFps) : n;
            if (ok(fps) && !shown.equals(n)) n += "→" + shown;
            s.add(n + " fps" + (ok(avgFps) ? " avg " + f("%.1f", avgFps) : ""));
        }
        if ((items & FRAME) != 0)
            s.add((ok(frameMs) ? f("%.1f", frameMs) : "–") + " ms" + (ok(frameMaxMs) ? " max " + f("%.1f", frameMaxMs) : ""));
        if ((items & (FRAME | SETTINGS)) != 0) s.add(res);
        if ((items & (CPU | TEMP_CPU)) != 0) s.add(part("CPU", cpu, (items & CPU) != 0, cpuTemp, (items & TEMP_CPU) != 0));
        if ((items & (GPU | TEMP_GPU)) != 0) {
            String g = part("GPU", gpu, (items & GPU) != 0, gpuTemp, (items & TEMP_GPU) != 0);
            if ((items & GPU) != 0 && fgGpuMs > 0) g += " FG " + f("%.1f", fgGpuMs) + " ms";
            s.add(g);
        }
        if ((items & (BATTERY | POWER | TEMP_BAT)) != 0) {
            String b = (items & POWER) != 0 && ok(batWatts) ? " " + f("%.1f", batWatts) + " W" : "";
            if ((items & TEMP_BAT) != 0 || ((items & BATTERY) != 0 && ok(batPercent)) || !b.isEmpty()) {
                String p = part("Bat", batPercent, (items & BATTERY) != 0, batTemp, (items & TEMP_BAT) != 0);
                s.add(b.isEmpty() ? p : p.endsWith(" –") ? "Bat" + b : p + b);
            }
        }
        if ((items & SETTINGS) != 0 && settings != null) s.addAll(settings);
        return String.join(SEP, s);
    }

    static List<String> quality(boolean edgeSmoothing, boolean depthOfField, int bloom, int shadows, boolean sharpShadows, boolean aniso, boolean fastShaders) {
        List<String> l = new ArrayList<>();
        if (!edgeSmoothing) l.add("FXAA off");
        if (!depthOfField) l.add("DoF off");
        if (bloom < 100) l.add("Bloom " + (bloom > 0 ? bloom + "%" : "off"));
        if (shadows < 2) l.add(shadows == 1 ? "Near shadows only" : "Shadows off");
        if (sharpShadows) l.add("Sharp shadows");
        if (aniso) l.add("Aniso 16×");
        if (fastShaders) l.add("Fast shaders");
        return l;
    }

    static String res(float scale, float w, float h, float dynMin, float dynBusy) {
        String r = Math.round(w) + "×" + Math.round(h);
        if (Math.abs(scale - 1) > 0.005f) r += " " + f("%.2f", scale) + "×";
        if (dynMin > 0) r += " dyn ≥" + f("%.2f", dynMin) + "×" + (ok(dynBusy) ? " " + f("%.0f", dynBusy * 100) + "%" : "");
        return r;
    }

    static float textSize(float w, float h) { return Math.min(w, h) / 40f; }

    static float fitSize(float size, float textW, float room) {
        return Math.max(size * 0.6f, Math.min(size, size * room * 0.97f / (textW + size)));
    }

    static boolean place(float textW, float size, float l, float t, float r, float b, float[] avoid, float[] out) {
        return placeBox(textW + size, size * 1.5f, l, t, r, b, avoid, out);
    }

    private static boolean placeBox(float w, float h, float l, float t, float r, float b, float[] avoid, float[] out) {
        if (h > b - t || w > r - l) return false;
        float y = t + (b - t - h) / 2, x = (l + r - w) / 2;
        if (avoid != null && x < avoid[2] && x + w > avoid[0] && y < avoid[3] && y + h > avoid[1]) {
            float left = avoid[0] - l, right = r - avoid[2], above = avoid[1] - t, below = b - avoid[3];
            if (Math.max(left, right) >= w) x = left >= right ? l + (left - w) / 2 : avoid[2] + (right - w) / 2;
            else if (Math.max(above, below) >= h) y = above >= below ? t + (above - h) / 2 : avoid[3] + (below - h) / 2;
            else return false;
        }
        out[0] = x;
        out[1] = y;
        out[2] = x + w;
        out[3] = y + h;
        return true;
    }

    static final int MAX_ROWS = 3;

    interface Width { float of(String s); }

    static float rowsHeight(int rows, float size) { return size * (0.25f + 1.25f * rows); }

    static List<String> wrap(String line, Width width, float room) {
        String[] parts = line.split(SEP, -1);
        float[] w = new float[parts.length];
        float most = 0;
        for (int i = 0; i < parts.length; i++) most = Math.max(most, w[i] = width.of(parts[i]));
        float sep = width.of(SEP);
        if (most > room) return null;
        int n = rowCount(w, sep, room);
        if (n > MAX_ROWS) return null;
        float lo = most, hi = room;
        for (int i = 0; i < 24 && hi - lo > 0.5f; i++) {
            float mid = (lo + hi) / 2;
            if (rowCount(w, sep, mid) <= n) hi = mid; else lo = mid;
        }
        List<String> rows = new ArrayList<>();
        StringBuilder row = new StringBuilder();
        float used = 0;
        for (int i = 0; i < parts.length; i++) {
            if (row.length() > 0 && used + sep + w[i] > hi) {
                rows.add(row.toString());
                row.setLength(0);
                used = 0;
            }
            if (row.length() > 0) { row.append(SEP); used += sep; }
            row.append(parts[i]);
            used += w[i];
        }
        rows.add(row.toString());
        return rows;
    }

    private static int rowCount(float[] w, float sep, float room) {
        int n = 1;
        float used = w[0];
        for (int i = 1; i < w.length; i++) {
            if (used + sep + w[i] > room) { n++; used = w[i]; } else used += sep + w[i];
        }
        return n;
    }

    static List<String> block(String line, Width width, float size, float w, float h, float[] pic, float[] avoid, float[] out) {
        float picB = pic[1] + pic[3];
        float[][] areas = {{0, 0, w, pic[1]}, {0, picB, w, h}};
        if (avoid != null && avoid[1] < pic[1]) areas = new float[][] {areas[1], areas[0]};
        for (float k = 1; k > 0.55f; k -= 0.1f)
            for (float[] area : areas) {
                List<String> rows = blockIn(line, width, k, size * k, area, avoid, out);
                if (rows != null) return rows;
            }
        for (float k = 1; k > 0.55f; k -= 0.1f) {
            float s = size * k, kk = k;
            List<String> rows = wrap(line, x -> width.of(x) * kk, w - s);
            if (rows == null) continue;
            float bw = widest(rows, width) * k + s, bh = rowsHeight(rows.size(), s), gap = s / 4, top = Math.max(0, pic[1]);
            if (!placeBox(bw, bh, 0, top, w, top + bh + 2 * gap, avoid, out)) {
                float y = avoid == null ? top + gap : Math.max(top, avoid[3]) + gap;
                out[0] = (w - bw) / 2; out[1] = y; out[2] = out[0] + bw; out[3] = y + bh;
            }
            out[4] = s;
            return rows;
        }
        return null;
    }

    private static List<String> blockIn(String line, Width width, float k, float s, float[] a, float[] avoid, float[] out) {
        boolean menuIn = avoid != null && avoid[0] < a[2] && avoid[2] > a[0] && avoid[1] < a[3] && avoid[3] > a[1];
        float[] rooms = menuIn ? new float[] {a[2] - a[0], Math.max(avoid[0] - a[0], a[2] - avoid[2])} : new float[] {a[2] - a[0]};
        for (float room : rooms) {
            List<String> rows = wrap(line, x -> width.of(x) * k, room - s);
            if (rows == null) continue;
            float bw = widest(rows, width) * k + s;
            if (placeBox(bw, rowsHeight(rows.size(), s), a[0], a[1], a[2], a[3], menuIn ? avoid : null, out)) {
                out[4] = s;
                return rows;
            }
        }
        return null;
    }

    static List<String> keep(String line, List<String> rows, Width width, float w, float[] avoid, float[] box) {
        String[] parts = line.split(SEP, -1);
        List<String> out = new ArrayList<>();
        int i = 0;
        for (String r : rows) {
            int n = r.split(SEP, -1).length;
            if (i + n > parts.length) return null;
            out.add(String.join(SEP, java.util.Arrays.copyOfRange(parts, i, i + n)));
            i += n;
        }
        if (i != parts.length) return null;
        float bw = widest(out, width) + box[4], cx = (box[0] + box[2]) / 2, l = cx - bw / 2, r = cx + bw / 2;
        if (l < 0 || r > w || (avoid != null && l < avoid[2] && r > avoid[0] && box[1] < avoid[3] && box[3] > avoid[1])) return null;
        box[0] = l;
        box[2] = r;
        return out;
    }

    private static float widest(List<String> rows, Width width) {
        float m = 0;
        for (String r : rows) m = Math.max(m, width.of(r));
        return m;
    }
}
