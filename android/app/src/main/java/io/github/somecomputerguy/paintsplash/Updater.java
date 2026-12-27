package io.github.somecomputerguy.paintsplash;

import android.app.PendingIntent;
import android.content.BroadcastReceiver;
import android.content.Context;
import android.content.Intent;
import android.content.IntentFilter;
import android.content.pm.PackageInfo;
import android.content.pm.PackageInstaller;
import android.content.pm.PackageManager;
import android.net.ConnectivityManager;
import android.os.Build;
import android.os.Handler;
import android.os.Looper;
import android.util.Log;

import java.io.File;
import java.io.FileInputStream;
import java.io.IOException;
import java.io.InputStream;
import java.io.OutputStream;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.util.Set;
import java.util.concurrent.LinkedBlockingQueue;
import java.util.concurrent.TimeUnit;

final class Updater {
    static final String AUTO = "auto_update", PRE = "update_pre", WAIT = "update_wait", FAILED = "update_failed", SKIPPED = "update_skip", FILE = "update.apk";
    static final int ALLOW = 17, INSTALL = 18;
    static final String OWN = BuildConfig.VERSION_NAME;
    private static final String PAGE = "https://github.com/SomeComputerGuy/paintsplash/releases", STATUS = BuildConfig.APPLICATION_ID + ".UPDATE_STATUS";
    private static final int NEWER = 1, NO_FILE = 2;
    private static final int START_MS = 2000, QUIET_S = 30, ANSWERED_S = 10, STOP_S = 10;
    private static final long SPARE = 50L << 20;

    private static final class Release {
        final String[] all;
        final String version, url, sha256, notes;
        final long size;
        final int state;
        final boolean prepares;

        Release(String[] f) {
            all = f;
            state = Integer.parseInt(f[0]);
            version = f[1];
            url = f[2];
            size = Long.parseLong(f[3]);
            sha256 = f[4];
            prepares = !f[5].equals("0");
            notes = f[6];
        }

        long mb() { return (size + (1 << 20) - 1) >> 20; }
    }

    private static boolean looked;
    private static java.util.function.Consumer<Updater> stands;  // the page not answered yet, for an activity built anew over it
    private static volatile Release now;
    private static volatile long done;
    private static volatile boolean installing;
    private static volatile int waits;  // seconds in front without a word from Android until "Play without updating" turns on
    private static final LinkedBlockingQueue<Intent> answers = new LinkedBlockingQueue<>();

    private final MainActivity a;
    private final Handler main = new Handler(Looper.getMainLooper());
    java.util.function.Consumer<java.util.function.Consumer<android.view.View>> page;

    Updater(MainActivity a) { this.a = a; }

    static File file(Context c) { return new File(c.getCacheDir(), FILE); }

    private static File note(Context c) { return new File(c.getNoBackupFilesDir(), "update"); }

    private static void keep(Context c, Release r, boolean go) {
        try {
            Files.write(note(c).toPath(), ((go ? "go\n" : "found\n") + String.join("\n", r.all)).getBytes(StandardCharsets.UTF_8));
        } catch (IOException e) {
            Log.w("paintsplash", "update: note " + e);
        }
    }

    private static void forget(Context c) {
        //noinspection ResultOfMethodCallIgnored
        note(c).delete();
        //noinspection ResultOfMethodCallIgnored
        file(c).delete();
    }

    static long[] progress() { return new long[] {done, now == null ? 0 : now.size}; }

    static boolean installing() { return installing; }

    static boolean canStop() { return !installing || waits == 0; }

    static void stop(Context c) {
        UpdateLoad.stop();
        if (installing) abandon(c.getPackageManager().getPackageInstaller());
    }

    private static void abandon(PackageInstaller all) {
        for (PackageInstaller.SessionInfo s : all.getMySessions())
            try {
                all.abandonSession(s.getSessionId());
            } catch (RuntimeException e) {
                Log.w("paintsplash", "update: session " + s.getSessionId() + " " + e);
            }
    }

    String runningTitle() { return a.getString(R.string.update_running, now.version); }

    private String stoppedTitle() { return a.getString(R.string.update_stopped, now.version); }

    String runningText() { return a.getString(R.string.update_closes) + "\n" + a.getString(R.string.update_states); }

    private boolean gone() { return a.isFinishing() || a.isDestroyed(); }

    boolean atStart(boolean restarted) {
        if (!BuildConfig.UPDATES || MainActivity.safeStart || ControllerSetup.active) return false;
        if (stands != null) {
            stands.accept(this);
            return true;
        }
        if (looked) return false;
        if (!a.prefs.contains(AUTO)) {
            question();
            return true;
        }
        looked = true;
        boolean auto = a.prefs.getBoolean(AUTO, false);
        Release kept = null;
        try {
            String[] n = new String(Files.readAllBytes(note(a).toPath()), StandardCharsets.UTF_8).split("\n", 2);
            Release r = new Release(n[1].split("\n", 7));
            boolean newer = Native.updateNewer(r.version, OWN);
            if (newer && n[0].equals("go")) {
                SetupArt.show(a);
                begin(r);
                return true;
            }
            if (newer && auto && !skipped(r) && (a.prefs.getBoolean(PRE, false) || !r.version.contains("-"))) kept = r;
        } catch (IOException | RuntimeException none) {
        }
        if (kept == null) forget(a);
        if (restarted || !auto) return false;
        look(kept);
        return true;
    }

    private void question() {
        SetupArt.show(a);
        ask(Updater::question, a.getString(R.string.update_ask_title), a.getString(R.string.update_ask_text), R.string.update_no, () -> answer(false), R.string.update_yes, () -> answer(true), false);
    }

    private void answer(boolean on) {
        a.prefs.edit().putBoolean(AUTO, on).commit();
        start();
    }

    private void start() {
        page = null;
        stands = null;
        a.checkAndStart();
    }

    private void ask(java.util.function.Consumer<Updater> again, String title, String text, int left, Runnable no, int right, Runnable yes, boolean offer) {
        stands = again;
        page = show -> a.showQuestion(title + "\n\n" + text, left, no, right, yes, offer ? () -> notes(null) : null, offer ? this::skip : null, show);
        a.showPage(page);
    }

    private void look(Release kept) {
        SetupArt.show(a);
        stands = u -> u.look(kept);
        page = a::showLooking;
        a.showPage(page);
        Context app = a.getApplicationContext();
        android.content.SharedPreferences prefs = a.prefs;
        boolean pre = prefs.getBoolean(PRE, false);
        boolean[] over = {false};
        Runnable late = () -> {
            over[0] = true;
            if (!gone()) found(online() ? kept : null);
        };
        main.postDelayed(late, START_MS);
        new Thread(() -> {
            Release r = null;
            try {
                r = check(prefs, pre);
            } catch (UpdateLoad.Limited e) {
                r = online() ? kept : null;
            } catch (IOException | RuntimeException e) {
                Log.i("paintsplash", "update: " + e);
            }
            Release seen = r, found = r != null && r.state == NEWER && !skipped(r) ? r : null;
            main.post(() -> {
                if (over[0]) {
                    if (kept == null && found != null) keep(app, found, false);
                    return;
                }
                main.removeCallbacks(late);
                if (seen != null && seen.state == 0) forget(app);
                if (!gone()) found(found);
            });
        }, "update").start();
    }

    /** the version that wrote the list, then the skipped ones: another version starts with an empty list */
    private String skipList() {
        String list = a.prefs.getString(SKIPPED, "");
        return list.startsWith(OWN + " ") ? list : OWN;
    }

    private boolean skipped(Release r) { return r.version.equals(a.prefs.getString(FAILED, "")) || (skipList() + " ").contains(" " + r.version + " "); }

    private boolean online() { return a.getSystemService(ConnectivityManager.class).getActiveNetwork() != null; }

    private boolean mobile() { return a.getSystemService(ConnectivityManager.class).isActiveNetworkMetered(); }

    private static Release check(android.content.SharedPreferences prefs, boolean pre) throws IOException {
        try {
            return new Release(UpdateLoad.check(OWN, pre, prefs.getLong(WAIT, 0)));
        } catch (UpdateLoad.Limited e) {
            prefs.edit().putLong(WAIT, e.again).apply();
            throw e;
        }
    }

    private String about(Release r) {
        return a.getString(R.string.update_new_text, OWN, r.mb())
                + (r.prepares ? "\n\n" + a.getString(R.string.update_maybe_whole) : "")
                + (mobile() ? (r.prepares ? "\n" : "\n\n") + a.getString(R.string.update_mobile) : "") + "\n\n" + a.getString(R.string.update_states);
    }

    private void found(Release r) {
        now = r;
        if (r == null) start();
        else ask(u -> u.found(r), a.getString(R.string.update_new_title, r.version), about(r), R.string.cs_offer_later, this::later, R.string.update_go, () -> begin(r), true);
    }

    private void notes(Runnable back) {
        GameDialog d = new GameDialog(a).title(R.string.update_notes).message(now.notes).reader().button(R.string.opt_ok, null);
        if (back != null) d.setOnDismissListener(x -> back.run());
        d.show();
    }

    private void later() {
        forget(a);
        start();
    }

    private void skip() {
        a.prefs.edit().putString(SKIPPED, skipList() + " " + now.version).apply();
        later();
    }

    private void begin(Release r) {
        now = r;
        done = 0;
        installing = false;
        waits = QUIET_S;
        keep(a, r, false);
        if (!a.getPackageManager().canRequestPackageInstalls()) {
            ask(u -> u.begin(r), a.getString(R.string.update_new_title, r.version), a.getString(a.tv ? R.string.update_allow_text_tv : R.string.update_allow_text)
                    + (Build.VERSION.SDK_INT < 31 ? "\n\n" + a.getString(R.string.update_allow_closes) : ""), R.string.cs_offer_later, this::later, R.string.update_allow, this::openList, false);
            return;
        }
        File to = file(a);
        if (free() < need(r)) {
            full(r);
            return;
        }
        Context app = a.getApplicationContext();
        if (WorkService.Work.start(a, WorkService.Work.UPDATE, () -> load(app, r, to))) {
            page = null;
            stands = null;
            a.showWorkScreen(WorkService.Work.UPDATE);
        }
    }

    private long free() { return new android.os.StatFs(a.getCacheDir().getPath()).getAvailableBytes() + file(a).length(); }

    private static long need(Release r) { return 2 * r.size + SPARE; }

    private void full(Release r) { problem(a.getString(R.string.space_title), a.spaceText(need(r), free())); }

    private void openList() {
        if (!a.folderPage.openAccess(ALLOW, android.provider.Settings.ACTION_MANAGE_UNKNOWN_APP_SOURCES, android.provider.Settings.ACTION_MANAGE_UNKNOWN_APP_SOURCES)) blocked();
        else keep(a, now, true);
    }

    private void problem(String title, String text) {
        ask(u -> u.problem(title, text), title, text, R.string.cs_offer_later, this::later, R.string.folder_try_again, () -> begin(now), false);
    }

    private void failed(String text) {
        a.prefs.edit().putString(FAILED, now.version).apply();
        problem(stoppedTitle(), text);
    }

    private void blocked() { failed(a.getString(R.string.update_blocked, PAGE)); }

    private static String load(Context c, Release r, File to) {
        try {
            if (!UpdateLoad.holds(to, r.size, r.sha256) && !UpdateLoad.file(r.url, to, r.size, r.sha256, (n, all) -> {
                done = n;
                return !WorkService.Work.stopping();
            })) return null;
            done = r.size;
            genuine(c, to);
            installing = !WorkService.Work.stopping();
            return installing && Build.VERSION.SDK_INT >= 31 ? install(c, to) : null;
        } catch (UpdateLoad.NotGenuine e) {
            Log.w("paintsplash", "update refused: " + e.getMessage());
            //noinspection ResultOfMethodCallIgnored
            to.delete();
            return "bad";
        } catch (IOException | RuntimeException e) {
            Log.w("paintsplash", "update: " + e);
            return installing ? "install" : "load";
        }
    }

    private static Set<android.content.pm.Signature> signers(PackageInfo p) {
        return p.signingInfo == null || p.signingInfo.getApkContentsSigners() == null ? Set.of() : Set.of(p.signingInfo.getApkContentsSigners());
    }

    private static void genuine(Context c, File apk) throws IOException {
        PackageManager pm = c.getPackageManager();
        PackageInfo p = pm.getPackageArchiveInfo(apk.getPath(), PackageManager.GET_SIGNING_CERTIFICATES), own;
        try {
            own = pm.getPackageInfo(c.getPackageName(), PackageManager.GET_SIGNING_CERTIFICATES);
        } catch (PackageManager.NameNotFoundException e) {
            throw new IOException(e);
        }
        if (p == null) throw new UpdateLoad.NotGenuine("no app");
        if (!c.getPackageName().equals(p.packageName)) throw new UpdateLoad.NotGenuine("app " + p.packageName);
        if (p.getLongVersionCode() <= own.getLongVersionCode()) throw new UpdateLoad.NotGenuine("version code " + p.getLongVersionCode() + ", not above " + own.getLongVersionCode());
        if (signers(p).isEmpty() || !signers(p).equals(signers(own))) throw new UpdateLoad.NotGenuine("certificate");
    }

    private static volatile Intent confirm;

    @android.annotation.TargetApi(31)
    private static String install(Context c, File apk) throws IOException {
        PackageInstaller all = c.getPackageManager().getPackageInstaller();
        abandon(all);
        PackageInstaller.SessionParams p = new PackageInstaller.SessionParams(PackageInstaller.SessionParams.MODE_FULL_INSTALL);
        p.setAppPackageName(c.getPackageName());
        p.setSize(apk.length());
        p.setRequireUserAction(PackageInstaller.SessionParams.USER_ACTION_NOT_REQUIRED);
        answers.clear();
        BroadcastReceiver receiver = new BroadcastReceiver() {
            @Override
            public void onReceive(Context x, Intent i) { answers.add(i); }
        };
        int id = all.createSession(p);
        c.registerReceiver(receiver, new IntentFilter(STATUS), Context.RECEIVER_NOT_EXPORTED);
        try (PackageInstaller.Session s = all.openSession(id)) {
            try (InputStream in = new FileInputStream(apk); OutputStream out = s.openWrite("base.apk", 0, apk.length())) {
                byte[] b = new byte[1 << 16];
                for (int n; (n = in.read(b)) > 0; ) out.write(b, 0, n);
                s.fsync(out);
            }
            s.commit(PendingIntent.getBroadcast(c, 0, new Intent(STATUS).setPackage(c.getPackageName()), PendingIntent.FLAG_MUTABLE | PendingIntent.FLAG_UPDATE_CURRENT).getIntentSender());
            for (int stopped = 0; ; ) {
                Intent i = answers.poll(1, TimeUnit.SECONDS);
                if (i == null) {
                    MainActivity a = MainActivity.instance;
                    if (waits > 0 && a != null && a.inFront()) waits--;
                    if (WorkService.Work.stopping() && ++stopped == STOP_S) return "refused";
                    continue;
                }
                if (i.getIntExtra(PackageInstaller.EXTRA_SESSION_ID, id) != id) continue;
                int is = i.getIntExtra(PackageInstaller.EXTRA_STATUS, PackageInstaller.STATUS_FAILURE);
                Log.i("paintsplash", "update: install status " + is + " " + i.getStringExtra(PackageInstaller.EXTRA_STATUS_MESSAGE));
                if (is == PackageInstaller.STATUS_PENDING_USER_ACTION) {
                    if (WorkService.Work.stopping()) {
                        abandon(all);
                        return "refused";
                    }
                    waits = ANSWERED_S;
                    confirm = i.getParcelableExtra(Intent.EXTRA_INTENT);
                    if (confirm == null) return "blocked";
                    new Handler(Looper.getMainLooper()).post(() -> {
                        if (MainActivity.instance != null) MainActivity.instance.updater.resumed();
                    });
                    continue;
                }
                boolean developer = i.hasExtra(PackageInstaller.EXTRA_DEVELOPER_VERIFICATION_FAILURE_REASON);
                return is == PackageInstaller.STATUS_SUCCESS ? null : is == PackageInstaller.STATUS_FAILURE_BLOCKED || developer ? "blocked"
                        : is == PackageInstaller.STATUS_FAILURE_ABORTED ? "refused" : is == PackageInstaller.STATUS_FAILURE_STORAGE ? "storage" : "install";
            }
        } catch (InterruptedException e) {
            throw new IOException(e);
        } finally {
            confirm = null;
            c.unregisterReceiver(receiver);
        }
    }

    void resumed() {
        Intent i = confirm;
        if (i == null || !a.inFront() || WorkService.Work.stopping()) return;
        confirm = null;
        try {
            a.startActivity(i);
        } catch (android.content.ActivityNotFoundException | SecurityException e) {
            Log.w("paintsplash", "update: question " + e);
            answers.add(new Intent().putExtra(PackageInstaller.EXTRA_STATUS, PackageInstaller.STATUS_FAILURE_BLOCKED));
        }
    }

    private void refused() {
        keep(a, now, false);
        ask(Updater::refused, stoppedTitle(), a.getString(R.string.update_refused), R.string.cs_offer_later, this::start, R.string.folder_try_again, () -> begin(now), false);
    }

    void finished(String err, boolean cancelled) {
        if (now == null) start();
        else if (cancelled) later();
        else if (err != null) {
            if (err.equals("refused")) refused();
            else if (err.equals("blocked")) blocked();
            else if (err.equals("storage") || !err.equals("bad") && free() < need(now)) full(now);
            else if (err.equals("install")) failed(a.getString(R.string.update_failed, OWN));
            else if (err.equals("bad")) failed(a.getString(R.string.update_bad));
            else problem(stoppedTitle(), a.getString(R.string.update_lost));
        } else if (Build.VERSION.SDK_INT < 31) {
            Intent i = new Intent(Intent.ACTION_VIEW).setDataAndType(CrashLogProvider.uri(file(a)), CrashLogProvider.APK).addFlags(Intent.FLAG_GRANT_READ_URI_PERMISSION)
                    .putExtra(Intent.EXTRA_RETURN_RESULT, true);
            try {
                a.startActivityForResult(i, INSTALL);
            } catch (android.content.ActivityNotFoundException | SecurityException e) {
                blocked();
            }
        }
    }

    void back(int request, int result) {
        if (now == null || WorkService.Work.running() != 0 || a.gameStarted()) return;
        if (request == INSTALL) {
            if (result != android.app.Activity.RESULT_OK) finished(result == android.app.Activity.RESULT_CANCELED ? "refused" : "install", false);
        } else if (a.getPackageManager().canRequestPackageInstalls()) begin(now);
        else keep(a, now, false);
    }

    void ask() {
        GameDialog d = new GameDialog(a).title(R.string.opt_check_updates).message(R.string.update_looking).button(R.string.opt_cancel, null);
        d.show();
        android.content.SharedPreferences prefs = a.prefs;
        new Thread(() -> {
            Release r = null;
            String problem = null;
            try {
                r = check(prefs, prefs.getBoolean(PRE, false));
            } catch (UpdateLoad.Limited e) {
                problem = a.getString(R.string.update_limited, Math.max(1, (e.again - System.currentTimeMillis() / 1000 + 59) / 60));
            } catch (IOException | RuntimeException e) {
                Log.i("paintsplash", "update: " + e);
            }
            Release found = r;
            String text = problem != null ? problem : r == null || r.state > NO_FILE ? a.getString(R.string.update_offline)
                    : r.state == NO_FILE ? a.getString(R.string.update_no_file, r.version) : a.getString(R.string.update_newest, OWN);
            main.post(() -> {
                if (gone() || !d.isShowing()) return;
                d.dismiss();
                if (found != null && found.state == NEWER) offer(found);
                else new GameDialog(a).title(R.string.opt_check_updates).message(text).button(R.string.opt_ok, null).show();
            });
        }, "update").start();
    }

    private void offer(Release r) {
        now = r;
        new GameDialog(a).title(a.getString(R.string.update_new_title, r.version)).message(about(r))
                .button(R.string.update_notes, () -> notes(() -> offer(r)))
                .button(R.string.cs_offer_later, null).dismisses()
                .button(R.string.update_go, () -> new GameDialog(a).title(R.string.update_saved_title).message(R.string.update_saved_text)
                        .button(R.string.opt_back, null).dismisses()
                        .button(R.string.update_go, () -> {
                            keep(a, r, true);
                            a.restartFresh();
                        }).show()).show();
    }
}
