package io.github.somecomputerguy.paintsplash;

final class LevelColour {
    private LevelColour() {}

    static final float EASE = 1f;
    private static final float GAMMA = 2.2f;
    private static final int[] RED = {0xB02630, 0xEC484E}, YELLOW = {0xCEA01E, 0xFACE3A}, BLUE = {0x1C54C4, 0x3E82FA};
    private static final int[] GREEN = {0x488E30, 0x78C44A}, ORANGE = {0xCE6018, 0xFA8C32}, PURPLE = {0x704EC4, 0x9C7AF6};
    private static final int[] TOWN = {0xD6BA88, 0xF0DAAE}, CASTLE = {0x38323C, 0x544C5C}, TEMPLE = {0xC4BA48, 0xE2DA70};

    private static int[] tones(int course) {
        char area = (char) (course >> 8), part = (char) (course & 255);
        if (part >= '1' && part <= '4' || part == 'B') {
            switch (area) {
                case 'R': return RED;
                case 'Y': return YELLOW;
                case 'B': return BLUE;
                case 'G': return GREEN;
                case 'O': return ORANGE;
                case 'V': return PURPLE;
                default:
            }
        }
        if (area == 'J' && part >= '1' && part <= '8') return TEMPLE;
        if (area == 'K' && part == 'P') return CASTLE;
        return area == 'T' && part == 'N' || area == 'A' && part == 'D' ? TOWN : null;
    }

    static float[] of(int course, float[] plain) {
        int[] tones = tones(course);
        if (tones == null) return plain;
        float[] out = new float[6];
        for (int i = 0; i < 6; i++) out[i] = (float) Math.pow((tones[i / 3] >> (16 - 8 * (i % 3)) & 255) / 255f, GAMMA);
        return out;
    }

    static final class Ease {
        final float[] now = new float[6];
        private final float[] from = new float[6];
        private float[] target;
        private int course;
        private float done = 1;

        void reset() { target = null; }

        void step(int next, float dt, float[] plain) {
            if (target == null) {
                if (next != 0) course = next;
                target = of(course, plain);
                done = 1;
            } else if (next != 0 && next != course) {
                course = next;
                System.arraycopy(now, 0, from, 0, 6);
                target = of(next, plain);
                done = 0;
            } else {
                done = Math.min(1, done + dt / EASE);
            }
            float w = DrcExtend.ease(done);
            for (int i = 0; i < 6; i++) now[i] = done < 1 ? DrcExtend.lerp(from[i], target[i], w) : target[i];
        }
    }
}
