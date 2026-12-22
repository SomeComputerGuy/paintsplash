package io.github.somecomputerguy.paintsplash;

import android.content.SharedPreferences;

import java.util.Map;

final class Profiles {
    private Profiles() {}

    static final String KEY = "profile";
    static final int CUSTOM = 0, AYN_THOR = 1, COUNT = 2;

    static final Object[][] THOR = {
            {"res_scale", "1.5"}, {"res_scale_drc", "auto"}, {"upscale", 1}, {"dyn_res_min", 0}, {"display_res", MainActivity.DISPLAY_RES_FULL},
            {"ao_mode", 2}, {"ao_hires", true}, {"distant_shadows", true}, {"bloom_strength", 100}, {"aniso", true}, {"area_blur", true},
            {"fps_generated", true}, {"fg_enabled", false},
            {"drc_second_display", true}, {"second_display_game", false}, {"drc_shape", DrcShape.EXTEND}, {"tv_aspect", 0},
            {"render_aspect", 0}, {"screen_orientation", MenuRules.ORIENT_LANDSCAPE}, {"menu_screen", 1},
    };

    static Object[][] values(int profile) { return profile == AYN_THOR ? THOR : new Object[0][]; }

    static boolean thor(String manufacturer, String model) {
        return "AYN".equalsIgnoreCase(manufacturer) && model != null && model.toLowerCase(java.util.Locale.ROOT).contains("thor");
    }

    static boolean thisDevice() { return thor(android.os.Build.MANUFACTURER, android.os.Build.MODEL); }

    static int byDefault(boolean thor) { return thor ? AYN_THOR : CUSTOM; }

    static int current(Map<String, ?> prefs, boolean thor) {
        Object v = prefs.get(KEY);
        return v instanceof Integer && (Integer) v >= 0 && (Integer) v < COUNT ? (Integer) v : byDefault(thor);
    }

    static int current(SharedPreferences p) { return current(p.getAll(), thisDevice()); }

    static int afterChange(int profile, String key, Object value) {
        for (Object[] kv : values(profile))
            if (kv[0].equals(key)) return kv[1].equals(value) ? profile : CUSTOM;
        return profile;
    }

    static void write(SharedPreferences.Editor e, int profile) {
        for (Object[] kv : values(profile)) {
            String k = (String) kv[0];
            Object v = kv[1];
            if (v instanceof String) e.putString(k, (String) v);
            else if (v instanceof Boolean) e.putBoolean(k, (Boolean) v);
            else e.putInt(k, (Integer) v);
        }
        e.putInt(KEY, profile);
    }

    static boolean firstStart(SharedPreferences p, boolean existing) {
        if (p.contains(KEY)) return false;
        int profile = existing ? CUSTOM : byDefault(thisDevice());
        SharedPreferences.Editor e = p.edit();
        write(e, profile);
        if (existing && !p.contains("drc_shape")) e.putInt("drc_shape", DrcShape.FIT);
        e.commit();
        return profile != CUSTOM;
    }

    static void watch(SharedPreferences p, String key) {
        if (key == null || key.equals(KEY)) return;
        int now = current(p);
        int next = afterChange(now, key, p.getAll().get(key));
        if (next != now) p.edit().putInt(KEY, next).apply();
    }

    static void apply(MainActivity a, int profile) {
        a.prefs.edit().putInt(KEY, profile).apply();
        for (Object[] kv : values(profile)) {
            Object v = kv[1];
            switch ((String) kv[0]) {
                case "res_scale": a.setResolution(java.util.Arrays.asList(MainActivity.RES_SCALES).indexOf(v)); break;
                case "res_scale_drc": a.setDrcResolution(java.util.Arrays.asList(MainActivity.RES_SCALES).indexOf(v)); break;
                case "upscale": a.setUpscale((Integer) v); break;
                case "dyn_res_min": a.setDynResMin(0); break;
                case "display_res": a.setDisplayRes((Integer) v); break;
                case "ao_mode": a.setAo((Integer) v); break;
                case "bloom_strength": a.setBloom((Integer) v); break;
                case "fps_generated": a.setFpsGenerated((Boolean) v); break;
                case "fg_enabled": if (a.prefs.getBoolean("fg_enabled", false) != (Boolean) v) a.setFrameGen("fg_enabled", (Boolean) v); break;
                case "drc_second_display": if ((Boolean) v) a.setDrcOnSecondDisplay(true); break;
                case "second_display_game": break;
                case "drc_shape": a.setDrcShape((Integer) v); break;
                case "tv_aspect": a.setTvAspect((Integer) v); break;
                case "render_aspect": a.setRenderAspect((Integer) v); break;
                case "screen_orientation": a.setScreenOrientation((Integer) v); break;
                case "menu_screen": a.setMenuScreen((Integer) v); break;
                default: a.setBool((String) kv[0], (Boolean) v);
            }
        }
        a.menuPace();
    }
}
