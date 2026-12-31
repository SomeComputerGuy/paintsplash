package io.github.somecomputerguy.paintsplash;

import android.os.Handler;
import android.os.Looper;

import java.io.File;

final class GameCheck {
    static final String[] TITLE_IDS = {"000500001F600900", "000500001F600A00", "000500001F600B00"};
    static final String[] RELEASES = {"CS-JPN", "CS-USA", "CS-EUR"};

    static String release(File game) {
        int i = java.util.Arrays.asList(TITLE_IDS).indexOf(title(game));
        return i < 0 ? "" : RELEASES[i];
    }

    static String title(File game) {
        try {
            String x = new String(java.nio.file.Files.readAllBytes(new File(game, "meta/meta.xml").toPath()), java.nio.charset.StandardCharsets.UTF_8);
            java.util.regex.Matcher id = java.util.regex.Pattern.compile("<title_id[^>]*>([0-9A-Fa-f]+)<").matcher(x);
            if (id.find())
                for (int i = 0; i < TITLE_IDS.length; i++)
                    if (id.group(1).equalsIgnoreCase(TITLE_IDS[i])) return TITLE_IDS[i];
        } catch (java.io.IOException ignored) {
        }
        return "";
    }

    final boolean list, same, cancelled;
    final int listed, missing, damaged, changed;

    GameCheck(int[] r) {
        list = r[0] != 0;
        same = r[1] != 0;
        cancelled = r[2] != 0;
        listed = r[3];
        missing = r[4];
        damaged = r[5];
        changed = r[6];
    }

    boolean complete() { return list && missing == 0 && damaged == 0; }

    boolean worseThan(GameCheck o) { return list != o.list ? o.list : missing + damaged > o.missing + o.damaged; }

    static GameCheck of(File game, boolean read) { return new GameCheck(Native.checkFiles(game.getAbsolutePath(), read)); }

    private static GameCheck setup;
    private static boolean kept, stands;  // stands: the question after the setup is not answered yet

    static boolean keepPresent(File unpacked, File present) {
        if (Native.checkGame(unpacked.getAbsolutePath()) != null) return false;
        GameCheck now = of(unpacked, false);
        boolean keep = !now.complete() && Native.checkGame(present.getAbsolutePath()) == null && now.worseThan(of(present, false));
        synchronized (GameCheck.class) {
            setup = now;
            kept = keep;
        }
        return keep;
    }

    static synchronized boolean setupComplete() { return setup == null || setup.complete(); }

    static synchronized boolean setupStands() { return stands; }

    private static synchronized void setupAnswered() {
        setup = null;
        stands = false;
    }

    static void afterSetup(MainActivity a, Runnable go) {
        GameCheck r;
        boolean k;
        synchronized (GameCheck.class) {
            r = setup;
            k = kept;
            stands = r != null && !r.complete();
        }
        if (r == null || r.complete()) {
            setupAnswered();
            go.run();
            return;
        }
        GameDialog d = new GameDialog(a).title(R.string.check_incomplete).cancelable(false)
                .message(r.counts(a) + "\n\n" + a.getString(k ? R.string.check_kept : R.string.check_setup))
                .button(R.string.check_other_file, () -> {
                    setupAnswered();
                    a.importAgain();
                });
        if (!k) d.primary();
        d.button(k ? R.string.crash_start_game : R.string.check_continue, () -> {
            setupAnswered();
            go.run();
        }).show();
    }

    private String counts(MainActivity a) {
        if (!list) return a.getString(R.string.check_no_list);
        String m = missing > 0 ? a.getString(R.string.check_missing, missing, listed) : "";
        String d = damaged > 0 ? a.getString(R.string.check_damaged, damaged) : "";
        return m + (m.isEmpty() || d.isEmpty() ? "" : "\n") + d;
    }

    static void ask(MainActivity a, Runnable back) {
        String text = a.getString(R.string.check_running);
        boolean[] over = {false};
        GameDialog d = new GameDialog(a).title(R.string.opt_check_files).message(text).cancelable(false)
                .button(R.string.work_stop, Native::checkCancel).destructive();
        d.show();
        Handler h = new Handler(Looper.getMainLooper());
        h.postDelayed(new Runnable() {
            @Override
            public void run() {
                if (over[0] || a.isDestroyed()) return;
                long[] p = Native.checkProgress();
                if (p[1] > 0) d.setMessage(text + "\n\n" + a.getString(R.string.extract_detail_short, p[0] / 1048576, p[1] / 1048576));
                h.postDelayed(this, 250);
            }
        }, 250);
        File game = new File(a.gameDir());
        new Thread(() -> {
            GameCheck r = of(game, true);
            h.post(() -> {
                over[0] = true;
                if (a.isFinishing() || a.isDestroyed()) return;
                d.dismiss();
                if (!r.cancelled) r.show(a, back);
                else if (back != null) back.run();
            });
        }, "game-check").start();
    }

    private void show(MainActivity a, Runnable back) {
        boolean good = complete() && same;
        GameDialog d = new GameDialog(a).title(complete() ? R.string.opt_check_files : R.string.check_incomplete).cancelable(false)
                .message(good ? a.getString(R.string.check_ok, listed)
                        : complete() ? a.getString(R.string.check_changed, listed) : counts(a) + "\n\n" + a.getString(R.string.check_repair));
        if (!good) d.button(R.string.check_import, a::importAgain);
        d.button(R.string.opt_ok, back).show();
    }
}
