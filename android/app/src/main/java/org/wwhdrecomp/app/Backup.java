package org.wwhdrecomp.app;

import android.content.ContentResolver;
import android.content.SharedPreferences;
import android.net.Uri;
import android.system.ErrnoException;
import android.system.Os;
import android.system.OsConstants;

import java.io.File;
import java.io.FileDescriptor;
import java.io.FileInputStream;
import java.io.FileOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.io.OutputStream;
import java.text.SimpleDateFormat;
import java.util.ArrayList;
import java.util.Date;
import java.util.LinkedHashMap;
import java.util.List;
import java.util.Locale;
import java.util.Map;
import java.util.regex.Pattern;
import java.util.zip.ZipEntry;
import java.util.zip.ZipInputStream;
import java.util.zip.ZipOutputStream;

/**
 * Export of the game save (files/save: user/ and common/) and the save states (files/states/slotN.bin
 * + .png) into one zip file, and import from that zip or from the files themselves (Storage Access
 * Framework: files only, see export).
 * Runs on a background thread; callers show progress.
 */
final class Backup {
    private Backup() {}

    static final Pattern STATE_FILE = Pattern.compile("slot[1-5]\\.(bin|png)");
    static final String KEY_TYPES = "|b:achievement_each_file|i:achievement_filter|b:achievement_link|b:achievement_popup|i:achievement_scope|b:achievement_sound|i:achievement_sound_volume|b:aim_left_stick|b:aniso|b:ao_hires|i:ao_mode|b:area_blur|b:ask_game_at_start|b:asked_notifications|b:auto_hide|i:auto_state|b:auto_stow|b:bench_slow|i:bloom_strength|i:button_ring|b:cam_stick_pitch|i:chart_marks|i:chart_pictures|i:cheat_moon_fly|b:cheat_moon_jump|i:cheat_moon_rise|b:conduct_pads|b:context_buttons|b:controls_blind|i:controls_blind_face|i:controls_classic_face|b:controls_filled|b:controls_grid|s:controls_layout|s:controls_layout_blind|s:controls_layout_flex|f:controls_opacity|f:controls_scale|b:controls_show_sticks|i:controls_style|i:controls_tv_backdrop|l:crash_seen_ms|b:developer|i:display_res|b:distant_shadows|b:drc_fill|b:drc_second_display|i:dyn_res_min|i:effects_volume|l:exit_seen_ms|b:fg_enabled|s:fg_flow_scale|i:fg_multiplier|b:fg_quality|b:fg_risk_ok|b:fg_ui_detection|b:fps_generated|b:fullmap_deco|i:fullmap_pictures|b:gamepad_sounds|s:gpu_driver|i:grass_distance|b:hearts_combat|i:hit_stop_off|i:interp_fps|i:invert_camera_y_mode|b:item_ring|i:item_ring_pace|b:item_tap|b:item_tap_focus|b:l_drc_pages|s:language|i:layout|b:leave_state|i:link_clothes|i:link_colors_file|b:link_colors_on|b:link_colors_separate|b:link_poses|b:loot_gone|b:loot_pick_button|b:loot_tab|b:loot_test|b:loot_test_outfit|b:loot_test_shield|b:loot_test_unrated|i:loot_test_x|i:loot_test_y|b:loot_world|s:menu_language|b:menu_overlay|b:minigame_touch|b:minimap|i:minimap_arrow_colour|b:minimap_buttons|b:minimap_charts|i:minimap_corner|b:minimap_face|b:minimap_fade|i:minimap_fade_opacity|b:minimap_hd|b:minimap_hidden|i:minimap_mark_size|i:minimap_marks|i:minimap_move_zoom|b:minimap_names|i:minimap_opacity|b:minimap_outline|i:minimap_pictures|b:minimap_round|i:minimap_sea_zoom|i:minimap_size|b:minimap_turn|b:minimap_wind|b:minimap_wind_swipe|f:minimap_x|f:minimap_y|i:mod_camera_speed|b:mod_climb|i:mod_climb_speed|b:mod_ff_cutscenes|b:mod_ff_dialogues|b:mod_jump|b:mod_jump_double|b:mod_jump_noauto|i:mod_leaf_lift_height|b:mod_no_hit_stop|i:mod_run_speed|b:mod_seamless_houses|i:mod_sidle_speed|i:mod_swim_speed|b:mod_text_pauses_off|b:mod_walk_doors_a|b:motion|i:motion_from|i:music_volume|b:onscreen_controls|b:pack_on_|i:packs_active_file|i:packs_auto_file|s:packs_auto_text|i:packs_edit_file|b:packs_per_file|b:packs_per_file_made|i:packs_slots_used|b:pad_asked@|b:pad_auto|b:pad_host|s:pad_letters@|s:pad_map|s:pad_map@|s:pad_name@|s:pad_places@|b:pad_zl_every|b:perf_hud|i:perf_items|f:perf_x|f:perf_y|b:picto_big|b:picto_subject|i:player_model_file|b:postbox_mail|b:postbox_same_day|i:preset_guess|i:progress_filter|b:progress_hud|i:progress_map_kind|i:progress_map_show|i:rando_spoiler_group|b:rando_spoiler_important|i:record_thread|i:render_aspect|s:res_scale|b:ring_baton_button|b:ring_boat_buttons|b:rumble|i:rumble_on|b:rupees_on_change|i:save_name_file|b:save_pages_on|b:second_display_game|i:sing_beat|b:sing_button|i:sing_songs|i:sing_songs_wanted|b:skip_save_message|b:skip_title|i:slot_labels|b:slow_walk|i:slow_walk_share|b:song_list_play|b:song_scene_play|b:start_last_trying|i:start_mode|i:steer_mode|i:steer_resync|b:steer_swing|i:steer_swing_delay|b:stick_follows|i:swipe_boat|f:swipe_speed|b:talk_hold|b:talk_hold_ff|i:touch_camera|i:tv_aspect|i:upscale|b:view_pinch|i:view_zoom|b:vsync|b:warp_test|i:warp_test_auto_secs|i:warp_test_cat|i:warp_test_idx|s:warp_test_pending|i:warp_test_x|i:warp_test_y|b:z_latch|i:zl_after_defeat|b:mod_direct_camera|b:mod_first_person|b:mod_quick_doors|b:mod_fast_scenes|b:mod_song_replay|b:mod_picto_pages|b:mod_leaf_lift|b:mod_walk_doors|b:mod_instant_text|b:mod_run_l3|b:mod_run_l3_hold|b:mod_swim_l3|b:mod_swim_l3_hold|b:mod_climb_l3|b:mod_climb_l3_hold|b:mod_sidle_l3|b:mod_sidle_l3_hold|b:cheat_inf_health|b:cheat_inf_magic|b:cheat_inf_ammo|b:cheat_moon_nofall|b:cheat_moon_anims|b:cheat_inf_rupees|b:cheat_inf_bags|b:cheat_inf_breath|b:cheat_one_hit|b:cheat_fast_push|b:link_colors_on_|b:link_colors_separate_|i:loot_tier_|i:loot_helmet_tier_|i:loot_chest_tier_|i:loot_outfit_tier_|i:loot_shield_tier_|i:loot_sword_file|i:loot_helmet_file|i:loot_chest_file|i:loot_outfit_file|i:loot_shield_file|i:loot_w_|b:loot_broken_|s:loot_quick_|s:loot_sword_|s:loot_helmet_|s:loot_chest_|s:loot_outfit_|s:loot_shield_|s:player_model_|s:save_name_long_|b:start_choice|b:achievement_with_cheats|b:bench_pending|b:bench_fg|b:bench_show|b:bench_wide|b:bench_done|s:bench_stage|i:bench_tier|b:pad_saves_to|b:pad_saves_back|b:pad_touch_buttons|b:pad_sound|i:pad_picture|i:pad_screen_picture|i:rando_game|b:rando_pending|i:rando_remake|b:rando_on|s:preset_state|s:layout_presets|s:original_game_saved|i:save_page|i:save_page_view|i:save_pages_count|b:touch_hints|s:pack_sel_|s:pack_order|b:pack_f1_on_|b:pack_f2_on_|b:pack_f3_on_|s:pack_f1_sel_|s:pack_f2_sel_|s:pack_f3_sel_|s:pack_f1_order|s:pack_f2_order|s:pack_f3_order|i:tour_idx|s:tour_pending|b:starter_done|b:rando_keep_plain|l:trees_from|s:res_scale_drc|b:cs_task_perf|i:save_path|b:decomp_chosen|b:cs_packs_seeded|b:graphic_packs_asked|s:graphic_packs_version|s:graphic_packs_folders|";

    private static boolean deviceOnly(String k) {
        return k.startsWith("pad_token") || k.equals("pad_address") || k.equals("pad_last_tv") || k.equals("crash_shared") || k.equals("touch_hints_seen") || k.startsWith("loot_owned_") || k.startsWith("loot_chests_open_");
    }

    private static final int MAX_ZIP_ENTRIES = 2048;
    private static final long MAX_SAVE_FILE = 16L * 1024 * 1024;
    private static final long MAX_SAVE_TOTAL = 128L * 1024 * 1024;
    private static final long MAX_STATE_FILE = 512L * 1024 * 1024;

    // ------------------------------------------------------------------ export
    /**
     * Writes one zip file (the picked document): save/user/..., save/common/... and states/slotN.bin /
     * .png. One file, not a folder: some devices' folder picker can't choose or make folders (Android
     * 16 with AOSP DocumentsUI), while "save as" works there. The states are stored as they are (already
     * compressed), the save files packed.
     */
    static void export(ContentResolver cr, Uri file, File base, boolean save, boolean states, boolean settings,
                       SharedPreferences prefs) throws IOException {
        try (OutputStream raw = cr.openOutputStream(file, "wt")) {
            if (raw == null) throw new IOException("cannot write " + file);
            ZipOutputStream zip = new ZipOutputStream(raw);
            if (save) {
                zip.setLevel(java.util.zip.Deflater.DEFAULT_COMPRESSION);
                File s = new File(base, "save");
                if (s.isDirectory()) zipTree(zip, s, "save");
            }
            if (states) {
                zip.setLevel(java.util.zip.Deflater.NO_COMPRESSION);
                File[] files = new File(base, "states").listFiles((d, n) -> STATE_FILE.matcher(n).matches());
                if (files != null)
                    for (File f : files) zipFile(zip, f, "states/" + f.getName());
            }
            if (settings && prefs != null) {
                java.util.Properties p = new java.util.Properties();
                for (Map.Entry<String, ?> e : prefs.getAll().entrySet()) {
                    Object v = e.getValue(); String tag = v instanceof String ? "s:" : v instanceof Boolean ? "b:" : v instanceof Integer ? "i:" : v instanceof Long ? "l:" : v instanceof Float ? "f:" : null;
                    if (tag != null && !deviceOnly(e.getKey())) p.setProperty(e.getKey(), tag + v);
                }
                zip.putNextEntry(new ZipEntry("settings.properties")); p.store(zip, null); zip.closeEntry();
            }
            zip.finish();
        }
    }

    static String exportName() {
        return "WindWakerHD backup " + new SimpleDateFormat("yyyy-MM-dd HH.mm", Locale.ROOT).format(new Date()) + ".zip";
    }

    private static void zipTree(ZipOutputStream zip, File dir, String path) throws IOException {
        File[] list = dir.listFiles();
        if (list == null) return;
        for (File f : list) {
            if (f.isDirectory()) zipTree(zip, f, path + "/" + f.getName());
            else zipFile(zip, f, path + "/" + f.getName());
        }
    }

    private static void zipFile(ZipOutputStream zip, File f, String name) throws IOException {
        zip.putNextEntry(new ZipEntry(name));
        try (InputStream in = new FileInputStream(f)) {
            copy(in, zip);
        }
        zip.closeEntry();
    }

    // ------------------------------------------------------------------ import
    /** What a picked folder holds. */
    static final class Found {
        Map<String, Uri> saveUser = new LinkedHashMap<>();    // game save: file name -> document
        Map<String, Uri> saveCommon = new LinkedHashMap<>();
        Map<String, Uri> states = new LinkedHashMap<>();      // slotN.bin / slotN.png -> document
        String saveFrom;                                      // where the game save was found (for the dialog)
        Uri zip;                                              // a backup zip: the maps name its entries
        boolean hasSettings;

        boolean empty() { return saveUser.isEmpty() && states.isEmpty() && !hasSettings; }

        List<Integer> slots() {
            List<Integer> v = new ArrayList<>();
            for (int i = 1; i <= 5; i++)
                if (states.containsKey("slot" + i + ".bin")) v.add(i);
            return v;
        }
    }

    /**
     * What the picked files hold: the cking*.sav files are the game save (this app's save/user, or
     * Cemu's .../user/80000001), slot1..5.bin and .png the save states. Files, not their folder: some
     * devices' folder picker lists nothing on the internal storage (Android 16, AOSP DocumentsUI).
     */
    static Found fromFiles(List<String> names, List<Uri> uris, String from) {
        Found f = new Found();
        for (int i = 0; i < names.size(); i++) {
            String n = names.get(i);
            if (n.startsWith("cking") && n.endsWith(".sav")) f.saveUser.put(n, uris.get(i));
            else if (STATE_FILE.matcher(n).matches()) f.states.put(n, uris.get(i));
        }
        if (!f.saveUser.containsKey("cking.sav")) f.saveUser.clear();  // the pictures alone are no game save
        f.saveFrom = from;
        return f;
    }

    /** What a backup zip (export) holds: its entries' names, read once through. */
    static Found scanZip(ContentResolver cr, Uri zipUri, String from) throws IOException {
        Found f = new Found();
        f.zip = zipUri;
        f.saveFrom = from;
        try (InputStream in = cr.openInputStream(zipUri)) {
            if (in == null) throw new IOException("cannot read " + zipUri);
            ZipInputStream zip = new ZipInputStream(in);
            int entries = 0;
            for (ZipEntry e; (e = zip.getNextEntry()) != null; ) {
                if (++entries > MAX_ZIP_ENTRIES) throw new IOException("too many entries in the backup zip");
                String n = e.getName();
                if (e.isDirectory()) continue;
                if (n.startsWith("save/user/") && n.indexOf('/', 10) < 0) f.saveUser.put(n.substring(10), Uri.EMPTY);
                else if (n.startsWith("save/common/") && n.indexOf('/', 12) < 0) f.saveCommon.put(n.substring(12), Uri.EMPTY);
                else if (n.startsWith("states/") && STATE_FILE.matcher(n.substring(7)).matches()) f.states.put(n.substring(7), Uri.EMPTY);
                else if (n.equals("settings.properties")) f.hasSettings = true;
            }
        }
        if (!f.saveUser.containsKey("cking.sav")) {
            f.saveUser.clear();
            f.saveCommon.clear();
        }
        return f;
    }

    /** Imports from a backup zip in one pass: the game save (if `save`) and the states found (if `states`). */
    static void importZip(ContentResolver cr, Found f, File base, boolean save, boolean states, boolean settings,
                          SharedPreferences prefs) throws IOException {
        File incoming = new File(base, "save-importing"), dir = new File(base, "states");
        deleteTree(incoming);
        File user = new File(incoming, "user"), common = new File(incoming, "common");
        if (save && !user.mkdirs()) throw new IOException("cannot create " + user);
        //noinspection ResultOfMethodCallIgnored
        dir.mkdirs();
        List<String> stateFiles = new ArrayList<>();
        java.util.Properties pendingSettings = null;
        try (InputStream in = cr.openInputStream(f.zip)) {
            if (in == null) throw new IOException("cannot read " + f.zip);
            ZipInputStream zip = new ZipInputStream(in);
            int entries = 0;
            long total = 0;
            for (ZipEntry e; (e = zip.getNextEntry()) != null; ) {
                if (++entries > MAX_ZIP_ENTRIES) throw new IOException("too many entries in the backup zip");
                String n = e.getName();
                if (settings && prefs != null && n.equals("settings.properties") && f.hasSettings) { java.io.ByteArrayOutputStream b = new java.io.ByteArrayOutputStream(); total += copySave(zip, b, total); pendingSettings = new java.util.Properties(); pendingSettings.load(new java.io.ByteArrayInputStream(b.toByteArray())); continue; }
                File dst = null;
                boolean saveFile = false;
                if (save && n.startsWith("save/user/") && f.saveUser.containsKey(n.substring(10))) {
                    dst = new File(user, n.substring(10));
                    saveFile = true;
                } else if (save && n.startsWith("save/common/") && f.saveCommon.containsKey(n.substring(12))) {
                    //noinspection ResultOfMethodCallIgnored
                    common.mkdirs();
                    dst = new File(common, n.substring(12));
                    saveFile = true;
                } else if (states && n.startsWith("states/") && f.states.containsKey(n.substring(7))) {
                    stateFiles.add(n.substring(7));
                    dst = new File(dir, n.substring(7) + ".importing");
                }
                if (dst == null) {
                    if (!n.startsWith("save/") && !n.startsWith("states/")) {
                        byte[] skip = new byte[64 * 1024];
                        for (int r; (r = zip.read(skip)) > 0; ) {
                            total += r;
                            if (total > MAX_SAVE_TOTAL) throw new IOException("file too large in the backup zip");
                        }
                    }
                    continue;
                }
                try (FileOutputStream out = new FileOutputStream(dst)) {
                    if (saveFile) total += copySave(zip, out, total);
                    else copyBounded(zip, out, 0, MAX_STATE_FILE, Long.MAX_VALUE);
                    out.getFD().sync();
                }
            }
        }
        if (states) {
            for (int slot : f.slots()) {  // a slot is its state and its picture: an old picture goes
                //noinspection ResultOfMethodCallIgnored
                new File(dir, "slot" + slot + ".png").delete();
            }
            for (String n : stateFiles) {
                File dst = new File(dir, n);
                //noinspection ResultOfMethodCallIgnored
                dst.delete();
                if (!new File(dir, n + ".importing").renameTo(dst)) throw new IOException("cannot write " + dst);
            }
            syncDir(dir);
        }
        if (save) putSaveInPlace(base, incoming);
        if (pendingSettings != null && !applySettings(pendingSettings, prefs)) throw new IOException("cannot write settings");
    }

    private static boolean applySettings(java.util.Properties p, SharedPreferences prefs) {
        SharedPreferences.Editor ed = prefs.edit(); Map<String, ?> cur = prefs.getAll(); String[] types = KEY_TYPES.split("\\|");
        for (String k : p.stringPropertyNames()) {
            Object o = cur.get(k);
            if (deviceOnly(k) || o instanceof java.util.Set) continue;
            String v = p.getProperty(k);
            Class<?> t = v.startsWith("s:") ? String.class : v.startsWith("b:") ? Boolean.class : v.startsWith("i:") ? Integer.class : v.startsWith("l:") ? Long.class : v.startsWith("f:") ? Float.class : null;
            if (t == null || (o != null && !t.isInstance(o)) || (t == Boolean.class && !v.equals("b:true") && !v.equals("b:false"))) continue;
            String want = null, fam = null;
            for (String e : types) { if (e.length() < 3) continue; String kp = e.substring(2), bp = kp.endsWith("@") ? kp.substring(0, kp.length() - 1) : kp; if (k.equals(kp)) want = e.substring(0, 1); else if (fam == null && k.startsWith(bp) && (kp.endsWith("@") || kp.endsWith("_"))) fam = e.substring(0, 1); }
            String wt = want != null ? want : fam; if (wt == null || !wt.equals(v.substring(0, 1))) continue;
            try { if (v.startsWith("s:")) ed.putString(k, v.substring(2)); else if (v.startsWith("b:")) ed.putBoolean(k, Boolean.parseBoolean(v.substring(2))); else if (v.startsWith("i:")) ed.putInt(k, Integer.parseInt(v.substring(2))); else if (v.startsWith("l:")) ed.putLong(k, Long.parseLong(v.substring(2))); else if (v.startsWith("f:") && Float.isFinite(Float.parseFloat(v.substring(2)))) ed.putFloat(k, Float.parseFloat(v.substring(2))); } catch (RuntimeException ignored) {}
        }
        return ed.commit();
    }

    /** Replaces the game save; the current one is kept in save-before-import. */
    static void importSave(ContentResolver cr, Found f, File base) throws IOException {
        File incoming = new File(base, "save-importing");
        deleteTree(incoming);
        File user = new File(incoming, "user"), common = new File(incoming, "common");
        if (!user.mkdirs()) throw new IOException("cannot create " + user);
        long total = 0;
        for (Map.Entry<String, Uri> e : f.saveUser.entrySet()) total += copyIn(cr, e.getValue(), new File(user, e.getKey()), total);
        if (!f.saveCommon.isEmpty()) {
            if (!common.mkdirs()) throw new IOException("cannot create " + common);
            for (Map.Entry<String, Uri> e : f.saveCommon.entrySet()) total += copyIn(cr, e.getValue(), new File(common, e.getKey()), total);
        }
        putSaveInPlace(base, incoming);
    }

    // everything copied: swap the folders
    private static void putSaveInPlace(File base, File incoming) throws IOException {
        syncTree(incoming);
        File save = new File(base, "save"), keep = new File(base, "save-before-import");
        deleteTree(keep);
        if (save.exists() && !save.renameTo(keep)) throw new IOException("cannot move the current save aside");
        try {
            syncDir(base);
            if (!incoming.renameTo(save)) throw new IOException("cannot put the imported save in place");
            syncDir(base);
        } catch (IOException failure) {
            if (!save.exists() && keep.exists()) keep.renameTo(save);
            throw failure;
        }
    }

    /** Copies the found save states over the slots with the same numbers. */
    static void importStates(ContentResolver cr, Found f, File base) throws IOException {
        File dir = new File(base, "states");
        //noinspection ResultOfMethodCallIgnored
        dir.mkdirs();
        for (int slot : f.slots()) {
            // a slot is its state and its picture: drop an old picture the import doesn't replace
            //noinspection ResultOfMethodCallIgnored
            new File(dir, "slot" + slot + ".png").delete();
            for (String ext : new String[] {"bin", "png"}) {
                Uri u = f.states.get("slot" + slot + "." + ext);
                if (u == null) continue;
                File tmp = new File(dir, "slot" + slot + "." + ext + ".importing");
                copyIn(cr, u, tmp);
                File dst = new File(dir, "slot" + slot + "." + ext);
                //noinspection ResultOfMethodCallIgnored
                dst.delete();
                if (!tmp.renameTo(dst)) throw new IOException("cannot write " + dst);
            }
        }
        syncDir(dir);
    }

    private static long copySave(InputStream in, OutputStream out, long totalSoFar) throws IOException {
        return copyBounded(in, out, totalSoFar, MAX_SAVE_FILE, MAX_SAVE_TOTAL);
    }

    private static long copyBounded(InputStream in, OutputStream out, long totalSoFar, long maxFile, long maxTotal) throws IOException {
        byte[] buf = new byte[64 * 1024];
        long size = 0;
        for (int n; (n = in.read(buf)) > 0; ) {
            size += n;
            if (size > maxFile || totalSoFar + size > maxTotal)
                throw new IOException("file too large in the backup zip");
            out.write(buf, 0, n);
        }
        return size;
    }

    private static long copyIn(ContentResolver cr, Uri src, File dst, long totalSoFar) throws IOException {
        try (InputStream in = cr.openInputStream(src); FileOutputStream out = new FileOutputStream(dst)) {
            if (in == null) throw new IOException("cannot read " + src);
            long size = copySave(in, out, totalSoFar);
            out.getFD().sync();
            return size;
        }
    }

    private static void copyIn(ContentResolver cr, Uri src, File dst) throws IOException {
        try (InputStream in = cr.openInputStream(src); FileOutputStream out = new FileOutputStream(dst)) {
            if (in == null) throw new IOException("cannot read " + src);
            copyBounded(in, out, 0, MAX_STATE_FILE, Long.MAX_VALUE);
            out.getFD().sync();
        }
        syncDir(dst.getParentFile());
    }

    private static void syncDir(File dir) throws IOException {
        if (dir == null) return;
        try {
            FileDescriptor fd = Os.open(dir.getPath(), OsConstants.O_RDONLY, 0);
            try { Os.fsync(fd); } finally { Os.close(fd); }
        } catch (ErrnoException failure) {
            throw new IOException("Could not sync save files.", failure);
        }
    }

    private static void syncTree(File dir) throws IOException {
        File[] list = dir.listFiles();
        if (list != null)
            for (File c : list) if (c.isDirectory()) syncTree(c);
        syncDir(dir);
    }

    static void recoverSave(File base) throws IOException {
        File save = new File(base, "save"), keep = new File(base, "save-before-import");
        if (!save.exists() && keep.exists()) {
            if (!keep.renameTo(save)) throw new IOException("cannot restore the save");
            syncDir(base);
        }
    }

    private static void copy(InputStream in, OutputStream out) throws IOException {
        byte[] buf = new byte[1 << 20];
        for (int n; (n = in.read(buf)) > 0; ) out.write(buf, 0, n);
    }

    static void deleteTree(File f) {
        File[] list = f.listFiles();
        if (list != null)
            for (File c : list) deleteTree(c);
        //noinspection ResultOfMethodCallIgnored
        f.delete();
    }
}
