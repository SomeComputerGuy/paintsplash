package io.github.somecomputerguy.paintsplash;

final class FrameRate {
    static final int OFF = 0, BUILTIN = 1, BUILTIN_120 = 120;

    static final String KEY_120 = "fps_generated_120";

    private FrameRate() {}

    static int[] values(boolean dll, float displayHz) {
        int[] out = new int[6];
        int n = 0;
        out[n++] = OFF;
        out[n++] = BUILTIN;
        if (offers(120, displayHz)) out[n++] = BUILTIN_120;
        if (dll)
            for (int m = 2; m <= 4; m++)
                if (offers(30 * m, displayHz)) out[n++] = m;
        return java.util.Arrays.copyOf(out, n);
    }

    static boolean offers(int fps, float displayHz) { return fps <= displayHz * 1.1f; }

    static int current(boolean builtin, boolean fast, boolean lossless, int multiplier, int[] rates) {
        if (builtin && fast) for (int r : rates) if (r == BUILTIN_120) return r;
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
            if (lossless(r)) best = r;
        }
        return best;
    }

    static int fps(int rate) { return rate == BUILTIN_120 ? 120 : rate == BUILTIN ? 60 : lossless(rate) ? 30 * rate : 30; }

    static int displayMode(int rate, boolean shownHere) { return shownHere && fps(rate) > 60 ? fps(rate) : 0; }

    static int menuFps(int rate, float displayHz) {
        int fps = fps(rate);
        return displayHz > 0 ? Math.max(1, Math.min(fps, Math.round(displayHz))) : fps;
    }

    static boolean builtin(int rate) { return rate == BUILTIN || rate == BUILTIN_120; }

    static boolean lossless(int rate) { return rate >= 2 && rate <= 4; }
}
