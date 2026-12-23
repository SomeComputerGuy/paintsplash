package io.github.somecomputerguy.paintsplash;

final class BannerFit {
    static final float IMAGE_W = 1920, IMAGE_H = 1080;
    static final float TITLE_L = 514, TITLE_T = 56, TITLE_R = 1610, TITLE_B = 287;
    static final float FREE_L = 460, FREE_R = 1440;
    static final float MARGIN = 0.04f;
    static final float KEEP_L = 500, KEEP_T = 220, KEEP_R = 1510, KEEP_B = 990;

    private BannerFit() {}

    static float[] place(float w, float h, float l, float t, float r, float b) {
        float mx = (r - l) * MARGIN, my = (b - t) * MARGIN;
        float fl = l + mx, ft = t + my, fr = r - mx, fb = b - my;
        float cover = Math.max(w / IMAGE_W, h / IMAGE_H);
        for (float s = cover; s <= cover * 4; s *= 1.005f) {
            float[] p = at(s, fl, ft, fr, fb, w, h);
            if (inside(p, fl, ft, fr, fb)) return p;
        }
        float fit = Math.min((fr - fl) / (TITLE_R - TITLE_L), (fb - ft) / (TITLE_B - TITLE_T));
        return at(Math.min(fit, Math.max(r / IMAGE_W, b / IMAGE_H)), fl, ft, fr, fb, r, b);
    }

    static float[] keep(float w, float h) {
        float s = Math.min(Math.max(w / IMAGE_W, h / IMAGE_H), Math.min(w / (KEEP_R - KEEP_L), h / (KEEP_B - KEEP_T)));
        return new float[] {s, keepShift(w, s, IMAGE_W, KEEP_L, KEEP_R), keepShift(h, s, IMAGE_H, KEEP_T, KEEP_B)};
    }

    private static float keepShift(float w, float s, float image, float l, float r) {
        float centred = (w - image * s) / 2;
        return w > image * s ? centred : clamp(centred, -l * s, w - r * s);
    }

    static float[] box(float[] p, float w, float h, float m) {
        float s = p[0], tx = p[1], ty = p[2];
        return new float[] {Math.max(m, FREE_L * s + tx), Math.max(m, TITLE_B * s + ty), Math.min(w - m, FREE_R * s + tx), h - m};
    }

    static float cardTop(float slot, float card) { return Math.max(0, slot - card); }

    static int[] corner(int w, int size, int gap, int barL, int barT, int barR, boolean left, java.util.List<float[]> cuts) {
        int top = gap + barT, l = beside(w, size, gap, gap + barL, top, true, cuts), r = beside(w, size, gap, gap + barR, top, false, cuts);
        if (Math.max(l, r) + size > w / 3) {
            l = gap + barL;
            r = gap + barR;
            top = Math.max(below(l, l + size, top, size, gap, cuts), below(w - r - size, w - r, top, size, gap, cuts));
        }
        int side = left ? l : r;
        return new int[] {left ? side : w - side - size, top, side};
    }

    private static int below(float l, float r, int top, int size, int gap, java.util.List<float[]> cuts) {
        for (int again = 0; again < cuts.size(); again++)
            for (float[] c : cuts)
                if (c[0] < r && c[2] > l && c[1] < top + size && c[3] > top) top = (int) Math.ceil(c[3]) + gap;
        return top;
    }

    private static int beside(int w, int size, int gap, int side, int top, boolean left, java.util.List<float[]> cuts) {
        for (int again = 0; again < cuts.size(); again++)
            for (float[] c : cuts) {
                float from = left ? c[0] : w - c[2], to = left ? c[2] : w - c[0];
                if (from < side + size && to > side && c[1] < top + size && c[3] > top) side = (int) Math.ceil(to) + gap;
            }
        return side;
    }

    static int cornerSize(int side) { return Math.round(side * 100f / 1080f); }

    static float[] dialog(float[] box, float h, float m) { return new float[] {box[0], m, box[2], h - m}; }

    static boolean inside(float[] p, float l, float t, float r, float b) {
        float s = p[0], tx = p[1], ty = p[2];
        return TITLE_L * s + tx >= l && TITLE_R * s + tx <= r && TITLE_T * s + ty >= t && TITLE_B * s + ty <= b;
    }

    private static float[] at(float s, float fl, float ft, float fr, float fb, float w, float h) {
        float tx = w > IMAGE_W * s ? (w - IMAGE_W * s) / 2 : clamp((fl + fr) / 2 - (TITLE_L + TITLE_R) / 2 * s, w - IMAGE_W * s, 0);
        float ty = h > IMAGE_H * s ? 0 : clamp((ft + fb) / 2 - (TITLE_T + TITLE_B) / 2 * s, h - IMAGE_H * s, 0);
        return new float[] {s, tx, ty};
    }

    private static float clamp(float v, float lo, float hi) { return Math.max(lo, Math.min(hi, v)); }
}
