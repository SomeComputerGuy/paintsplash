package io.github.somecomputerguy.paintsplash;

final class FrameRate {
    static final int OFF = 0, BUILTIN = 1;

    private FrameRate() {}

    static int[] values(boolean dll, float displayHz) {
        int[] out = new int[5];
        int n = 0;
        out[n++] = OFF;
        out[n++] = BUILTIN;
        if (dll)
            for (int m = 2; m <= 4; m++)
                if (30 * m <= displayHz * 1.1f) out[n++] = m;
        return java.util.Arrays.copyOf(out, n);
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

    static int fps(int rate) { return rate == BUILTIN ? 60 : lossless(rate) ? 30 * rate : 30; }

    static int displayMode(int rate, boolean shownHere) { return shownHere && fps(rate) > 60 ? fps(rate) : 0; }

    static int menuFps(int rate, float displayHz) {
        int fps = fps(rate);
        return displayHz > 0 ? Math.max(1, Math.min(fps, Math.round(displayHz))) : fps;
    }

    static boolean builtin(int rate) { return rate == BUILTIN; }

    static boolean lossless(int rate) { return rate >= 2; }
}
