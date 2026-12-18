package io.github.somecomputerguy.paintsplash;

import android.content.SharedPreferences;
import android.view.InputDevice;

final class OnscreenControls {
    private OnscreenControls() {}

    static boolean builtIn(InputDevice d) {
        if (d == null || d.isVirtual()) return false;
        return InputMapper.odinThor(d)
                || (d.getSources() & InputDevice.SOURCE_GAMEPAD) == InputDevice.SOURCE_GAMEPAD && !d.isExternal();
    }

    static boolean builtInController() {
        for (int id : InputDevice.getDeviceIds())
            if (builtIn(InputDevice.getDevice(id))) return true;
        return false;
    }

    static final int ALWAYS = 0, UNTIL_TOUCHED = 1, NEVER = 2;

    static int mode(java.util.Map<String, ?> p, boolean tv, boolean builtIn) {
        Object m = p.get("onscreen_mode");
        if (m instanceof Integer) return (Integer) m;
        Object on = p.get("onscreen_controls");
        boolean enabled = on instanceof Boolean ? (Boolean) on : !tv && !(Boolean.TRUE.equals(p.get("osd_builtin_off")) && builtIn);
        if (!enabled) return NEVER;
        return Boolean.FALSE.equals(p.get("auto_hide")) ? ALWAYS : UNTIL_TOUCHED;
    }

    static int mode(SharedPreferences p, boolean tv) { return mode(p.getAll(), tv, builtInController()); }

    static boolean enabled(SharedPreferences p, boolean tv) { return mode(p, tv) != NEVER; }

    static boolean visible(SharedPreferences p, boolean tv, boolean autoHidden) {
        return enabled(p, tv) && !autoHidden;
    }

    static void setMode(SharedPreferences p, int mode) {
        p.edit().putInt("onscreen_mode", mode).remove("onscreen_controls").remove("osd_builtin_off").remove("auto_hide").apply();
    }
}
