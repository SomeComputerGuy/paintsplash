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
            Map.entry("res_scale", 100), Map.entry("res_scale_drc", 100), Map.entry("dyn_res_min", 0),
            Map.entry("tv_aspect", 0), Map.entry("drc_shape", DrcShape.FIT), Map.entry("title_once", 0),
            Map.entry("cut_top", false), Map.entry("both_below", false),
            Map.entry("bloom_strength", 100), Map.entry("sharpening", 0), Map.entry("saturation", 100), Map.entry("brightness", 100), Map.entry("contrast", 100), Map.entry("gamma", 100), Map.entry("edge_smoothing", 1), Map.entry("smaa", 0), Map.entry("fsr", 0), Map.entry("depth_of_field", 1),
            Map.entry("shadows", 2), Map.entry("sharp_shadows", 0), Map.entry("hdr_white", 0), Map.entry("aniso", 0),
            Map.entry(FrameRate.KEY_60, false), Map.entry("fps_generated", false), Map.entry("fg_enabled", false), Map.entry("frame_rate", FrameRate.OFF),
            Map.entry("auto_state", 0), Map.entry("surround_sound", 0), Map.entry("leave_state", false), Map.entry("perf_hud", false), Map.entry("slow_hint", false),
            Map.entry("challenges", 0), Map.entry("challenge_enemy_dmg", 0), Map.entry("challenge_enemy_hp", 0),
            Map.entry("challenge_boss_paint", 0), Map.entry("challenge_battle_sets", 0), Map.entry("challenge_unpainted", 0),
            Map.entry("challenge_thing_paint", 0), Map.entry("challenge_sleep_hammer", 0), Map.entry("challenge_kamek_hide", 0),
            Map.entry("challenge_kamek_purple", 0), Map.entry("challenge_fewer_1up", 0), Map.entry("challenge_no_roshambo_coins", 0),
            Map.entry("challenge_faster", 0), Map.entry("challenge_feints", 0), Map.entry("challenge_unblockable", 0),
            Map.entry("challenge_ambushes", 0), Map.entry("challenge_hp_drain", 0), Map.entry("challenge_defeat_coins", 0), Map.entry("cheat_one_hit", 0),
            Map.entry("cheats", 0), Map.entry("cheat_coins", 0), Map.entry("cheat_paint", 0),
            Map.entry("cheat_shop", 0), Map.entry("cheat_stock", 0), Map.entry("cheat_scraps", 1), Map.entry("cheat_card_slots", 1),
            Map.entry("cheat_cards", 0), Map.entry("cheat_things", 0), Map.entry("cheat_kamek", 0),
            Map.entry("cheat_spin", 0), Map.entry("cheat_strike", 0), Map.entry("cheat_hearts", 0),
            Map.entry("cheat_mushrooms", 0), Map.entry("cheat_hp", 0), Map.entry("cheat_keep", 0),
            Map.entry("cheat_replicas", 0), Map.entry("cheat_copies", 0), Map.entry("cheat_spin_things", 0),
            Map.entry("cheat_attack", 0), Map.entry("cheat_block", 0),
            Map.entry("cheat_level_damage", 0), Map.entry("cheat_no_oneshot", 0),
            Map.entry("cheat_boss_partners", 0), Map.entry("cheat_partner_dmg", 0), Map.entry("cheat_boss_spin", 0),
            Map.entry("cheat_level_paint", 0), Map.entry("cheat_fast_mario", 0), Map.entry("cheat_flee", 0), Map.entry("cheat_leave_level", 0),
            Map.entry("unused_cards", 0), Map.entry("card_upgrades", 0), Map.entry("bonus_cards", 0), Map.entry("card_piles", 0), Map.entry("intro_skip", 0), Map.entry("skip_opening", 0), Map.entry("shuffle_cards", 0), Map.entry("instant_text", 0), Map.entry("talk_on", 0),
            Map.entry("auto_flick", 0), Map.entry("fast_cards", 0), Map.entry("battle_speed", 1), Map.entry("hp_bars", 0), Map.entry("show_damage", 0), Map.entry("show_stats", 0), Map.entry("fast_shaders", 0), Map.entry("extra_thread", false));

    static final Map<String, String> ENV = Map.of("PAINTSPLASH_FPS_GENERATED", "0", "PAINTSPLASH_RECORD_THREAD", "0", "PAINTSPLASH_EXTRA_THREAD", "0", "PAINTSPLASH_HDR", "0",
            "PAINTSPLASH_AUDIO_LOW_LATENCY", "0", "PAINTSPLASH_SKIP_FADE", "0", "PAINTSPLASH_FAST_SHADERS", "0");

    @SuppressWarnings("unchecked")
    static <T> T used(String key, T own) { return MainActivity.safeStart && STOCK.containsKey(key) ? (T) STOCK.get(key) : own; }

    static void option(String key, int own) { Native.setOption(key, used(key, own)); }
}
