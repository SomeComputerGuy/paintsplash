package io.github.somecomputerguy.paintsplash;

final class BarArt {
    static final float TRACK_W = 3616, TRACK_H = 452, PAD_X = 200, HEAD = 530;
    static final float W = TRACK_W + 2 * PAD_X, H = HEAD;
    static final float GROOVE_L = 122, GROOVE_R = 3456, GROOVE_T = 118, GROOVE_B = 333;
    static final float FILL_PX_W = 1808, FILL_PX_H = 226, BODY_L = 27, BODY_R = 1781, BODY_T = 34, BODY_B = 172, CAP = 120;
    static final float INSET = 0.92f;
    static final int MAX_LEVEL = 10000;

    private BarArt() {}

    static float trackTop() { return (H - TRACK_H) / 2; }

    static float edge(int level) {
        return PAD_X + GROOVE_L + (GROOVE_R - GROOVE_L) * Math.max(0, Math.min(MAX_LEVEL, level)) / MAX_LEVEL;
    }

    static float headCentreY() { return trackTop() + (GROOVE_T + GROOVE_B) / 2; }

    static float[][] fill(int level) {
        float k = (GROOVE_B - GROOVE_T) * INSET / (BODY_B - BODY_T);
        float y0 = headCentreY() - (BODY_T + BODY_B) / 2 * k, y1 = y0 + FILL_PX_H * k;
        float gap = (GROOVE_B - GROOVE_T) * (1 - INSET) / 2;
        float x0 = PAD_X + GROOVE_L + gap - BODY_L * k, e = edge(level);
        if (e <= x0 + BODY_L * k) return new float[0][];
        float cap = Math.min(CAP * k, (e - x0) / 2), cx = x0 + cap;
        float m = (e - cx) / (BODY_R - CAP);
        return new float[][] {
            {0, 0, CAP, FILL_PX_H, x0, y0, cx, y1},
            {CAP, 0, FILL_PX_W, FILL_PX_H, cx, y0, cx + (FILL_PX_W - CAP) * m, y1},
        };
    }

    static int width(int avail, float maxPx) { return (int) Math.min(avail, maxPx); }

    static int height(int width) { return Math.round(width * H / W); }
}
