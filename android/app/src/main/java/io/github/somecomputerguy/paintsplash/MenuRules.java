package io.github.somecomputerguy.paintsplash;

final class MenuRules {
    static final int RUMBLE_ABSENT = 0, RUMBLE_GREY = 1, RUMBLE_ACTIVE = 2;
    static final int ORIENT_AUTO = 0, ORIENT_LANDSCAPE = 1, ORIENT_UPSIDE_DOWN = 2;

    private MenuRules() {}

    static int step(int idx, int n, int dir, boolean wrap) {
        int to = idx + dir;
        return wrap ? (to + n) % n : Math.max(0, Math.min(n - 1, to));
    }

    static boolean vsyncLive(int rate) { return rate == FrameRate.OFF; }

    static boolean layoutLive(boolean secondDisplay, boolean drcThere, boolean gameThere) {
        return !(secondDisplay && (drcThere || gameThere));
    }

    static int rumbleTest(boolean rumbleOn, boolean canVibrate) {
        return !canVibrate ? RUMBLE_ABSENT : rumbleOn ? RUMBLE_ACTIVE : RUMBLE_GREY;
    }

    static int firstFocus(boolean[] focusable, boolean[] destructive) { return focusFrom(focusable, destructive, 0); }

    static int focusFrom(boolean[] focusable, boolean[] destructive, int from) {
        for (int i = Math.max(0, from); i < focusable.length; i++) if (focusable[i] && !destructive[i]) return i;
        return from > 0 ? focusFrom(focusable, destructive, 0) : -1;
    }

    static float tabCell(float[] widths, float avail, float margin, float max, float chosenText, float chosenPlate) {
        float cell = max;
        for (int sel = 0; sel < widths.length; sel++) {
            float sum = 0, margins = 0;
            for (int i = 0; i < widths.length; i++) {
                sum += widths[i] * (i == sel ? chosenText * chosenPlate : 1);
                margins += 2 * margin * (i == sel ? chosenPlate : 1);
            }
            if (sum > 0) cell = Math.min(cell, (avail - margins) / sum);
        }
        return cell;
    }

    static int orientation(int saved, boolean presentationDisplay) {
        if (saved >= ORIENT_AUTO && saved <= ORIENT_UPSIDE_DOWN) return saved;
        return presentationDisplay ? ORIENT_LANDSCAPE : ORIENT_AUTO;
    }

    static final int UI_FPS = 30, OPEN_FRAMES = 30, CLOSE_FRAMES = 28, TAB_FRAMES = 24;

    static long frames(int n) { return n * 1000L / UI_FPS; }

    static float ease(float t) {
        t = Math.max(0, Math.min(1, t));
        return t * t * (3 - 2 * t);
    }

    static boolean menuFx(boolean atStart, boolean inFront) { return !atStart && inFront; }

    static final float PAGE_HALF = 360, EDGE = 12;

    static float[] pageArea(float w, float h, float unit, float cutTop, float cutBottom) {
        return new float[] {Math.max(h / 2 - PAGE_HALF * unit, cutTop + EDGE * unit), Math.min(h / 2 + PAGE_HALF * unit, h - cutBottom - EDGE * unit)};
    }

    static final int BOOST_MAX = 15;

    static int boost(int stored) { return Math.max(0, Math.min(BOOST_MAX, stored)); }

    static int side(java.util.Random r) { return r.nextBoolean() ? 1 : -1; }
}
