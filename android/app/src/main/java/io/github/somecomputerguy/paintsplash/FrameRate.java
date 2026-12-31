package io.github.somecomputerguy.paintsplash;

final class FrameRate {
    static final int OFF = 0, BUILTIN = 1, BUILTIN_90 = 90, BUILTIN_120 = 120, NATIVE = 1000, NATIVE_120 = 2000, NATIVE_90 = 3000, NATIVE_180 = 4000, NATIVE_240 = 5000;

    static final String KEY_90 = "fps_generated_90", KEY_120 = "fps_generated_120", KEY_60 = "native_60", KEY_FPS = "native_fps";  // KEY_60: more than Native 30, KEY_FPS: how much, 60 when it is missing

    private FrameRate() {}

    /** displayHz: the display's fastest rate; rates: all it has at the resolution in use, the app switches between them */
    static int[] values(boolean dll, float displayHz, float[] rates) {
        int[] all = {OFF, BUILTIN, NATIVE, NATIVE_90, BUILTIN_90, BUILTIN_120, NATIVE + BUILTIN, NATIVE_120, NATIVE_180, NATIVE_240, NATIVE_120 + BUILTIN, 2, 3, 4, NATIVE + 2, NATIVE_120 + 2};
        int[] out = new int[all.length];
        int n = 0;
        for (int r : all)
            if (r == OFF || r == BUILTIN || shows(r, displayHz, rates) && (dll || !lossless(r))) out[n++] = r;
        return java.util.Arrays.copyOf(out, n);
    }

    static boolean offers(int fps, float displayHz) { return fps <= displayHz * 1.1f; }

    /** 90 and 180 only where every picture stands equally long */
    static boolean shows(int rate, float displayHz, float[] rates) { return fps(rate) % 90 == 0 ? even(fps(rate), rates) : offers(fps(rate), displayHz); }

    static boolean even(int fps, float[] rates) {
        for (float hz : rates) {
            final int n = Math.round(hz / fps);
            if (n > 0 && Math.abs(hz - n * fps) <= 0.02f * hz) return true;
        }
        return false;
    }

    /** the chosen rate, or what this display can show of it */
    static int nativeFps(int chosen, float displayHz, float[] rates) {
        final boolean over90 = chosen == 120 || chosen > 120 && even(120, rates);
        for (int fps : new int[] {240, 180, 90, 120, 60})
            if (chosen >= fps && !(fps == 90 && over90) && (fps % 90 == 0 ? even(fps, rates) : offers(fps, displayHz))) return fps;
        return 30;
    }

    static int current(int nativeFps, boolean builtin, int generated, boolean lossless, int multiplier, int[] rates) {
        for (int base : new int[] {NATIVE_240, NATIVE_180, NATIVE_90, NATIVE_120, NATIVE}) {
            if (nativeFps < base(base) || base == NATIVE_90 && nativeFps == 120) continue;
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
        final int fitting = fit(multiplier, rates);
        for (int r : rates) if (r == fitting && r >= 2) return r;
        return OFF;
    }

    static int fit(int multiplier, int[] rates) {
        int best = multiplier;
        for (int r : rates) {
            if (r == multiplier) return multiplier;
            if (lossless(r) && !native60(r) && r < multiplier) best = r;
        }
        return best;
    }

    static boolean native60(int rate) { return rate >= NATIVE; }

    static int base(int rate) { return rate >= NATIVE_240 ? 240 : rate >= NATIVE_180 ? 180 : rate >= NATIVE_90 ? 90 : rate >= NATIVE_120 ? 120 : native60(rate) ? 60 : 30; }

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
