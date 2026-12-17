package io.github.somecomputerguy.paintsplash;

final class BannerFit {
    static final float IMAGE_W = 1920, IMAGE_H = 1080;
    static final float TITLE_L = 514, TITLE_T = 56, TITLE_R = 1610, TITLE_B = 287;
    static final float FREE_L = 380, FREE_T = 310, FREE_R = 1540, FREE_B = 850;
    static final float MARGIN = 0.04f;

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

    static float[] box(float[] p, float w, float h, float m) {
        float s = p[0], tx = p[1], ty = p[2];
        return new float[] {Math.max(m, FREE_L * s + tx), Math.max(m, FREE_T * s + ty), Math.min(w - m, FREE_R * s + tx), Math.min(h - m, FREE_B * s + ty)};
    }

    static float[] dialog(float[] box, float h, float m) { return new float[] {box[0], box[1], box[2], h - m}; }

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
