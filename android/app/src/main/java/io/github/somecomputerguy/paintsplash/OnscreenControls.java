package io.github.somecomputerguy.paintsplash;

import android.content.SharedPreferences;

final class OnscreenControls {
    private OnscreenControls() {}

    static final int ALWAYS = 0, UNTIL_TOUCHED = 1, NEVER = 2;

    static int mode(SharedPreferences p, boolean tv) { return p.getInt("onscreen_mode", tv ? NEVER : UNTIL_TOUCHED); }

    static boolean enabled(SharedPreferences p, boolean tv) { return mode(p, tv) != NEVER; }

    static boolean visible(SharedPreferences p, boolean tv, boolean autoHidden) {
        return enabled(p, tv) && !autoHidden;
    }

    static void setMode(SharedPreferences p, int mode) {
        p.edit().putInt("onscreen_mode", mode).apply();
    }
}
