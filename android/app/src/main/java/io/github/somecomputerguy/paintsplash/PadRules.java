package io.github.somecomputerguy.paintsplash;

final class PadRules {
    static final int GAME = 0, SETTINGS = 1, GAME_MENU = 2;

    private PadRules() {}

    static int start(boolean held) { return held ? SETTINGS : GAME; }

    static int select(boolean held) { return held ? SETTINGS : GAME_MENU; }

    static String[] names(MainActivity a) {
        String[] n = a.getResources().getStringArray(R.array.wiiu_buttons);
        n[8] = a.getString(R.string.drc_open_menu);
        return n;
    }
}
