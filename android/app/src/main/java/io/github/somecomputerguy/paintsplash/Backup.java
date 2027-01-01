package io.github.somecomputerguy.paintsplash;

import android.content.ContentResolver;
import android.content.Context;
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
import java.nio.file.Files;
import java.nio.file.LinkOption;
import java.text.SimpleDateFormat;
import java.util.ArrayList;
import java.util.Date;
import java.util.LinkedHashMap;
import java.util.List;
import java.util.Locale;
import java.util.Map;
import java.util.regex.Pattern;
import java.util.zip.ZipEntry;
import java.util.zip.ZipOutputStream;

/**
 * Export of the game save (files/save: user/ and common/) and the save states (files/states/slotN.bin
 * + .png) into one zip file, and import from that zip or from the files themselves (Storage Access
 * Framework: files only, see export).
 * Runs on a background thread; callers show progress.
 */
final class Backup {
    private Backup() {}

    private static final Pattern SAVE_FILE = Pattern.compile("(cf|pr|data\\d\\d)\\.bin");
    static final Pattern STATE_FILE = Pattern.compile("slot[1-5]\\.(bin|png)");
    static final String KEY_TYPES = "|b:aniso|b:asked_notifications|i:audio_boost_db|i:music_volume|i:effects_volume|i:background_volume|i:gamepad_volume|b:surround_sound|b:menu_music|i:auto_state|b:smaa|b:fsr|i:bloom_strength|i:sharpening|i:saturation|i:brightness|i:contrast|i:gamma|s:controls_layout|s:controls_layout_flex|f:controls_opacity|f:controls_scale|i:controls_style|i:controls_tv_backdrop|b:depth_of_field|b:detailed_log|i:drc_shape|b:cut_top|b:level_map|b:level_map_all|i:shadows|b:sharp_shadows|b:hdr|i:hdr_white|i:dyn_res_min|b:easy_buttons|i:button_pictures|b:edge_smoothing|b:extra_thread|b:fg_enabled|s:fg_flow_scale|i:fg_multiplier|b:fg_quality|b:fg_ui_detection|b:fps_generated|b:fps_generated_90|b:fps_generated_120|b:native_60|i:native_fps|b:profile_custom_120|b:profile_custom_90|b:profile_custom_60|i:profile_custom_fps|s:language|b:leave_state|i:onscreen_mode|b:pack_on_|b:pad_asked@|b:pad_auto|s:pad_map|s:pad_map@|s:key_map|s:pad_sticks|s:pad_sticks@|s:pad_name@|b:perf_hud|i:perf_items|f:perf_line_x|f:perf_line_y|i:record_thread|s:res_scale|b:rumble|i:rumble_strength|b:touch_buzz|i:screen_orientation|i:single_screen|b:stick_follows|i:tv_aspect|i:tv_role|b:vsync|s:preset_state|s:pack_sel_|s:pack_order|s:res_scale_drc|b:cs_task_perf|b:skip_fade|b:low_latency_audio|i:map_fps|i:menu_place|b:plus_hint|i:menu_border|i:perf_screen|i:text_size|i:profile|s:profile_custom|b:profile_changed|b:new_look|b:face_down|b:challenges|b:challenge_enemy_dmg|b:challenge_enemy_hp|b:challenge_boss_paint|b:challenge_battle_sets|b:challenge_unpainted|b:challenge_thing_paint|b:challenge_sleep_hammer|b:challenge_kamek_hide|b:challenge_kamek_purple|b:challenge_fewer_1up|b:challenge_no_roshambo_coins|b:challenge_faster|b:challenge_feints|b:challenge_unblockable|b:challenge_ambushes|b:challenge_hp_drain|b:challenge_defeat_coins|b:cheat_one_hit|b:cheats|b:cheat_coins|b:cheat_shop|b:cheat_stock|b:cheat_kamek|b:cheat_spin|b:cheat_strike|b:cheat_paint|i:cheat_scraps|i:cheat_card_slots|b:cheat_cards|b:cheat_keep|b:cheat_replicas|b:cheat_copies|b:cheat_spin_things|b:cheat_attack|b:cheat_block|b:cheat_hearts|b:cheat_mushrooms|b:cheat_hp|b:cheat_things|b:cheat_level_damage|b:cheat_no_oneshot|b:cheat_boss_partners|b:cheat_partner_dmg|b:cheat_boss_spin|b:cheat_level_paint|b:cheat_fast_mario|b:cheat_leave_level|b:cheat_flee|b:unused_cards|b:unused_cards_migrated|b:card_upgrades|b:intro_skip|b:instant_text|b:talk_on|b:auto_flick|b:fast_cards|i:battle_speed|b:hp_bars|b:skip_opening|b:shuffle_cards|i:shuffle_number|b:show_damage|b:show_stats|b:fast_shaders|b:update_pre|b:card_piles|";

    static char type(String key) {
        char family = 0;
        for (String e : KEY_TYPES.split("\\|")) {
            if (e.length() < 3) continue;
            String k = e.substring(2);
            if (key.equals(k)) return e.charAt(0);
            if (k.endsWith("@") || k.endsWith("_")) if (key.startsWith(k)) family = e.charAt(0);
        }
        return family;
    }

    static boolean inBackup(String key) { return type(key) != 0 && !deviceOnly(key); }

    static boolean deviceOnly(String k) {
        return k.equals("crash_shared") || k.equals("touch_hints_seen") || k.equals(Updater.AUTO) || k.equals(Updater.WAIT) || k.equals(Updater.FAILED) || k.equals(Updater.SKIPPED);
    }

    static void forgetOtherDevice(SharedPreferences p, String device) {
        if (device == null || device.equals(p.getString("device_id", null))) return;
        SharedPreferences.Editor e = p.edit().putString("device_id", device);
        if (p.contains("device_id")) for (String k : p.getAll().keySet()) if (deviceOnly(k) || k.equals("fg_risk_ok") || k.equals("gpu_driver") || k.equals(Profiles.OWN) || k.equals(Profiles.OWN_120)) e.remove(k);
        e.commit();
    }

    private static final long MAX_SAVE_FILE = 16L * 1024 * 1024;
    private static final long MAX_SAVE_TOTAL = 128L * 1024 * 1024;
    private static final long MAX_STATE_FILE = 512L * 1024 * 1024;
    private static final long MAX_TOTAL = 5 * MAX_STATE_FILE + MAX_SAVE_TOTAL;

    // ------------------------------------------------------------------ export
    /**
     * Writes one zip file (the picked document): save/user/..., save/common/... and states/slotN.bin /
     * .png. One file, not a folder: some devices' folder picker can't choose or make folders (Android
     * 16 with AOSP DocumentsUI), while "save as" works there. The states are stored as they are (already
     * compressed), the save files packed. Where the picked document holds something, it can be an older backup:
     * opening it empties it, so the zip is made in the cache first.
     */
    static void export(ContentResolver cr, Uri file, File cache, File base, boolean save, boolean states, boolean settings,
                       SharedPreferences prefs) throws IOException {
        File[] stateFiles = Folders.states(base).listFiles((d, n) -> STATE_FILE.matcher(n).matches());
        if (save && !holdsSave(Folders.save(base))) throw new Unreadable("save");
        if (states && (stateFiles == null || stateFiles.length == 0)) throw new Unreadable("states");
        if (!states) stateFiles = new File[0];
        if (sizeOf(cr, file) == 0) {
            try (OutputStream out = cr.openOutputStream(file, "wt")) {
                if (out == null) throw new IOException("cannot write " + file);
                writeZip(out, base, save, stateFiles, settings ? prefs : null);
            } catch (IOException | RuntimeException failure) {
                removeUnfinished(cr, file);
                throw failure;
            }
            return;
        }
        long need = EXPORT_SPARE + (save ? sizeOf(Folders.save(base)) : 0);
        for (File f : stateFiles) need += f.length();
        File made = exportCopy(cache);
        try {
            made.delete();
            if (cache.getUsableSpace() < need) throw new IOException("no space in " + cache + " (ENOSPC)");
            try (OutputStream out = new FileOutputStream(made)) {
                writeZip(out, base, save, stateFiles, settings ? prefs : null);
            }
            checkSpace(cr, file, made.length());
            try (InputStream in = new FileInputStream(made); OutputStream out = cr.openOutputStream(file, "wt")) {
                if (out == null) throw new IOException("cannot write " + file);
                copy(in, out);
            }
        } finally {
            made.delete();
        }
    }

    private static final long EXPORT_SPARE = 16L * 1024 * 1024;

    static File exportCopy(File cache) { return new File(cache, "backup-being-made.zip"); }

    /** -1: not known */
    private static long sizeOf(ContentResolver cr, Uri file) {
        if ("file".equals(file.getScheme())) return new File(file.getPath()).length();
        try (android.os.ParcelFileDescriptor now = cr.openFileDescriptor(file, "r")) {
            if (now != null && now.getStatSize() >= 0) return now.getStatSize();
        } catch (IOException | RuntimeException unknown) {
            android.util.Log.i("paintsplash", "size of " + file + ": " + unknown);
        }
        try (android.database.Cursor c = cr.query(file, new String[] {android.provider.OpenableColumns.SIZE}, null, null, null)) {
            return c != null && c.moveToFirst() && !c.isNull(0) ? c.getLong(0) : -1;
        } catch (RuntimeException unknown) {
            return -1;
        }
    }

    private static void removeUnfinished(ContentResolver cr, Uri file) {
        try {
            if ("file".equals(file.getScheme()) ? new File(file.getPath()).delete() : android.provider.DocumentsContract.deleteDocument(cr, file)) return;
        } catch (IOException | RuntimeException stays) {
            android.util.Log.w("paintsplash", "cannot delete " + file, stays);
        }
        try (OutputStream emptied = cr.openOutputStream(file, "wt")) {
            android.util.Log.w("paintsplash", "emptied: " + file);
        } catch (IOException | RuntimeException stays) {
            android.util.Log.w("paintsplash", "an unfinished backup stays in " + file, stays);
        }
    }

    private static long sizeOf(File f) {
        File[] list = f.listFiles();
        if (list == null) return f.length();
        long all = 0;
        for (File c : list) all += sizeOf(c);
        return all;
    }

    /** an older backup in the device's own storage stays as it is when the new one does not fit in its place */
    private static void checkSpace(ContentResolver cr, Uri file, long size) throws IOException {
        if (file.getAuthority() == null || !file.getAuthority().startsWith("com.android.")) return;
        long free;
        try (android.os.ParcelFileDescriptor old = cr.openFileDescriptor(file, "r")) {
            if (old == null || old.getStatSize() <= 0) return;
            android.system.StructStatVfs disk = Os.fstatvfs(old.getFileDescriptor());
            free = disk.f_bavail * disk.f_frsize + old.getStatSize();
        } catch (ErrnoException | IOException | RuntimeException unknown) {
            return;
        }
        if (free < size) throw new IOException("no space for " + file + " (ENOSPC)");
    }

    private static void writeZip(OutputStream to, File base, boolean save, File[] stateFiles, SharedPreferences prefs) throws IOException {
        ZipOutputStream zip = new ZipOutputStream(to);
        if (save) {
            zip.setLevel(java.util.zip.Deflater.DEFAULT_COMPRESSION);
            zipTree(zip, Folders.save(base), "save");
        }
        zip.setLevel(java.util.zip.Deflater.NO_COMPRESSION);
        for (File f : stateFiles) zipFile(zip, f, "states/" + f.getName());
        if (prefs != null) {
            zip.putNextEntry(new ZipEntry("settings.properties")); settings(prefs).store(zip, null); zip.closeEntry();
        }
        zip.finish();
    }

    static java.util.Properties settings(SharedPreferences prefs) {
        java.util.Properties p = new java.util.Properties();
        for (Map.Entry<String, ?> e : prefs.getAll().entrySet()) {
            Object v = e.getValue(); String tag = v instanceof String ? "s:" : v instanceof Boolean ? "b:" : v instanceof Integer ? "i:" : v instanceof Long ? "l:" : v instanceof Float ? "f:" : null;
            if (tag != null && inBackup(e.getKey())) p.setProperty(e.getKey(), tag + v);
        }
        return p;
    }

    static String exportName(Context c, boolean save, boolean states, boolean settings) {
        String what = (save ? 1 : 0) + (states ? 1 : 0) + (settings ? 1 : 0) > 1 ? ""
                : c.getString(save ? R.string.backup_name_save : states ? R.string.backup_name_states : R.string.backup_name_settings) + "-";
        return ("PaintSplash-" + what + new SimpleDateFormat("yyyy-MM-dd-HH.mm", Locale.ROOT).format(new Date()) + ".zip")
                .replaceAll("[\\\\/:*?\"<>|\\p{Cntrl}]", "").replace(' ', '-');
    }

    static final class Unreadable extends IOException {
        Unreadable(String what) { super("cannot read " + what); }
    }

    private static void zipTree(ZipOutputStream zip, File dir, String path) throws IOException {
        File[] list = dir.listFiles();
        if (list == null) throw new Unreadable(path);
        for (File f : list) {
            if (f.isDirectory()) zipTree(zip, f, path + "/" + f.getName());
            else zipFile(zip, f, path + "/" + f.getName());
        }
    }

    private static void zipFile(ZipOutputStream zip, File f, String name) throws IOException {
        try (InputStream in = new FileInputStream(f)) {
            ZipEntry entry = new ZipEntry(name);
            entry.setLastModifiedTime(java.nio.file.attribute.FileTime.fromMillis(f.lastModified()));
            zip.putNextEntry(entry);
            copy(in, zip);
        } catch (java.io.FileNotFoundException e) {
            throw new Unreadable(name);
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
        File aside;

        boolean empty() { return saveUser.isEmpty() && states.isEmpty() && !hasSettings; }

        List<Integer> slots() {
            List<Integer> v = new ArrayList<>();
            for (int i = 1; i <= 5; i++)
                if (states.containsKey("slot" + i + ".bin")) v.add(i);
            return v;
        }
    }

    private static boolean safeLeafName(String n) {
        return n != null && !n.isEmpty() && !n.equals(".") && !n.equals("..")
                && n.indexOf('/') < 0 && n.indexOf('\\') < 0 && n.indexOf('\0') < 0;
    }

    static Found fromFiles(List<String> names, List<Uri> uris, String from) {
        Found f = new Found();
        for (int i = 0; i < names.size(); i++) {
            String n = names.get(i);
            if (!safeLeafName(n)) continue;
            if (STATE_FILE.matcher(n).matches()) f.states.put(n, uris.get(i));
            else if (SAVE_FILE.matcher(n).matches()) f.saveUser.put(n, uris.get(i));
        }
        if (f.saveUser.size() == 1) f.saveUser.remove("cf.bin");
        f.saveFrom = from;
        return f;
    }

    /** What a backup zip (export) holds: its entries' names, read once through. */
    static Found scanZip(ContentResolver cr, Uri zipUri, String from) throws IOException {
        Found f = new Found();
        f.zip = zipUri;
        f.saveFrom = from;
        try (InputStream in = cr.openInputStream(zipUri);
             BackupZip zip = in == null ? null : new BackupZip(in, MAX_TOTAL)) {
            if (zip == null) throw new IOException("cannot read " + zipUri);
            for (ZipEntry e; (e = zip.next()) != null; ) {
                String n = e.getName();
                if (e.isDirectory()) continue;
                if (n.startsWith("save/user/") && safeLeafName(n.substring(10))) f.saveUser.put(n.substring(10), Uri.EMPTY);
                else if (n.startsWith("save/common/") && safeLeafName(n.substring(12))) f.saveCommon.put(n.substring(12), Uri.EMPTY);
                else if (n.startsWith("states/") && STATE_FILE.matcher(n.substring(7)).matches()) f.states.put(n.substring(7), Uri.EMPTY);
                else if (n.equals("settings.properties")) f.hasSettings = true;
            }
        }
        return f;
    }

    /** Imports from a backup zip in one pass: the game save (if `save`) and the states found (if `states`). */
    static int[] importZip(ContentResolver cr, Found f, File base, boolean save, boolean states, boolean settings,
                         SharedPreferences prefs, long gameId) throws IOException {
        File incoming = new File(Folders.besideSave(base), "save-importing"), dir = Folders.states(base);
        deleteTree(incoming);
        File user = new File(incoming, "user"), common = new File(incoming, "common");
        if (save && !user.mkdirs()) throw new IOException("cannot create " + user);
        //noinspection ResultOfMethodCallIgnored
        dir.mkdirs();
        java.util.Properties pendingSettings = null;
        try (InputStream in = cr.openInputStream(f.zip);
             BackupZip zip = in == null ? null : new BackupZip(in, MAX_TOTAL)) {
            if (zip == null) throw new IOException("cannot read " + f.zip);
            long total = 0;
            for (ZipEntry e; (e = zip.next()) != null; ) {
                String n = e.getName();
                if (settings && prefs != null && n.equals("settings.properties") && f.hasSettings) { java.io.ByteArrayOutputStream b = new java.io.ByteArrayOutputStream(); total += copySave(zip.data, b, total); pendingSettings = new java.util.Properties(); pendingSettings.load(new java.io.ByteArrayInputStream(b.toByteArray())); continue; }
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
                    dst = new File(dir, n.substring(7) + ".importing");
                }
                if (dst == null) continue;
                try (FileOutputStream out = new FileOutputStream(dst)) {
                    if (saveFile) total += copySave(zip.data, out, total);
                    else copyBounded(zip.data, out, 0, MAX_STATE_FILE, MAX_STATE_FILE);
                    out.getFD().sync();
                }
                if (saveFile && e.getTime() > 0) dst.setLastModified(e.getTime());
            }
            boolean all = !settings || !f.hasSettings || zip.has("settings.properties");
            if (save) for (String n : f.saveUser.keySet()) all &= zip.has("save/user/" + n);
            if (save) for (String n : f.saveCommon.keySet()) all &= zip.has("save/common/" + n);
            if (states) for (String n : f.states.keySet()) all &= zip.has("states/" + n);
            if (!all) throw new BackupZip.Damaged("files are missing in the backup zip");
        }
        int[] skipped = new int[SKIPPED_TEXT.length];
        List<Integer> fits = new ArrayList<>();
        if (states) {
            for (int slot : f.slots()) {
                int fit = stateFit(new File(dir, "slot" + slot + ".bin.importing"), gameId);
                if (fit == STATE_FITS) fits.add(slot);
                else skipped[fit]++;
            }
        }
        putInPlace(base, fits, save ? incoming : null, pendingSettings, prefs);
        return skipped;
    }

    static final int STATE_VERSION = 5;
    static final int STATE_FITS = 0, STATE_OLDER_APP = 1, STATE_NEWER_APP = 2, STATE_OTHER_GAME = 3, STATE_DAMAGED = 4;
    static final int[] SKIPPED_TEXT = {0, R.string.backup_states_older_app, R.string.backup_states_newer_app,
            R.string.backup_states_other_edition, R.string.backup_states_damaged};

    static int stateFit(File state, long gameId) {
        byte[] h = new byte[80];
        try (InputStream in = new FileInputStream(state)) {
            for (int n = 0, r; n < h.length; n += r)
                if ((r = in.read(h, n, h.length - n)) < 0) return STATE_DAMAGED;
        } catch (IOException e) {
            return STATE_DAMAGED;
        }
        if (!new String(h, 0, 8, java.nio.charset.StandardCharsets.ISO_8859_1).equals("PSHDSTAT")) return STATE_DAMAGED;
        int version = Integer.compareUnsigned(java.nio.ByteBuffer.wrap(h, 8, 4).order(java.nio.ByteOrder.LITTLE_ENDIAN).getInt(), STATE_VERSION);
        if (version != 0) return version < 0 ? STATE_OLDER_APP : STATE_NEWER_APP;
        return gameId == 0 || java.nio.ByteBuffer.wrap(h, 72, 8).order(java.nio.ByteOrder.LITTLE_ENDIAN).getLong() == gameId ? STATE_FITS : STATE_OTHER_GAME;
    }

    static boolean applySettings(java.util.Properties p, SharedPreferences prefs) {
        SharedPreferences.Editor ed = prefs.edit(); Map<String, ?> cur = prefs.getAll();
        for (String k : cur.keySet()) if (inBackup(k) && !MainActivity.keptOnReset(k)) ed.remove(k);
        for (String k : p.stringPropertyNames()) {
            Object o = cur.get(k);
            if (deviceOnly(k) || o instanceof java.util.Set) continue;
            String v = p.getProperty(k);
            Class<?> t = v.startsWith("s:") ? String.class : v.startsWith("b:") ? Boolean.class : v.startsWith("i:") ? Integer.class : v.startsWith("l:") ? Long.class : v.startsWith("f:") ? Float.class : null;
            if (t == null || (o != null && !t.isInstance(o)) || (t == Boolean.class && !v.equals("b:true") && !v.equals("b:false"))) continue;
            if (type(k) != v.charAt(0)) continue;
            try { if (v.startsWith("s:")) ed.putString(k, v.substring(2)); else if (v.startsWith("b:")) ed.putBoolean(k, Boolean.parseBoolean(v.substring(2))); else if (v.startsWith("i:")) ed.putInt(k, Integer.parseInt(v.substring(2))); else if (v.startsWith("l:")) ed.putLong(k, Long.parseLong(v.substring(2))); else if (v.startsWith("f:") && Float.isFinite(Float.parseFloat(v.substring(2)))) ed.putFloat(k, Float.parseFloat(v.substring(2))); } catch (RuntimeException ignored) {}
        }
        if (!p.containsKey(Profiles.KEY)) ed.putInt(Profiles.KEY, Profiles.CUSTOM);
        if (!p.containsKey(Profiles.OWN)) ed.remove(Profiles.OWN);
        if (!ed.commit()) return false;
        MainActivity.sanitizeModConflicts(prefs);
        MainActivity.splitVolumes(prefs);
        return true;
    }

    static int[] restore(ContentResolver cr, Found f, File base, boolean save, boolean states, boolean settings,
                         SharedPreferences prefs, long gameId) throws IOException {
        File incoming = new File(Folders.besideSave(base), "save-importing");
        undoImport(base, prefs);
        dropStaged(base);
        try {
            int[] skipped = new int[SKIPPED_TEXT.length];
            if (f.zip != null) skipped = importZip(cr, f, base, save, states, settings, prefs, gameId);
            else {
                if (save && f.aside != null) {
                    deleteTree(incoming);
                    copyTree(f.aside, incoming);
                    if (!Native.keepSave(Folders.save(base).getPath(), base.getPath())) throw new IOException("the save of now cannot be kept (ENOSPC)");
                } else if (save) stageSave(cr, f, incoming);
                List<Integer> fits = new ArrayList<>();
                if (states) skipped = stageStates(cr, f, base, gameId, fits);
                putInPlace(base, fits, save ? incoming : null, null, prefs);
            }
            return skipped;
        } finally {
            dropStaged(base);
        }
    }

    private static void dropStaged(File base) {
        deleteTree(new File(Folders.besideSave(base), "save-importing"));
        File[] left = Folders.states(base).listFiles((d, n) -> n.endsWith(".importing"));
        if (left != null) for (File f : left) f.delete();
    }

    // UNDO (in the program's own folder) is there while an import puts its files in place. It holds the settings before it if it
    // brings any (UNDO_SETTINGS), and where the save is if it brings one (UNDO_SAVE): only then ASIDE beside it is the save before it.
    // The states before it are in STATES_ASIDE, an empty file there: that slot was empty.
    // At the end UNDO is renamed (tombstone) until STATES_ASIDE is gone: STATES_ASIDE without either belongs to an import that did
    // not end, in a folder that was missing when the rest was taken back
    private static final String UNDO = "import-undo", STATES_ASIDE = "before-import", UNDO_SAVE = "import:save", UNDO_SETTINGS = "import:settings";

    /** an import neither ended nor taken back: nothing may be played before it is, what is saved then would be lost with it */
    static boolean unfinished(File base) { return new File(base, UNDO).exists(); }

    /** All of it or nothing: what fails, or was cut off (undoImport at the next start), leaves everything as it was. */
    private static void putInPlace(File base, List<Integer> slots, File incoming, java.util.Properties settings, SharedPreferences prefs) throws IOException {
        File dir = Folders.states(base), undo = new File(base, UNDO);
        if (incoming != null) {
            syncTree(incoming);
            File save = Folders.save(base), keep = new File(save.getParentFile(), ASIDE);
            if (keep.exists() && !nameAside(base, keep, setAsideAt(keep))) throw new IOException("cannot keep the save set aside before");
            if (!save.exists() && !save.mkdirs()) throw new IOException("cannot create " + save);
        }
        if (!dropStatesAside(dir)) throw new IOException("cannot remove the states set aside before");
        java.util.Properties before = settings != null ? settings(prefs) : new java.util.Properties();
        if (settings != null) before.setProperty(UNDO_SETTINGS, "");
        if (incoming != null) before.setProperty(UNDO_SAVE, Folders.save(base).getPath());
        java.io.ByteArrayOutputStream note = new java.io.ByteArrayOutputStream();
        before.store(note, null);
        if (!Native.folderWrite(undo.getPath(), note.toByteArray())) throw new IOException("cannot write " + undo + " (ENOSPC)");
        try {
            if (!slots.isEmpty()) {
                setStatesAside(dir, slots);
                placeStates(dir, slots);
            }
            if (incoming != null) putSaveInPlace(base, incoming);
            if (settings != null && !applySettings(settings, prefs)) throw new IOException("cannot write settings");
            if (!undo.renameTo(tombstone(undo))) throw new IOException("cannot rename " + undo);
        } catch (IOException | RuntimeException failure) {
            try {
                undoImport(base, prefs);
            } catch (IOException | RuntimeException later) {
                failure.addSuppressed(later);
            }
            throw failure;
        }
        try {
            endUndo(base);
            if (incoming == null) return;
            File home = Folders.besideSave(base), keep = new File(home, ASIDE);
            if (keep.exists() && nameAside(base, keep, System.currentTimeMillis())) syncDir(home);
        } catch (IOException stays) {
            android.util.Log.w("paintsplash", "what the import has replaced stays set aside", stays);
        }
    }

    private static void endUndo(File base) throws IOException {
        File dir = Folders.states(base);
        syncDir(base);
        if (Folders.missing(base).contains(Folders.STATES) || !dropStatesAside(dir)) return;
        if (dir.exists()) syncDir(dir);
        tombstone(new File(base, UNDO)).delete();
    }

    private static boolean dropStatesAside(File dir) {
        File aside = new File(dir, STATES_ASIDE);
        deleteTree(tombstone(aside));
        if (aside.exists() && !aside.renameTo(tombstone(aside))) return false;
        deleteTree(tombstone(aside));
        return true;
    }

    private static void setStatesAside(File dir, List<Integer> slots) throws IOException {
        File aside = new File(dir, STATES_ASIDE);
        if (!aside.mkdir()) throw new IOException("cannot create " + aside);
        for (int slot : slots)
            for (String n : new String[] {"slot" + slot + ".bin", "slot" + slot + ".png"}) {
                File now = new File(dir, n), to = new File(aside, n);
                if (now.exists() ? !now.renameTo(to) : !to.createNewFile()) throw new IOException("cannot set " + n + " aside");
            }
        syncDir(aside);
        syncDir(dir);
    }

    /** Takes an import back that did not come to its end. */
    static void undoImport(File base, SharedPreferences prefs) throws IOException {
        File undo = new File(base, UNDO), dir = Folders.states(base), aside = new File(dir, STATES_ASIDE);
        boolean begun = undo.exists();
        if (!begun && tombstone(undo).exists()) {
            endUndo(base);
            return;
        }
        if (!begun && !aside.exists()) return;
        java.util.Properties before = new java.util.Properties();
        if (begun) try (InputStream in = new FileInputStream(undo)) {
            before.load(in);
        }
        File save = Folders.save(base), home = save.getParentFile(), keep = new File(home, ASIDE);
        boolean replaced = save.getPath().equals(before.getProperty(UNDO_SAVE)) && keep.exists();
        List<Integer> missing = Folders.missing(base);  // a save folder of the player's own is also away between the two renames
        if (missing.contains(Folders.STATES) || missing.contains(Folders.SAVE) && !replaced) throw new IOException("a folder is missing");
        if (replaced) {
            File off = holdsSave(save) ? asideName(home, System.currentTimeMillis()) : new File(home, "save-importing");
            if (save.exists()) {
                deleteTree(new File(home, "save-importing"));
                if (!save.renameTo(off)) throw new IOException("cannot move the imported save away");
            }
            if (!keep.renameTo(save)) throw new IOException("cannot put the save back");
            syncDir(home);
        }
        File[] states = aside.listFiles();
        if (states == null && aside.exists()) throw new IOException("cannot read " + aside);
        if (states != null) {
            for (File f : states) {
                File to = new File(dir, f.getName());
                if (f.length() > 0 ? !f.renameTo(to) : to.exists() && !to.delete() || !f.delete()) throw new IOException("cannot put " + f.getName() + " back");
            }
            syncDir(dir);
        }
        if (before.containsKey(UNDO_SETTINGS)) {
            SharedPreferences.Editor e = prefs.edit();
            for (String k : prefs.getAll().keySet()) if (inBackup(k) && !before.containsKey(k)) e.remove(k);
            e.apply();
            if (!applySettings(before, prefs)) throw new IOException("cannot write settings");
        }
        if (begun && !undo.renameTo(tombstone(undo))) throw new IOException("cannot rename " + undo);
        endUndo(base);
    }

    private static void placeStates(File dir, List<Integer> slots) throws IOException {
        for (int slot : slots) {
            String n = "slot" + slot;
            if (!new File(dir, n + ".bin.importing").renameTo(new File(dir, n + ".bin"))) throw new IOException("cannot write " + n);
            new File(dir, n + ".png.importing").renameTo(new File(dir, n + ".png"));
        }
        syncDir(dir);
    }

    static int text(IOException e) {
        if (String.valueOf(e.getMessage()).contains("ENOSPC")) return R.string.files_not_written;
        if (e instanceof Unreadable) return R.string.backup_unreadable;
        return e instanceof BackupZip.Damaged || e instanceof java.util.zip.ZipException || e instanceof java.io.EOFException ? R.string.backup_damaged : 0;
    }

    private static void stageSave(ContentResolver cr, Found f, File incoming) throws IOException {
        deleteTree(incoming);
        File user = new File(incoming, "user"), common = new File(incoming, "common");
        if (!user.mkdirs()) throw new IOException("cannot create " + user);
        long total = 0;
        for (Map.Entry<String, Uri> e : f.saveUser.entrySet()) total += copyIn(cr, e.getValue(), new File(user, e.getKey()), total);
        if (!f.saveCommon.isEmpty()) {
            if (!common.mkdirs()) throw new IOException("cannot create " + common);
            for (Map.Entry<String, Uri> e : f.saveCommon.entrySet()) total += copyIn(cr, e.getValue(), new File(common, e.getKey()), total);
        }
    }

    private static final java.util.Set<String> SAVE_PARTS = java.util.Set.of("user", "common", "mlc");
    private static final String ASIDE = "save-before-import", REMOVING = "-removing";
    private static final Pattern ASIDE_NAME = Pattern.compile(ASIDE + "(-\\d{8}-\\d{6}(-\\d+)?)?");

    private static SimpleDateFormat asideDate() { return new SimpleDateFormat("yyyyMMdd-HHmmss", Locale.ROOT); }

    static List<File> setAside(File base) {
        List<File> l = new ArrayList<>();
        for (File where : new java.util.LinkedHashSet<>(java.util.Arrays.asList(Folders.besideSave(base), base))) {
            File[] in = where.listFiles((d, n) -> ASIDE_NAME.matcher(n).matches());
            if (in != null) for (File f : in) if (holdsSave(f)) l.add(f);
        }
        l.sort((a, b) -> Long.compare(setAsideAt(b), setAsideAt(a)));
        return l;
    }

    static long setAsideAt(File dir) {
        try {
            if (!dir.getName().equals(ASIDE)) return asideDate().parse(dir.getName().substring(ASIDE.length() + 1)).getTime();
            return ((java.nio.file.attribute.FileTime) Files.getAttribute(dir.toPath(), "unix:ctime")).toMillis();
        } catch (java.text.ParseException | IOException | RuntimeException e) {
            return dir.lastModified();
        }
    }

    // what kept_saves.cpp keeps beside the program's own files
    private static final Pattern KEPT_NAME = Pattern.compile("save-kept-\\d{8}-\\d{6}(-\\d+)?"), KEPT_FILES = Pattern.compile("(" + KEPT_NAME + "|save-latest)(-copying)?");

    /** one of those, wherever it lies: to be copied from, never the save folder itself */
    static boolean isEarlier(File f) {
        String n = f.getName();
        return (ASIDE_NAME.matcher(n).matches() || KEPT_FILES.matcher(n).matches() && !n.endsWith("-copying")) && holdsSave(f);
    }

    static final class Kept {
        final File folder;
        final long at;
        final boolean imported;

        Kept(File folder, long at, boolean imported) {
            this.folder = folder;
            this.at = at;
            this.imported = imported;
        }
    }

    /** the last saves the game has replaced, and those an import has replaced: the newest first */
    static List<Kept> kept(File base) {
        List<Kept> l = new ArrayList<>();
        for (File f : keptByGame(base)) l.add(new Kept(f, savedAt(f), false));
        for (File f : setAside(base)) l.add(new Kept(f, savedAt(f), true));
        l.sort((a, b) -> Long.compare(b.at, a.at));
        return l;
    }

    private static long savedAt(File save) { return Native.folderChanged(Folders.SAVE, save.getPath()) * 1000; }

    private static List<File> keptByGame(File base) {
        File[] in = base.listFiles((d, n) -> KEPT_NAME.matcher(n).matches());
        List<File> l = new ArrayList<>();
        if (in != null) for (File f : in) if (holdsSave(f)) l.add(f);
        l.sort((a, b) -> b.getName().compareTo(a.getName()));
        return l;
    }

    static Found fromCemu(CemuSave save) {
        Found f = new Found();
        f.saveUser = save.user;
        f.saveCommon = save.common;
        return f;
    }

    static Found fromKept(File dir) {
        Found f = new Found();
        f.aside = dir;
        String[] user = new File(dir, "user").list();
        if (user != null) for (String n : user) f.saveUser.put(n, Uri.EMPTY);
        return f;
    }

    static boolean hasSave(File base) { return holdsSave(Folders.save(base)); }

    private static boolean holdsSave(File dir) {
        String[] user = new File(dir, "user").list();
        return user != null && user.length > 0;
    }

    private static boolean same(File a, File b) { return Native.sameSave(a.getPath(), b.getPath()); }

    private static boolean giveBack(File aside, File save) {
        String[] in = save.isDirectory() ? aside.list((d, n) -> !SAVE_PARTS.contains(n)) : null;
        boolean left = false;
        if (in != null) for (String n : in) left |= new File(save, n).exists() || !new File(aside, n).renameTo(new File(save, n));
        return left;
    }

    private static boolean nameAside(File base, File last, long at) {
        boolean foreign = giveBack(last, Folders.save(base)), spare = !holdsSave(last);
        for (File f : setAside(base)) spare |= !f.equals(last) && same(f, last);
        spare &= !foreign;
        if (spare) {
            if (!last.renameTo(tombstone(last))) return false;
            deleteTree(tombstone(last));
            return true;
        }
        return last.renameTo(asideName(last.getParentFile(), at));
    }

    private static File asideName(File home, long at) {
        String name = ASIDE + "-" + asideDate().format(new Date(at));
        File to = new File(home, name);
        for (int i = 2; to.exists(); i++) to = new File(home, name + "-" + i);
        return to;
    }

    private static void copyTree(File from, File to) throws IOException {
        if (from.isDirectory()) {
            if (!to.mkdirs()) throw new IOException("cannot create " + to);
            File[] list = from.listFiles();
            if (list == null) throw new IOException("cannot read " + from);
            for (File f : list) copyTree(f, new File(to, f.getName()));
            return;
        }
        try (InputStream in = new FileInputStream(from); FileOutputStream out = new FileOutputStream(to)) {
            copy(in, out);
            out.getFD().sync();
        }
        to.setLastModified(from.lastModified());
    }

    // everything copied: swap the folders
    private static void putSaveInPlace(File base, File incoming) throws IOException {
        File save = Folders.save(base), home = save.getParentFile();
        if (!save.renameTo(new File(home, ASIDE))) throw new IOException("cannot move the current save aside");
        syncDir(home);
        if (!incoming.renameTo(save)) throw new IOException("cannot put the imported save in place");
        syncDir(home);
    }

    /** Copies the found save states beside the slots with the same numbers; fits: those that can be put in place. */
    private static int[] stageStates(ContentResolver cr, Found f, File base, long gameId, List<Integer> fits) throws IOException {
        File dir = Folders.states(base);
        //noinspection ResultOfMethodCallIgnored
        dir.mkdirs();
        int[] skipped = new int[SKIPPED_TEXT.length];
        for (int slot : f.slots()) {
            File state = new File(dir, "slot" + slot + ".bin.importing");
            copyIn(cr, f.states.get("slot" + slot + ".bin"), state);
            int fit = stateFit(state, gameId);
            if (fit != STATE_FITS) {
                skipped[fit]++;
                state.delete();
                continue;
            }
            Uri picture = f.states.get("slot" + slot + ".png");
            if (picture != null) copyIn(cr, picture, new File(dir, "slot" + slot + ".png.importing"));
            fits.add(slot);
        }
        return skipped;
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
                throw new BackupZip.Damaged("file too large in the backup");
            out.write(buf, 0, n);
        }
        return size;
    }

    private static long copyIn(ContentResolver cr, Uri src, File dst, long totalSoFar) throws IOException {
        long size;
        try (InputStream in = cr.openInputStream(src); FileOutputStream out = new FileOutputStream(dst)) {
            if (in == null) throw new IOException("cannot read " + src);
            size = copySave(in, out, totalSoFar);
            out.getFD().sync();
        }
        long changed = changed(cr, src);
        if (changed > 0) dst.setLastModified(changed);
        return size;
    }

    /** 0 where it is not known */
    private static long changed(ContentResolver cr, Uri file) {
        if ("file".equals(file.getScheme())) return new File(file.getPath()).lastModified();
        try (android.database.Cursor c = cr.query(file, new String[] {android.provider.DocumentsContract.Document.COLUMN_LAST_MODIFIED}, null, null, null)) {
            return c != null && c.moveToFirst() ? c.getLong(0) : 0;
        } catch (RuntimeException e) {
            return 0;
        }
    }

    private static void copyIn(ContentResolver cr, Uri src, File dst) throws IOException {
        try (InputStream in = cr.openInputStream(src); FileOutputStream out = new FileOutputStream(dst)) {
            if (in == null) throw new IOException("cannot read " + src);
            copyBounded(in, out, 0, MAX_STATE_FILE, MAX_STATE_FILE);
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
        File save = Folders.save(base), keep = new File(save.getParentFile(), ASIDE);
        if (!save.exists() && keep.exists()) {
            if (!keep.renameTo(save)) throw new IOException("cannot restore the save");
            syncDir(save.getParentFile());
        }
    }

    private static void copy(InputStream in, OutputStream out) throws IOException {
        byte[] buf = new byte[1 << 20];
        for (int n; (n = in.read(buf)) > 0; ) out.write(buf, 0, n);
    }

    static final String REMOVE_GAME = "game", REMOVE_SAVE = "save", NEW_GAME = "new game";
    private static final String PENDING_REMOVE = "pending-remove";

    static List<File> gameFiles(File base, File files, File noBackup) {
        return java.util.Arrays.asList(new File(base, "game-extracting"), new File(base, "game-before-extract"), new File(base, "game"),
                new File(base, "shaders"), new File(base, "states"), new File(files, "game_icons"), new File(files, "game_font"), new File(files, "menu_sounds"),
                new File(files, "menu_bg"), new File(files, "menu_art"), new File(files, "menu_lineup"), new File(files, "drc_art"), new File(files, "level_map"), new File(files, "level_art"), new File(noBackup, "codecache"), new File(noBackup, "codecache_test"), new File(noBackup, "codecache-for-other"));
    }

    static boolean hasGameFiles(File base, File files, File noBackup) {
        File states = new File(base, "states");
        String[] saved = Folders.states(base).list((d, n) -> n.endsWith(".bin"));
        return Folders.custom(Folders.GAME) || gameFiles(base, files, noBackup).stream().anyMatch(f -> f.equals(states) ? saved != null && saved.length > 0 : f.exists());
    }

    static List<File> saveFiles(File base) {
        java.util.Set<File> all = new java.util.LinkedHashSet<>();
        for (File where : java.util.Arrays.asList(Folders.besideSave(base), base)) {
            String[] in = where.list();
            if (in != null)
                for (String n : in) {
                    if (n.endsWith(REMOVING)) n = n.substring(0, n.length() - REMOVING.length());
                    if (ASIDE_NAME.matcher(n).matches() || KEPT_FILES.matcher(n).matches()) all.add(new File(where, n));
                }
            all.add(new File(where, "save-importing"));
        }
        if (!Folders.custom(Folders.SAVE)) all.add(new File(base, "save"));
        return new ArrayList<>(all);
    }

    interface Counter { void at(int done, int total); }

    static void requestRemoval(File noBackup, String what) throws IOException {
        File tmp = new File(noBackup, PENDING_REMOVE + ".new");
        try (FileOutputStream out = new FileOutputStream(tmp)) {
            out.write(what.getBytes(java.nio.charset.StandardCharsets.UTF_8));
            out.getFD().sync();
        }
        if (!tmp.renameTo(new File(noBackup, PENDING_REMOVE))) throw new IOException("cannot store the removal request");
        syncDir(noBackup);
    }

    static String pendingRemoval(File noBackup) {
        try {
            String what = new String(Files.readAllBytes(new File(noBackup, PENDING_REMOVE).toPath()), java.nio.charset.StandardCharsets.UTF_8);
            return what.equals(REMOVE_GAME) || what.equals(REMOVE_SAVE) || what.equals(NEW_GAME) ? what : null;
        } catch (IOException none) {
            return null;
        }
    }

    static void cancelRemoval(File noBackup) { new File(noBackup, PENDING_REMOVE).delete(); }

    static List<String> runRemoval(Context c, File base, File files, File noBackup, Counter progress) throws IOException {
        String what = pendingRemoval(noBackup);
        List<String> failed = new ArrayList<>();
        if (REMOVE_SAVE.equals(what)) {
            failed = remove(saveFiles(base), progress);
            if (Folders.custom(Folders.SAVE) && !Folders.emptySave(c)) failed.add(Folders.save(base).getPath());
        } else if (REMOVE_GAME.equals(what)) {
            String states = Folders.states(base).getPath();
            boolean gone = Folders.removeGame(c);
            failed = remove(gameFiles(base, files, noBackup), progress);
            if (!gone) failed.add(states);
        }
        File marker = new File(noBackup, PENDING_REMOVE);
        if (marker.exists() && !marker.delete()) throw new IOException("cannot clear the removal request");
        syncDir(noBackup);
        return failed;
    }

    static void recoverAtStart(File base, File files, File noBackup, File game, File unpacking) {
        dropStaged(base);
        List<File> all = new ArrayList<>();
        for (File f : gameFiles(base, files, noBackup)) listTree(tombstone(f), all);
        for (File f : saveFiles(base)) listTree(tombstone(f), all);
        for (File f : all) f.delete();
        deleteTree(SetupArt.root(noBackup));
        File keep = new File(unpacking, "game-before-extract");
        if (game.exists()) deleteTree(keep);
        else if (keep.exists()) keep.renameTo(game);
    }

    private static File tombstone(File f) { return new File(f.getParentFile(), f.getName() + REMOVING); }

    private static List<String> remove(List<File> what, Counter progress) throws IOException {
        List<String> failed = new ArrayList<>();
        for (File f : what) {
            if (!exists(f)) continue;
            if (!f.renameTo(tombstone(f))) {
                failed.add(f.getPath());
                break;
            }
            syncDir(f.getParentFile());
        }
        List<File> all = new ArrayList<>();
        for (File f : what) listTree(tombstone(f), all);
        int done = 0;
        for (File f : all) {
            if (!f.delete() && exists(f)) failed.add(f.getPath());
            if (++done % 64 == 0 || done == all.size()) progress.at(done, all.size());
        }
        return failed;
    }

    private static boolean exists(File f) { return Files.exists(f.toPath(), LinkOption.NOFOLLOW_LINKS); }

    private static void listTree(File f, List<File> out) {
        if (!exists(f)) return;
        if (!Files.isSymbolicLink(f.toPath())) {
            File[] list = f.listFiles();
            if (list != null)
                for (File c : list) listTree(c, out);
        }
        out.add(f);
    }

    static void deleteOtherVersions(File dir) {
        File[] list = dir.getParentFile().listFiles();
        if (list != null)
            for (File f : list) if (!f.getName().equals(dir.getName())) deleteTree(f);
    }

    static void deleteTree(File f) {
        File[] list = f.listFiles();
        if (list != null)
            for (File c : list) deleteTree(c);
        //noinspection ResultOfMethodCallIgnored
        f.delete();
    }
}
