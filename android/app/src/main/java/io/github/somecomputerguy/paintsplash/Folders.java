package io.github.somecomputerguy.paintsplash;

import android.content.Context;
import android.content.SharedPreferences;
import android.os.Environment;
import android.os.Handler;
import android.os.HandlerThread;
import android.util.Log;

import java.io.File;
import java.io.IOException;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.util.ArrayList;
import java.util.List;
import java.util.Properties;

final class Folders {
    static final int GAME = 0, SAVE = 1, STATES = 2, SETTINGS = 3;
    static final int GOOD = 0, SAME = 1, INSIDE = 2;
    static final int DONE = 0, STOPPED = 1, NO_SPACE = 2, NOT_WRITTEN = 3;
    private static final String[] NAMES = {"game", "save", "states", "settings.properties"};
    private static final String UNWRITTEN = "unwritten";
    private static final long WRITE_AFTER_MS = 500;

    private static final String[] chosen = new String[NAMES.length];
    private static boolean loaded, settingsRead;
    private static int job = -1;

    private Folders() {}

    private static File list(Context c) { return new File(c.getNoBackupFilesDir(), "folders"); }

    private static File base(Context c) {
        File f = c.getExternalFilesDir(null);
        return f != null ? f : c.getFilesDir();
    }

    static synchronized void loadOnce(Context c) {
        if (!loaded) load(c);
    }

    static synchronized void load(Context c) {
        loaded = true;
        java.util.Arrays.fill(chosen, null);
        job = -1;
        try {
            for (String line : new String(Files.readAllBytes(list(c).toPath()), StandardCharsets.UTF_8).split("\n"))
                for (int k = 0; k < NAMES.length; k++) {
                    if (line.startsWith(NAMES[k] + "=")) chosen[k] = line.substring(NAMES[k].length() + 1);
                    else if (line.startsWith("job=" + NAMES[k] + "|")) job = k;
                }
        } catch (IOException none) {
            return;
        }
    }

    static synchronized boolean custom(int kind) { return chosen[kind] != null; }

    static synchronized int copyWaits() { return job; }

    static File in(int kind, File folder) { return new File(folder, NAMES[kind]); }

    static synchronized File at(File base, int kind) { return chosen[kind] != null ? new File(chosen[kind]) : in(kind, base); }

    static File game(File base) { return at(base, GAME); }

    static File save(File base) { return at(base, SAVE); }

    static File states(File base) { return at(base, STATES); }

    static File besideSave(File base) { return save(base).getParentFile(); }

    static boolean allowed() { return Environment.isExternalStorageManager(); }

    static List<Integer> missing(File base) {
        List<Integer> l = new ArrayList<>();
        for (int k = 0; k < NAMES.length; k++) {
            if (!custom(k)) continue;
            File f = at(base, k);
            boolean there = k == GAME ? new File(f, "code").isDirectory() && new File(f, "content").isDirectory() && new File(f, "meta").isDirectory()
                    : k == SETTINGS ? f.isFile() && f.getParentFile().canWrite() : f.isDirectory() && f.canWrite();
            if (!there || !allowed()) l.add(k);
        }
        return l;
    }

    static void start(Context c) {
        Native.foldersStart(list(c).getPath(), base(c).getPath());
        load(c);
    }

    static int fit(Context c, int kind, File to) { return Native.folderFit(list(c).getPath(), base(c).getPath(), kind, to.getPath()); }

    static boolean ours(Context c, File game) { return Native.folderOurs(list(c).getPath(), base(c).getPath(), game.getPath()); }

    static boolean use(Context c, int kind, File to) { return Native.folderUse(list(c).getPath(), base(c).getPath(), kind, to.getPath()); }

    static boolean copyLater(Context c, int kind, File to) { return Native.folderCopyLater(list(c).getPath(), base(c).getPath(), kind, to.getPath()); }

    static long[] copyNow(Context c) {
        try {
            return Native.folderCopyNow(list(c).getPath(), base(c).getPath());
        } finally {
            load(c);
        }
    }

    static List<Object[]> old(Context c) {
        List<Object[]> l = new ArrayList<>();
        for (String s : Native.foldersOld(list(c).getPath(), base(c).getPath())) l.add(new Object[] {s.charAt(0) - '0', new File(s.substring(2)), s.charAt(1) == '+'});
        return l;
    }

    static boolean dropOld(Context c, int kind, File at) { return Native.folderDropOld(list(c).getPath(), base(c).getPath(), kind, at.getPath()); }

    /** false: the save could not be put with the earlier ones and is still in place */
    static boolean startAnew(Context c) { return Native.startAnew(list(c).getPath(), base(c).getPath()); }

    static boolean emptySave(Context c) { return Native.folderEmpty(list(c).getPath(), base(c).getPath(), SAVE); }

    static boolean removeGame(Context c) {
        try {
            return Native.folderRemoveGame(list(c).getPath(), base(c).getPath());
        } finally {
            load(c);
        }
    }

    private static SharedPreferences prefs(Context c) { return c.getSharedPreferences("settings", Context.MODE_PRIVATE); }

    private static SharedPreferences state(Context c) { return c.getSharedPreferences("folders", Context.MODE_PRIVATE); }

    static void readSettings(Context c) {
        if (settingsRead) return;
        settingsRead = true;
        loadOnce(c);
        if (!custom(SETTINGS) || !allowed() || state(c).getBoolean(UNWRITTEN, false)) return;
        File f = at(null, SETTINGS);
        if (f.isFile()) read(c, f);
    }

    static boolean read(Context c, File f) {
        Properties p = new Properties();
        try (java.io.InputStream in = Files.newInputStream(f.toPath())) {
            p.load(in);
        } catch (IOException | IllegalArgumentException e) {
            Log.w("paintsplash", "settings in " + f, e);
            return false;
        }
        return p.isEmpty() || p.equals(Backup.settings(prefs(c))) || Backup.applySettings(p, prefs(c));
    }

    static boolean write(Context c, File f) {
        Properties p = Backup.settings(prefs(c));
        java.io.ByteArrayOutputStream text = new java.io.ByteArrayOutputStream();  // a Writer would leave letters outside Latin-1 as they are
        try {
            p.store(text, null);
        } catch (IOException e) {
            return false;
        }
        return Native.folderWrite(f.getPath(), text.toByteArray());
    }

    static boolean keepSettings(File f) {
        if (!f.exists()) return true;
        String day = new java.text.SimpleDateFormat("yyyyMMdd-HHmmss", java.util.Locale.ROOT).format(new java.util.Date());
        File to = new File(f.getParentFile(), "settings-before-" + day + ".properties");
        return !to.exists() && f.renameTo(to);
    }

    private static Handler writer;
    private static SharedPreferences.OnSharedPreferenceChangeListener watch;

    static synchronized void watchSettings(Context activity) {
        if (watch != null) return;
        Context c = activity.getApplicationContext();
        HandlerThread t = new HandlerThread("settings-folder");
        t.start();
        writer = new Handler(t.getLooper());
        Runnable write = () -> writeSettings(c);
        watch = (p, key) -> {
            if (!custom(SETTINGS) || key != null && !Backup.inBackup(key)) return;
            if (!state(c).getBoolean(UNWRITTEN, false)) state(c).edit().putBoolean(UNWRITTEN, true).commit();
            writer.removeCallbacks(write);
            writer.postDelayed(write, WRITE_AFTER_MS);
        };
        prefs(c).registerOnSharedPreferenceChangeListener(watch);
        if (state(c).getBoolean(UNWRITTEN, false)) writer.post(write);
    }

    private static void writeSettings(Context c) {
        if (!custom(SETTINGS)) return;
        File f = at(null, SETTINGS);
        if (f.isFile() && allowed() && write(c, f)) state(c).edit().putBoolean(UNWRITTEN, false).apply();
        else Log.w("paintsplash", "settings not written to " + f);
    }
}
