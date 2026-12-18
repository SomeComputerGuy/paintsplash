package io.github.somecomputerguy.paintsplash;

import java.util.ArrayList;
import java.util.List;
import java.util.Locale;

final class PerfLine {
    static final int FPS = 1, FRAME = 2, CPU = 4, GPU = 8, TEMP_CPU = 16, TEMP_GPU = 32, TEMP_BAT = 64, SETTINGS = 128, ALL = 255;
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
                       float cpu, float gpu, float fgGpuMs, float cpuTemp, float gpuTemp, float batTemp, List<String> settings) {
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
        if ((items & TEMP_BAT) != 0) s.add(part("Bat", -1, false, batTemp, true));
        if ((items & SETTINGS) != 0 && settings != null) s.addAll(settings);
        return String.join(SEP, s);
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
        float w = textW + size, h = size * 1.5f;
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
}
