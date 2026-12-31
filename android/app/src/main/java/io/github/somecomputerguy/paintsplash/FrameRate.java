package io.github.somecomputerguy.paintsplash;

final class FrameRate {
    static final int OFF = 0, BUILTIN = 1, BUILTIN_90 = 90, BUILTIN_120 = 120, NATIVE = 1000, NATIVE_120 = 2000;

    static final String KEY_90 = "fps_generated_90", KEY_120 = "fps_generated_120", KEY_60 = "native_60", KEY_FPS = "native_fps";  // KEY_60: more than Native 30, KEY_FPS: how much, 60 when it is missing

    private FrameRate() {}

    static int[] values(boolean dll, float displayHz) {
        int[] all = {OFF, BUILTIN, NATIVE, BUILTIN_90, BUILTIN_120, NATIVE + BUILTIN, NATIVE_120, NATIVE_120 + BUILTIN, 2, 3, 4, NATIVE + 2, NATIVE_120 + 2};
        int[] out = new int[all.length];
        int n = 0;
        for (int r : all)
            if (r == OFF || r == BUILTIN || offers(fps(r), displayHz) && (dll || !lossless(r))) out[n++] = r;
        return java.util.Arrays.copyOf(out, n);
    }

    static boolean offers(int fps, float displayHz) { return fps <= displayHz * 1.1f; }

    static int current(int nativeFps, boolean builtin, int generated, boolean lossless, int multiplier, int[] rates) {
        for (int base : new int[] {NATIVE_120, NATIVE}) {
            if (nativeFps < base(base)) continue;
            final int wanted = base + (builtin ? BUILTIN : lossless ? 2 : OFF);
            for (int r : rates) if (r == wanted) return r;
            for (int r : rates) if (r == base) return r;
        }
        return current(builtin, generated, lossless, multiplier, rates);
    }

    static int generated(boolean to90, boolean to120) { return to120 ? BUILTIN_120 : to90 ? BUILTIN_90 : BUILTIN; }

    static int current(boolean builtin, int generated, boolean lossless, int multiplier, int[] rates) {
        if (builtin) for (int r : rates) if (r == generated) return r;
        return current(builtin, lossless, multiplier, rates);
    }

    static int current(boolean builtin, boolean lossless, int multiplier, int[] rates) {
        if (builtin) return BUILTIN;
        if (!lossless) return OFF;
        for (int r : rates) if (r == multiplier && r >= 2) return r;
        return OFF;
    }

    static int fit(int multiplier, int[] rates) {
        int best = multiplier;
        for (int r : rates) {
            if (r == multiplier) return multiplier;
            if (lossless(r) && !native60(r)) best = r;
        }
        return best;
    }

    static boolean native60(int rate) { return rate >= NATIVE; }

    static int base(int rate) { return rate >= NATIVE_120 ? 120 : native60(rate) ? 60 : 30; }

    static int times(int rate) { return rate == BUILTIN_120 ? 4 : rate == BUILTIN_90 ? 3 : builtin(rate) ? 2 : lossless(rate) ? rate % NATIVE : 1; }

    static int fps(int rate) { return base(rate) * times(rate); }

    static int displayMode(int rate, boolean shownHere) { return shownHere && fps(rate) > 60 ? fps(rate) : 0; }

    static int menuFps(int rate, float displayHz) {
        int fps = fps(rate);
        return displayHz > 0 ? Math.max(1, Math.min(fps, Math.round(displayHz))) : fps;
    }

    static boolean builtin(int rate) { return rate % NATIVE == BUILTIN || rate == BUILTIN_90 || rate == BUILTIN_120; }

    static boolean lossless(int rate) { return rate % NATIVE >= 2 && rate % NATIVE <= 4; }
}
