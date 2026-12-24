package io.github.somecomputerguy.paintsplash;

import android.content.Context;
import android.content.SharedPreferences;
import android.util.Log;

import java.io.File;
import java.io.FileOutputStream;
import java.io.IOException;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;

final class FrontMark {
    private FrontMark() {}

    static final String ENDS = "bad_ends";

    private static boolean there;

    static File file(Context c) { return new File(c.getNoBackupFilesDir(), "game_in_front"); }

    static void put(Context c, SharedPreferences prefs, boolean front) {
        if (front == there) return;
        there = front;
        if (front) {
            try (FileOutputStream out = new FileOutputStream(file(c))) {
                out.write(updated(c).getBytes(StandardCharsets.UTF_8));
            } catch (IOException e) {
                Log.w("paintsplash", "front mark: " + e);
            }
            return;
        }
        //noinspection ResultOfMethodCallIgnored
        file(c).delete();
        if (!MainActivity.safeStart && prefs.contains(ENDS)) prefs.edit().remove(ENDS).commit();
    }

    static boolean take(Context c) {
        File f = file(c);
        if (!f.exists()) return false;
        String at = "";
        try {
            at = new String(Files.readAllBytes(f.toPath()), StandardCharsets.UTF_8);
        } catch (IOException ignored) {
        }
        //noinspection ResultOfMethodCallIgnored
        f.delete();
        return at.isEmpty() || at.equals(updated(c));
    }

    private static String updated(Context c) { return String.valueOf(CrashLogs.updatedAt(c)); }
}
