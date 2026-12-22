package io.github.somecomputerguy.paintsplash;

final class DrcMenu {
    static final float WIDE = 1.6f, GAME_WIDE = 528f / 112f, GAME_SIZE = 1.3f;
    static final int DEFAULT_PLACE = 4;
    static final long IN_MS = 250, OUT_MS = 120;

    private DrcMenu() {}

    static final class Lift {
        private float from, to;
        private long at, ms = 1;

        void go(float target, long now, long duration) {
            from = value(now);
            to = target;
            at = now;
            ms = Math.max(1, duration);
        }

        float value(long now) { return from + (to - from) * MenuRules.ease((now - at) / (float) ms); }

        boolean moving(long now) { return now - at < ms; }

        void drop(long now) {
            if (to != 0 || !moving(now)) go(0, now, 0);
        }
    }

    static float lerp(float a, float b, float t) { return a + (b - a) * t; }

    static void resize(float[] box, float w, float h) {
        float cx = (box[0] + box[2]) / 2, cy = (box[1] + box[3]) / 2;
        box[0] = cx - w / 2;
        box[1] = cy - h / 2;
        box[2] = cx + w / 2;
        box[3] = cy + h / 2;
    }

    static void between(float[] closed, float[] open, float t, float[] out) {
        for (int i = 0; i < 4; i++) out[i] = closed[i] + (open[i] - closed[i]) * t;
    }

    static boolean place(int place, float w, float h, float[] pic, float size, float min, float wide, float[] out) {
        boolean top = place < 3;
        int col = place % 3;
        float gap = Math.max(1f, size * 0.15f);
        float bar = top ? pic[1] : h - pic[1] - pic[3];
        float bh = Math.min(size, bar - 2 * gap);
        if (bh >= min) {
            float bw = Math.min(bh * wide, w - 2 * gap);
            float cx = col == 0 ? gap + bw / 2 : col == 1 ? w / 2 : w - gap - bw / 2;
            float cy = top ? bar / 2 : h - bar / 2;
            return set(out, cx, cy, bw, bh);
        }
        boolean left = col == 0 || (col == 1 && top);
        float side = left ? pic[0] : w - pic[0] - pic[2];
        float bw = Math.min(size * wide, side - 2 * gap);
        bh = Math.min(bw / wide, h - 2 * gap);
        if (bh >= min) {
            float cx = left ? side / 2 : w - side / 2;
            float cy = top ? gap + bh / 2 : h - gap - bh / 2;
            return set(out, cx, cy, bw, bh);
        }
        bh = Math.min(size, h - 2 * gap);
        bw = Math.min(bh * wide, w - 2 * gap);
        bh = Math.min(bh, bw / wide);
        if (bh < min) return false;
        float cx = col == 0 ? gap + bw / 2 : col == 1 ? w / 2 : w - gap - bw / 2;
        float cy = top ? gap + bh / 2 : h - gap - bh / 2;
        return set(out, cx, cy, bw, bh);
    }

    private static boolean set(float[] out, float cx, float cy, float bw, float bh) {
        out[0] = (float) Math.ceil(cx - bw / 2);
        out[1] = (float) Math.ceil(cy - bh / 2);
        out[2] = (float) Math.floor(cx + bw / 2);
        out[3] = (float) Math.floor(cy + bh / 2);
        return out[2] > out[0] && out[3] > out[1];
    }
}
