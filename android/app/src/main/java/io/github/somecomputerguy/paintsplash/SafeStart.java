package io.github.somecomputerguy.paintsplash;

import android.content.Intent;

import java.util.Map;

final class SafeStart {
    private SafeStart() {}

    static final String ENTRY = "io.github.somecomputerguy.paintsplash.SafeMode";

    static boolean asked(Intent i) {
        return i != null && i.getComponent() != null && ENTRY.equals(i.getComponent().getClassName()) && (i.getFlags() & Intent.FLAG_ACTIVITY_LAUNCHED_FROM_HISTORY) == 0;
    }

    static final Map<String, Object> STOCK = Map.ofEntries(
            Map.entry("res_scale", 100), Map.entry("output_res", 0), Map.entry("res_scale_drc", 100), Map.entry("dyn_res_min", 0),
            Map.entry("tv_aspect", 0), Map.entry("drc_shape", DrcShape.FIT), Map.entry("title_once", 0),
            Map.entry("cut_top", false), Map.entry("both_below", false),
            Map.entry("bloom_strength", 100), Map.entry("edge_smoothing", 1), Map.entry("depth_of_field", 1),
            Map.entry("shadows", 2), Map.entry("aniso", 0),
            Map.entry(FrameRate.KEY_60, false), Map.entry("fps_generated", false), Map.entry("fg_enabled", false), Map.entry("frame_rate", FrameRate.OFF),
            Map.entry("auto_state", 0), Map.entry("leave_state", false), Map.entry("perf_hud", false), Map.entry("cheats", 0),
            Map.entry("unused_cards", 0), Map.entry("card_upgrades", 0), Map.entry("intro_skip", 0), Map.entry("instant_text", 0), Map.entry("fast_shaders", 0));

    static final Map<String, String> ENV = Map.of("PAINTSPLASH_FPS_GENERATED", "0", "PAINTSPLASH_RECORD_THREAD", "0", "PAINTSPLASH_AUDIO_LOW_LATENCY", "0",
            "PAINTSPLASH_SKIP_FADE", "0", "PAINTSPLASH_FAST_SHADERS", "0");

    @SuppressWarnings("unchecked")
    static <T> T used(String key, T own) { return MainActivity.safeStart && STOCK.containsKey(key) ? (T) STOCK.get(key) : own; }

    static void option(String key, int own) { Native.setOption(key, used(key, own)); }
}
