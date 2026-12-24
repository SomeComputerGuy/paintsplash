package io.github.somecomputerguy.paintsplash;

import android.app.ActivityManager;
import android.content.Context;
import android.content.SharedPreferences;

final class GraphicsPresets {
    // pref "preset_state": unset before the first start of a version with presets; "guess" = the
    // starting values were set; "reset" = as unset, after Reset all settings; "existing" = an installation from before (settings kept)
    static final String STATE = "preset_state";

    static final String RESET = "reset";

    private GraphicsPresets() {}

    private static boolean started(SharedPreferences p) { return p.contains(STATE) && !RESET.equals(p.getString(STATE, null)); }

    static boolean existing(SharedPreferences p, boolean game) { return started(p) || (game && !p.contains(STATE)); }

    static void firstStart(SharedPreferences p, boolean existing) {
        if (started(p)) return;
        SharedPreferences.Editor e = p.edit().putString(STATE, existing ? "existing" : "guess");
        if (!existing) e.putBoolean("aniso", true);
        e.commit();
    }

    static long ramMb(Context c) {
        ActivityManager am = (ActivityManager) c.getSystemService(Context.ACTIVITY_SERVICE);
        if (am == null) return 0;
        ActivityManager.MemoryInfo mi = new ActivityManager.MemoryInfo();
        am.getMemoryInfo(mi);
        return mi.totalMem >> 20;
    }
}
