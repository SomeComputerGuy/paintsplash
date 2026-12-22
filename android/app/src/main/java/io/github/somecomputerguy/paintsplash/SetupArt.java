package io.github.somecomputerguy.paintsplash;

import android.os.Build;
import android.os.Handler;
import android.os.Looper;
import android.os.SystemClock;
import android.util.Log;

import java.io.File;
import java.io.IOException;
import java.nio.file.Files;
import java.util.ArrayList;
import java.util.Arrays;
import java.util.HashMap;
import java.util.List;
import java.util.Map;
import java.util.concurrent.CompletableFuture;
import java.util.concurrent.CountDownLatch;
import java.util.concurrent.ExecutionException;
import java.util.concurrent.ExecutorService;
import java.util.concurrent.Executors;
import java.util.concurrent.Future;
import java.util.concurrent.TimeUnit;

final class SetupArt {
    private SetupArt() {}

    private static final int POSES = 1;

    static final class Look {
        final MenuLineup.Lineup lineup;
        final MenuArt.Space space;
        final long since = SystemClock.uptimeMillis();

        Look(MenuLineup.Lineup lineup, MenuArt.Space space) {
            this.lineup = lineup;
            this.space = space;
        }
    }

    private static final ExecutorService WORK = Executors.newSingleThreadExecutor(r -> new Thread(r, "setup-art"));
    private static volatile File unpacked;
    private static Look look;
    private static int run;

    static String source(String gameDir) {
        File u = unpacked;
        return u != null ? u.getPath() : gameDir;
    }

    static boolean supported() { return Build.VERSION.SDK_INT >= Build.VERSION_CODES.TIRAMISU; }

    static File root(File noBackup) { return new File(noBackup, "setup_art"); }

    static String[] files() {
        List<String> all = new ArrayList<>(Arrays.asList(GameFont.files("")));
        all.addAll(Arrays.asList(GameIcons.files("")));
        return all.toArray(new String[0]);
    }

    static synchronized Look look() { return look; }

    static synchronized void drop() {
        run++;
        look = null;
        readBy = 0;
    }

    private static synchronized int begin() {
        drop();
        return run;
    }

    private static synchronized boolean current(int id) { return id == run; }

    static final class Import {
        private final MainActivity activity;
        private final int id = begin();
        private final File dir;
        private boolean complete;

        Import(MainActivity a) {
            activity = a;
            dir = new File(root(a.getNoBackupFilesDir()), String.valueOf(id));
        }

        String dir() { return supported() ? dir.getAbsolutePath() : null; }

        void ready() { WORK.execute(() -> complete = make(activity, id, dir)); }

        void discard() {
            synchronized (SetupArt.class) {
                if (current(id)) drop();
            }
            WORK.execute(SetupArt::forget);
        }

        void finish(String game) {
            try {
                WORK.submit(() -> {
                    if (complete) adopt(activity.getFilesDir(), dir, game);
                    else forget();
                }).get();
            } catch (InterruptedException | ExecutionException e) {
                Log.w("paintsplash", "setup art: not kept for the menu", e);
            }
        }
    }

    private static final int READ_MS = 2000;
    private static long readBy;

    static void show(MainActivity a) {
        int id;
        boolean read = look() == null && supported() && built(a.getFilesDir(), a.gameDir());
        synchronized (SetupArt.class) {
            if (look != null || !supported()) return;
            id = begin();
            if (read) readBy = SystemClock.uptimeMillis() + READ_MS;
        }
        WORK.execute(() -> make(a, id, null));
    }

    private static boolean built(File files, String game) {
        for (Map.Entry<File, String> k : keys(files, game).entrySet())
            if (!GameIcons.marker(k.getKey()).equals(k.getValue())) return false;
        return true;
    }

    static synchronized boolean soon() { return SystemClock.uptimeMillis() < readBy; }

    static void awaited(android.view.View window) {
        if (!soon()) return;
        window.getViewTreeObserver().addOnPreDrawListener(new android.view.ViewTreeObserver.OnPreDrawListener() {
            @Override
            public boolean onPreDraw() {
                if (soon()) return false;
                window.getViewTreeObserver().removeOnPreDrawListener(this);
                return true;
            }
        });
    }

    static Future<Look> kept(MainActivity a) {
        Look now = look();
        if (now != null || !supported()) return CompletableFuture.completedFuture(now);
        File files = a.getFilesDir();
        String game = a.gameDir();
        return WORK.submit(() -> {
            return built(files, game) ? read(a) : null;
        });
    }

    static Look now(Future<Look> art) {
        try {
            return art.isDone() ? art.get() : null;
        } catch (InterruptedException | ExecutionException e) {
            return null;
        }
    }

    private static Look read(MainActivity a) throws IOException, InterruptedException {
        CountDownLatch loaded = new CountDownLatch(3);
        MenuArt.prepare(a, loaded::countDown);
        GameFont.prepare(a, loaded::countDown);
        GameIcons.prepare(a, loaded::countDown);
        File files = a.getFilesDir();
        boolean lined = MenuLineup.ready(files, source(a.gameDir()));
        if (!loaded.await(60, TimeUnit.SECONDS) || !lined) return null;
        MenuLineup.Lineup lineup = figures(MenuLineup.dir(files));
        MenuArt.Art art = MenuArt.get();
        if (lineup == null || !MenuArt.canDraw(art) || GameFont.get(GameFont.POP) == null || GameIcons.get(GameIcons.VALUE) == null) return null;
        return new Look(lineup, art.space);
    }

    private static void forget() {
        MenuArt.forget();
        GameFont.forget();
        GameIcons.forget();
    }

    private static boolean make(MainActivity a, int id, File from) {
        Look got = null;
        try {
            if (!current(id)) return false;
            long start = SystemClock.elapsedRealtime();
            if (from != null) {
                forget();
                unpacked = from;
            }
            if ((got = read(a)) == null) return false;
            Log.i("paintsplash", "setup art: ready after " + (SystemClock.elapsedRealtime() - start) + " ms");
            return true;
        } catch (Throwable e) {
            Log.w("paintsplash", "setup art: cannot build", e);
            return false;
        } finally {
            if (got == null) Log.i("paintsplash", "setup art: none, " + (current(id) ? "incomplete" : "stopped"));
            unpacked = null;
            if (from != null) Backup.deleteTree(from);
            publish(id, got);
        }
    }

    private static synchronized void publish(int id, Look got) {
        if (id != run) return;
        look = got;
        if (got == null) {
            readBy = 0;
            return;
        }
        new Handler(Looper.getMainLooper()).post(() -> {
            MainActivity a = MainActivity.instance;
            if (look() != got) return;
            if (a != null && !a.isDestroyed()) a.setupArtReady();
            synchronized (SetupArt.class) {
                if (id == run) readBy = 0;
            }
        });
    }

    static void fadeIn(android.view.View v, Runnable done) {
        v.setAlpha(0);
        v.animate().alpha(1).setDuration(400).withEndAction(done);
    }

    static MenuLineup.Lineup figures(File dir) throws IOException {
        MenuLineup.Lineup all = MenuLineup.parse(Files.readAllLines(new File(dir, "lineup.txt").toPath()));
        if (all == null) return null;
        MenuLineup.Lineup l = new MenuLineup.Lineup();
        l.glowPad = all.glowPad;
        l.logo = MenuArt.read(new File(dir, "logo.img"), new int[4]);
        l.glow = MenuArt.read(new File(dir, "glow.img"), new int[4]);
        for (int i = 0; i < all.all.size(); i++) {
            MenuLineup.Figure f = few(all.all.get(i));
            if (!images(dir, i, f)) return null;
            l.all.add(f);
            if (f.row == 2) l.kamek = f;
            else (f.row == 0 ? l.top : l.bottom).add(f);
        }
        return l.logo == null || l.glow == null ? null : l;
    }

    static MenuLineup.Figure few(MenuLineup.Figure f) {
        return new MenuLineup.Figure(f.row, f.stand, f.img.length, f.walk, Arrays.copyOf(f.poses, Math.min(POSES, f.poses.length)));
    }

    private static boolean images(File dir, int index, MenuLineup.Figure f) {
        List<MenuLineup.Clip> clips = new ArrayList<>(Arrays.asList(f.poses));
        clips.add(f.walk);
        int[] box = new int[4];
        for (MenuLineup.Clip c : clips)
            for (int j : c.img) {
                if (f.img[j] != null) continue;
                f.img[j] = MenuArt.read(new File(dir, "f" + index + "_" + j + ".img"), box);
                if (f.img[j] == null) return false;
                f.wide = Math.max(f.wide, f.img[j].getWidth());
                f.tall = Math.max(f.tall, f.img[j].getHeight() - box[1]);
            }
        return true;
    }

    private static Map<File, String> keys(File files, String game) {
        Map<File, String> keys = new HashMap<>();
        keys.put(MenuArt.dir(files), MenuArt.sourceKey(game));
        keys.put(MenuLineup.dir(files), MenuLineup.sourceKey(game));
        keys.put(GameFont.dir(files), GameFont.sourceKey(game));
        keys.put(GameIcons.dir(files), GameIcons.sourceKey(GameIcons.files(game + "/")));
        return keys;
    }

    static void adopt(File files, File from, String game) {
        for (Map.Entry<File, String> k : keys(files, game).entrySet())
            if (GameIcons.marker(k.getKey()).startsWith(from.getPath() + "/")) GameIcons.mark(k.getKey(), k.getValue());
    }
}
