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

    static boolean enabled(SharedPreferences p, boolean tv) {
        if (p.contains("onscreen_controls")) return p.getBoolean("onscreen_controls", !tv);
        return !tv && !(p.getBoolean("osd_builtin_off", false) && builtInController());
    }

    static boolean visible(SharedPreferences p, boolean tv, boolean autoHidden) {
        return enabled(p, tv) && !autoHidden;
    }

    static void setBuiltInOff(SharedPreferences p, boolean on) {
        SharedPreferences.Editor e = p.edit().putBoolean("osd_builtin_off", on);
        if (on && p.getBoolean("onscreen_controls", false) && builtInController()) e.remove("onscreen_controls");
        e.apply();
    }
}
