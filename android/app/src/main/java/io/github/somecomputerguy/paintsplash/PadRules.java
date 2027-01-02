package io.github.somecomputerguy.paintsplash;

final class PadRules {
    static final int GAME = 0, SETTINGS = 1, GAME_MENU = 2;

    private PadRules() {}

    static int start(boolean held) { return held ? SETTINGS : GAME; }

    static int select(boolean held) { return held ? SETTINGS : GAME_MENU; }

    static String[] names(MainActivity a) { return names(a, a.easyButtons()); }

    static String[] names(MainActivity a, boolean easy) {
        String[] n = a.getResources().getStringArray(R.array.wiiu_buttons);
        String menu = a.getString(R.string.drc_open_menu);
        if (easy) {
            n[8] = n[9];
            n[9] = a.getString(R.string.menu_button_settings);
            n[13] += " (" + menu + ")";
        } else {
            n[8] = menu;
        }
        if (a.levelMapApplies() && LevelHud.on(a.prefs)) n[4] += " (" + a.getString(R.string.opt_level_map) + ")";
        n = java.util.Arrays.copyOf(n, InputMapper.SLOTS);
        String[] ways = {"↑", "↓", "←", "→"};
        for (int i = 0; i < 4; i++) {
            n[InputMapper.LEFT_UP + i] = a.getString(R.string.left_stick_way, ways[i]);
            n[InputMapper.RIGHT_UP + i] = a.getString(R.string.right_stick_way, ways[i]);
        }
        int[] actions = {R.string.act_save_state, R.string.act_load_state, R.string.act_mute, R.string.act_fast, R.string.opt_perf};
        for (int i = 0; i < actions.length; i++) n[InputMapper.SAVE_STATE + i] = a.getString(actions[i]);
        return n;
    }
}
