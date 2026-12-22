package io.github.somecomputerguy.paintsplash;

final class PadRules {
    static final int GAME = 0, SETTINGS = 1, SWAP = 2, NOTHING = 3;

    private PadRules() {}

    static int start(boolean held) { return held ? SETTINGS : GAME; }

    static int select(boolean oneDisplay, boolean unassigned) {
        return !unassigned ? GAME : oneDisplay ? SWAP : NOTHING;
    }

    static String[] names(MainActivity a) {
        String[] n = a.getResources().getStringArray(R.array.wiiu_buttons);
        if (a.oneDisplay()) n[8] = a.getString(a.wholeGame() ? R.string.drc_open_menu : R.string.btn_swap_pictures);
        return n;
    }
}
