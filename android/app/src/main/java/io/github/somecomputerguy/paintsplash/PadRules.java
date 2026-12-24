package io.github.somecomputerguy.paintsplash;

final class PadRules {
    static final int GAME = 0, SETTINGS = 1, GAME_MENU = 2;

    private PadRules() {}

    static int start(boolean held) { return held ? SETTINGS : GAME; }

    static int select(boolean held) { return held ? SETTINGS : GAME_MENU; }

    static String[] names(MainActivity a) {
        String[] n = a.getResources().getStringArray(R.array.wiiu_buttons);
        String menu = a.getString(R.string.drc_open_menu);
        if (a.easyButtons()) {
            n[8] = n[9];
            n[9] = a.getString(R.string.menu_button_settings);
            n[13] += " (" + menu + ")";
        } else {
            n[8] = menu;
        }
        return n;
    }
}
