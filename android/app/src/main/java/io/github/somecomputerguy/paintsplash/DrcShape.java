package io.github.somecomputerguy.paintsplash;

final class DrcShape {
    static final int FIT = 0, STRETCH = 1, EXTEND = 2;
    static final int DEFAULT = EXTEND;

    private DrcShape() {}

    static void pictureRect(int shape, float pictureAspect, float w, float h, float[] out) {
        float pw = w, ph = h;
        if (shape != STRETCH) {
            float pa = pictureAspect > 0.1f ? pictureAspect : 16f / 9f;
            if (pw / ph > pa) pw = ph * pa;
            else ph = pw / pa;
        }
        out[0] = (w - pw) / 2;
        out[1] = (h - ph) / 2;
        out[2] = pw;
        out[3] = ph;
    }

    static boolean onTitleIcon(float[] uv) { return uv[0] >= 0.9f && uv[0] <= 0.97f && uv[1] >= 0.025f && uv[1] <= 0.145f; }

    static float touch(float[] rect, float icon, float x, float y, float[] uv) {
        if (icon > 0 && toPicture(rect, x, y + icon * rect[3], uv) && onTitleIcon(uv)) return icon * rect[3];
        return toPicture(rect, x, y, uv) && !(icon > 0 && onTitleIcon(uv)) ? 0 : -1;
    }

    static boolean toPicture(float[] rect, float x, float y, float[] uv) {
        uv[0] = (x - rect[0]) / rect[2];
        uv[1] = (y - rect[1]) / rect[3];
        return uv[0] >= 0 && uv[0] <= 1 && uv[1] >= 0 && uv[1] <= 1;
    }
}
