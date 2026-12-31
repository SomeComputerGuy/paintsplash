package io.github.somecomputerguy.paintsplash;

import android.content.SharedPreferences;

import java.util.Map;

final class Profiles {
    private Profiles() {}

    static final String KEY = "profile", OWN = "profile_custom", OWN_90 = "profile_custom_90", OWN_120 = "profile_custom_120", OWN_60 = "profile_custom_60", OWN_FPS = "profile_custom_fps", NEW_LOOK = "new_look";
    static final int CUSTOM = 0, AYN_THOR = 1, SHIELD_PRO = 2, PIXEL_PRO = 3, PIXEL_BASE = 4, ORANGE_PI = 5, COUNT = 6;

    static final Object[][] THOR = {
            {"res_scale", "1.5"}, {"res_scale_drc", "auto"}, {"dyn_res_min", 0},
            {"edge_smoothing", false}, {"depth_of_field", true}, {"shadows", 2}, {"bloom_strength", 100}, {"aniso", true}, {"fast_shaders", true},
            {"fps_generated", true}, {"fg_enabled", false}, {"fg_flow_scale", "1"},
            {"drc_shape", DrcShape.EXTEND}, {"cut_top", true}, {"tv_aspect", 0},
            {LevelHud.MAP, true},
            {"screen_orientation", MenuRules.ORIENT_LANDSCAPE},
    };

    static final Object[][] SHIELD = {
            {"res_scale", "1"}, {"res_scale_drc", "auto"}, {"dyn_res_min", 0},
            {"edge_smoothing", false}, {"depth_of_field", true}, {"shadows", 2}, {"bloom_strength", 100}, {"aniso", true}, {"fast_shaders", false},
            {"fps_generated", true}, {"fg_enabled", false},
    };

    static final Object[][] PRO = {
            {"res_scale", "2"}, {"res_scale_drc", "auto"}, {"dyn_res_min", 0},
            {"edge_smoothing", false}, {"depth_of_field", true}, {"shadows", 2}, {"bloom_strength", 100}, {"aniso", true}, {"fast_shaders", true},
            {"fps_generated", true}, {"fg_enabled", false},
    };

    static final Object[][] PIXEL = {
            {"res_scale", "1.5"}, {"res_scale_drc", "auto"}, {"dyn_res_min", 0},
            {"edge_smoothing", false}, {"depth_of_field", true}, {"shadows", 2}, {"bloom_strength", 100}, {"aniso", true}, {"fast_shaders", true},
            {FrameRate.KEY_120, true}, {"fps_generated", true}, {"fg_enabled", false},
    };

    static final Object[][] ORANGE = {
            {"res_scale", "1"}, {"res_scale_drc", "1"}, {"dyn_res_min", 0},
            {"edge_smoothing", false}, {"depth_of_field", false}, {"shadows", 0}, {"bloom_strength", 100}, {"aniso", false}, {"fast_shaders", true},
            {"fps_generated", false}, {"fg_enabled", false}, {"tv_aspect", 0},
    };

    static Object fallback(String key, java.util.function.ToIntFunction<String> live) {
        switch (key) {
            case "res_scale": case "res_scale_drc": return "auto";
            case "fg_flow_scale": return "0.5";
            case "bloom_strength": case "shadows": return live.applyAsInt(key);
            case "edge_smoothing": case "depth_of_field": case "aniso": case "fast_shaders": return live.applyAsInt(key) != 0;
            case LevelHud.MAP: case "cut_top": return true;
            case "fps_generated": case "fg_enabled": return false;
            case "drc_shape": return DrcShape.DEFAULT;
            case "screen_orientation": return -1;
            default: return 0;
        }
    }

    static String pack(Map<String, ?> prefs, java.util.function.ToIntFunction<String> live) {
        StringBuilder s = new StringBuilder();
        for (Object[] kv : THOR) {
            Object v = prefs.get(kv[0]);
            s.append(kv[0]).append('=').append(v != null && v.getClass() == kv[1].getClass() ? v : fallback((String) kv[0], live)).append('\n');
        }
        return s.toString();
    }

    static Object[][] unpack(String saved) {
        java.util.List<Object[]> out = new java.util.ArrayList<>();
        for (Object[] kv : THOR) {
            boolean found = false;
            for (String line : saved.split("\n")) {
                if (!line.startsWith(kv[0] + "=")) continue;
                String v = line.substring(((String) kv[0]).length() + 1);
                try {
                    out.add(new Object[] {kv[0], kv[1] instanceof String ? v : kv[1] instanceof Boolean ? (Object) Boolean.parseBoolean(v) : (Object) Integer.parseInt(v)});
                    found = true;
                } catch (NumberFormatException ignored) {
                }
                break;
            }
            if (!found && "fast_shaders".equals(kv[0])) out.add(new Object[] {"fast_shaders", false});
        }
        return out.toArray(new Object[0][]);
    }

    static boolean sets(Object[][] values, String key) {
        for (Object[] kv : values) if (kv[0].equals(key)) return true;
        return false;
    }

    static Object[][] values(int profile) {
        switch (profile) {
            case AYN_THOR: return THOR;
            case SHIELD_PRO: return SHIELD;
            case PIXEL_PRO: return PRO;
            case PIXEL_BASE: return PIXEL;
            case ORANGE_PI: return ORANGE;
            default: return new Object[0][];
        }
    }

    static boolean fast(int profile) {
        for (Object[] kv : values(profile)) if (kv[0].equals(FrameRate.KEY_120)) return (Boolean) kv[1];
        return false;
    }

    static boolean thor(String manufacturer, String model) {
        return "AYN".equalsIgnoreCase(manufacturer) && model != null && model.toLowerCase(java.util.Locale.ROOT).contains("thor");
    }

    static int made(String manufacturer, String model, String device) {
        if (thor(manufacturer, model)) return AYN_THOR;
        if ("NVIDIA".equalsIgnoreCase(manufacturer) && "mdarcy".equals(device)) return SHIELD_PRO;
        if (!"Google".equalsIgnoreCase(manufacturer) || model == null) return CUSTOM;
        return model.matches("Pixel 1[01] Pro( XL| Fold)?") ? PIXEL_PRO : model.matches("Pixel 1[01]") ? PIXEL_BASE : CUSTOM;
    }

    static int thisDevice() { return made(android.os.Build.MANUFACTURER, android.os.Build.MODEL, android.os.Build.DEVICE); }

    static int current(Map<String, ?> prefs, int device) {
        Object v = prefs.get(KEY);
        return v instanceof Integer && (Integer) v >= 0 && (Integer) v < COUNT ? (Integer) v : device;
    }

    /** the default of an option: what the profile in use gives it, with Custom that of this device's own profile */
    @SuppressWarnings("unchecked")
    static <T> T usual(int profile, int device, String key, T plain) {
        for (Object[] kv : values(profile == CUSTOM ? device : profile)) if (kv[0].equals(key)) return (T) kv[1];
        return plain;
    }

    static <T> T usual(SharedPreferences p, String key, T plain) { return usual(current(p), thisDevice(), key, plain); }

    static int current(SharedPreferences p) { return current(p.getAll(), thisDevice()); }

    static int afterChange(int profile, String key, Object value) {
        for (Object[] kv : values(profile))
            if (kv[0].equals(key)) return kv[1].equals(value) ? profile : CUSTOM;
        if ((FrameRate.KEY_90.equals(key) || FrameRate.KEY_120.equals(key) || FrameRate.KEY_60.equals(key)) && Boolean.TRUE.equals(value)) return CUSTOM;
        return profile;
    }

    static void write(SharedPreferences.Editor e, int profile) {
        for (Object[] kv : values(profile)) put(e, kv);
        e.putInt(KEY, profile);
    }

    private static void put(SharedPreferences.Editor e, Object[] kv) {
        String k = (String) kv[0];
        Object v = kv[1];
        if (v instanceof String) e.putString(k, (String) v);
        else if (v instanceof Boolean) e.putBoolean(k, (Boolean) v);
        else e.putInt(k, (Integer) v);
    }

    static boolean firstStart(SharedPreferences p, boolean existing) {
        boolean known = p.contains(KEY);
        if (known && current(p) == AYN_THOR && !p.contains("fg_flow_scale")) p.edit().putString("fg_flow_scale", "1").commit();
        if (known && p.contains(NEW_LOOK)) return false;
        int profile = existing ? CUSTOM : thisDevice();
        SharedPreferences.Editor e = p.edit();
        if (!known) write(e, profile);
        if (existing && !p.contains(NEW_LOOK)) e.putInt("drc_shape", DrcShape.EXTEND).putBoolean(LevelHud.MAP, true);
        e.putBoolean(NEW_LOOK, true).commit();
        return !known && profile != CUSTOM;
    }

    static void watch(SharedPreferences p, String key) {
        if (key == null || key.equals(KEY)) return;
        int now = current(p);
        Object v = p.getAll().get(key);
        int next = afterChange(now, key, v);
        if (next != now) p.edit().putInt(KEY, next).apply();
        else if (now != CUSTOM && p.contains(OWN) && sets(THOR, key) && !sets(values(now), key))
            p.edit().putString(OWN, p.getString(OWN, "").replaceFirst("(?m)^" + key + "=.*\n", "") + key + '=' + (v != null ? v : fallback(key, k -> 0)) + '\n').apply();
    }

    static final String[] COSTLY = {"res_scale", "res_scale_drc", "dyn_res_min", "fps_generated", FrameRate.KEY_90, FrameRate.KEY_120, FrameRate.KEY_60, FrameRate.KEY_FPS, "fg_enabled", "fg_multiplier", "fg_quality", "fg_flow_scale"};

    static void resetPicture(SharedPreferences p, int device) {
        java.util.List<String> costly = java.util.Arrays.asList(COSTLY);
        int now = current(p.getAll(), device);
        SharedPreferences.Editor e = p.edit().remove(OWN_90).remove(OWN_120).remove(OWN_60).remove(FrontMark.ENDS);
        for (String k : COSTLY) e.remove(k);
        Map<String, Object> start = new java.util.HashMap<>();
        for (Object[] kv : values(device)) if (costly.contains(kv[0])) {
            put(e, kv);
            start.put((String) kv[0], kv[1]);
        }
        if (now != device) e.putInt(KEY, CUSTOM);
        if (p.contains(OWN)) {
            StringBuilder own = new StringBuilder();
            for (Object[] kv : unpack(p.getString(OWN, ""))) {
                String k = (String) kv[0];
                boolean reset = costly.contains(k);
                own.append(k).append('=').append(!reset ? kv[1] : start.containsKey(k) ? start.get(k) : fallback(k, x -> 0)).append('\n');
                if (reset || now == CUSTOM || now == device) continue;  // the profile of another device goes: the own settings are back
                if (k.equals("screen_orientation") && (Integer) kv[1] < 0) e.remove(k);
                else put(e, kv);
            }
            e.putString(OWN, own.toString());
        }
        e.commit();
    }

    static void apply(MainActivity a, int profile) {
        SharedPreferences.Editor e = a.prefs.edit().putInt(KEY, profile);
        boolean keep = current(a.prefs) == CUSTOM || !a.prefs.contains(OWN);
        if (keep)
            e.putString(OWN, pack(a.prefs.getAll(), Native::getOption)).putBoolean(OWN_120, a.prefs.getBoolean(FrameRate.KEY_120, false)).putBoolean(OWN_90, a.prefs.getBoolean(FrameRate.KEY_90, false))
                    .putBoolean(OWN_60, a.prefs.getBoolean(FrameRate.KEY_60, false)).putInt(OWN_FPS, a.prefs.getInt(FrameRate.KEY_FPS, 60));
        if (profile != CUSTOM) e.putBoolean(FrameRate.KEY_120, fast(profile)).putBoolean(FrameRate.KEY_90, false);
        else if (!keep) e.putBoolean(FrameRate.KEY_120, a.prefs.getBoolean(OWN_120, false)).putBoolean(FrameRate.KEY_90, a.prefs.getBoolean(OWN_90, false));
        final int nativeFps = profile == CUSTOM && a.prefs.getBoolean(keep ? FrameRate.KEY_60 : OWN_60, false) ? a.prefs.getInt(keep ? FrameRate.KEY_FPS : OWN_FPS, 60) : 30;
        e.apply();
        a.setNativeFps(nativeFps);
        Map<String, Object[]> to = new java.util.LinkedHashMap<>();
        if (!keep) for (Object[] kv : unpack(a.prefs.getString(OWN, ""))) to.put((String) kv[0], kv);
        for (Object[] kv : values(profile)) to.put((String) kv[0], kv);
        for (Object[] kv : to.values()) {
            Object v = kv[1];
            switch ((String) kv[0]) {
                case "res_scale": a.setResolution(Math.max(0, java.util.Arrays.asList(MainActivity.RES_SCALES).indexOf(v))); break;
                case "res_scale_drc": a.setDrcResolution(Math.max(0, java.util.Arrays.asList(MainActivity.RES_SCALES).indexOf(v))); break;
                case "dyn_res_min": a.setDynRes((Integer) v > 0); break;
                case "bloom_strength": a.setBloom((Integer) v); break;
                case "shadows": a.setShadows((Integer) v); break;
                case FrameRate.KEY_120: break;
                case "fps_generated": a.setFpsGenerated((Boolean) v); break;
                case "fg_enabled":
                    if ((Boolean) v && a.hasFrameGenDll()) a.enableFrameGen(null);
                    else if (a.prefs.getBoolean("fg_enabled", false)) a.setFrameGen("fg_enabled", false);
                    break;
                case "fg_flow_scale": a.setFrameGenFlow((String) v); break;
                case "drc_shape": a.setDrcShape((Integer) v); break;
                case LevelHud.MAP: a.setLevelMap((String) kv[0], (Boolean) v); break;
                case "cut_top": a.setCutTop((Boolean) v); break;
                case "tv_aspect": a.setTvAspect((Integer) v); break;
                case "screen_orientation":
                    if ((Integer) v >= 0) a.setScreenOrientation((Integer) v);
                    else {
                        a.prefs.edit().remove("screen_orientation").apply();
                        MainActivity.applyOrientation(a, a.prefs);
                    }
                    break;
                default: a.setBool((String) kv[0], (Boolean) v);
            }
        }
        a.menuPace();
    }
}
