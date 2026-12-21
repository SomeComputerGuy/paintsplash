package io.github.somecomputerguy.paintsplash;

import java.util.HashSet;
import java.util.Set;

final class DialogLook {
    private DialogLook() {}

    static boolean inline(boolean content, int lines, boolean game) {
        return !game && !content && lines >= 1 && lines <= 2;
    }

    static int[] buttonGrid(int[] natural, int gap, int room) {
        int w = 0;
        for (int n : natural) w = Math.max(w, n);
        w = Math.min(w, Math.max(1, room));
        int perRow = Math.max(1, Math.min(natural.length, (room + gap) / (w + gap)));
        int rows = (natural.length + perRow - 1) / perRow;
        perRow = (natural.length + rows - 1) / rows;
        return new int[] {w, perRow};
    }

    static final int ACTION = 0, DISMISS = 1, DESTRUCTIVE = 2;

    static int kind(boolean cancel, boolean close, boolean red, boolean hasCancel) {
        if (red) return DESTRUCTIVE;
        return cancel || close && !hasCancel ? DISMISS : ACTION;
    }

    static Set<Integer> red(Set<Integer> cancels, Set<Integer> marked) {
        Set<Integer> red = new HashSet<>(marked);
        for (int i : marked) if (!cancels.contains(i)) return red;
        red.addAll(cancels);
        return red;
    }

    static float labelSize(float base, int room, float width, float least) {
        float floor = base * Math.min(1, least);
        return width <= 0 ? base : Math.max(floor, Math.min(base, base * Math.max(0, room) / width));
    }

    static String cut(String s, float room, String dots, java.util.function.ToDoubleFunction<String> width) {
        if (width.applyAsDouble(s) <= room) return s;
        for (int n = s.length() - 1; n > 0; n--) {
            String c = s.substring(0, n).trim() + dots;
            if (width.applyAsDouble(c) <= room) return c;
        }
        return dots;
    }

    static int[] widths(float[] text, int[] pad, int room) {
        float sumText = 0;
        int sumPad = 0;
        for (int i = 0; i < text.length; i++) {
            sumText += text[i];
            sumPad += pad[i];
        }
        if (sumText <= 0 || room <= sumPad) return null;
        int[] w = new int[text.length];
        for (int i = 0; i < text.length; i++) w[i] = pad[i] + (int) (text[i] * (room - sumPad) / sumText);
        return w;
    }
}
