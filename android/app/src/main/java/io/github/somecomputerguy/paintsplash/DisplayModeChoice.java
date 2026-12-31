// SPDX-License-Identifier: MPL-2.0
package io.github.somecomputerguy.paintsplash;

final class DisplayModeChoice {
    private DisplayModeChoice() {}

    static int pick(int[][] modes, int width, int height, int hz) {
        if (modes == null || hz <= 0 || (hz <= 60 && hz != 40)) return 0;
        int best = 0, bestRate = Integer.MAX_VALUE;
        for (int[] m : modes) {
            if (m.length < 4 || m[1] != width || m[2] != height) continue;
            if (m[3] >= hz - 1 && m[3] < bestRate && (hz > 60 || multipleOf(m[3], hz))) { best = m[0]; bestRate = m[3]; }
        }
        if (hz % 90 == 0 && !multipleOf(bestRate, hz)) {
            int even = 0, evenRate = Integer.MAX_VALUE;
            for (int[] m : modes) {
                if (m.length < 4 || m[1] != width || m[2] != height) continue;
                if (m[3] >= hz - 1 && m[3] < evenRate && multipleOf(m[3], hz)) { even = m[0]; evenRate = m[3]; }
            }
            if (even != 0) return even;
        }
        if (hz < 60 && bestRate <= 61) {
            int above = 0, aboveRate = Integer.MAX_VALUE;
            for (int[] m : modes) {
                if (m.length < 4 || m[1] != width || m[2] != height) continue;
                if (m[3] > 61 && m[3] < aboveRate && multipleOf(m[3], hz)) { above = m[0]; aboveRate = m[3]; }
            }
            if (above != 0) return above;
        }
        return best;
    }

    static boolean multipleOf(int rate, int hz) {
        int r = rate % hz;
        return r <= 1 || r >= hz - 1;
    }
}
