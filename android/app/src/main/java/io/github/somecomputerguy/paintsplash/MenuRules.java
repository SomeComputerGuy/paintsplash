package io.github.somecomputerguy.paintsplash;

final class MenuRules {
    static final int RUMBLE_ABSENT = 0, RUMBLE_GREY = 1, RUMBLE_ACTIVE = 2;
    static final int ORIENT_AUTO = 0, ORIENT_LANDSCAPE = 1, ORIENT_UPSIDE_DOWN = 2;

    private MenuRules() {}

    static int step(int idx, int n, int dir, boolean wrap) {
        int to = idx + dir;
        return wrap ? (to + n) % n : Math.max(0, Math.min(n - 1, to));
    }

    static final long LATE_MS = 1000;

    static long unanswered(long pressed, long now, long before) { return now - pressed > LATE_MS ? now : before; }

    static boolean vsyncLive(int rate) { return FrameRate.times(rate) == 1; }

    static final int PLACES = 6;

    static int pick(int v, int n, int fallback) { return v >= 0 && v < n ? v : fallback; }

    static int shape(int saved, boolean extendApplies) {
        int s = pick(saved, DrcShape.EXTEND + 1, DrcShape.DEFAULT);
        return s == DrcShape.EXTEND && !extendApplies ? DrcShape.FIT : s;
    }

    static int[] resolutions(String[] scales, int guestLines, int pictureLines, String saved) {
        int[] out = new int[scales.length];
        int n = 0, above = 0;
        for (int i = 0; i < scales.length; i++) {
            boolean auto = "auto".equals(scales[i]);
            if (!auto && above == 2 && !scales[i].equals(saved)) continue;
            out[n++] = i;
            if (!auto && above < 2 && Float.parseFloat(scales[i]) * guestLines >= pictureLines) above++;
        }
        return java.util.Arrays.copyOf(out, n);
    }

    static final int[] OUTPUTS = {720, 1080, 1440};

    static int output(int saved, int renderLines, int fullLines) {
        if (saved > 0) for (int n : OUTPUTS) if (n >= saved && n >= renderLines) return n < fullLines ? n : 0;
        return 0;
    }

    static int[] outputs(int renderLines, int fullLines) {
        return java.util.stream.IntStream.concat(java.util.stream.IntStream.of(0), java.util.Arrays.stream(OUTPUTS).filter(n -> n >= renderLines && n < fullLines)).toArray();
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

    static final float PAGE_HALF = 360, EDGE = 12;

    static float[] pageArea(float w, float h, float unit, float cutTop, float cutBottom) {
        return new float[] {Math.max(h / 2 - PAGE_HALF * unit, cutTop + EDGE * unit), Math.min(h / 2 + PAGE_HALF * unit, h - cutBottom - EDGE * unit)};
    }

    static final int BOOST_MAX = 15;

    static float tabTop(float h, float unit) { return Math.max(0, h / 2 - PAGE_HALF * unit); }

    static float tabInset(float cutTop, float tabTop) { return Math.max(0, cutTop - tabTop); }

    static final int ROW_SUBMENU = 0, ROW_TITLE = 1, ROW_VALUE = 2;
    static final int PAD_NONE = 0, PAD_OPEN = 1, PAD_BACK = 2, PAD_DEC = 3, PAD_INC = 4;

    static int padKey(int row, int dx) {
        if (row == ROW_SUBMENU) return dx > 0 ? PAD_OPEN : PAD_NONE;
        if (row == ROW_TITLE) return dx < 0 ? PAD_BACK : PAD_NONE;
        return dx < 0 ? PAD_DEC : dx > 0 ? PAD_INC : PAD_NONE;
    }

    static int boost(int stored) { return Math.max(0, Math.min(BOOST_MAX, stored)); }

    static int volume(int stored) { return Math.max(0, Math.min(100, stored)); }

    static float volumeGain(int stored) {
        float part = volume(stored) / 100f;
        return part * part;
    }

    static int volumeAt(float part) { return volume(Math.round(part * 100 / VOLUME_STEP) * VOLUME_STEP); }

    static final int VOLUME_STEP = 5;

    static int side(java.util.Random r) { return r.nextBoolean() ? 1 : -1; }

    static final int RECORD_THREAD_OFF = 2;

    static boolean recordThread(int saved) { return saved != RECORD_THREAD_OFF; }
}
