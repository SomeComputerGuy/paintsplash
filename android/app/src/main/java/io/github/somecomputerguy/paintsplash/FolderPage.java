package io.github.somecomputerguy.paintsplash;

import android.content.Intent;
import android.net.Uri;
import android.os.Environment;
import android.os.SystemClock;
import android.os.storage.StorageManager;
import android.os.storage.StorageVolume;
import android.provider.DocumentsContract;
import android.provider.Settings;
import android.util.Log;

import java.io.File;
import java.util.List;

final class FolderPage {
    static final int[] LABELS = {R.string.opt_group_files, R.string.folder_save, R.string.opt_page_states, R.string.backup_import_settings};
    private static final long PAGE_AFTER_MS = 1000, PAGE_STAYS_MS = 1500;
    private static int asked = -1;

    private final MainActivity a;

    FolderPage(MainActivity a) { this.a = a; }

    private File standard(int kind) { return Folders.in(kind, a.baseDir()); }

    private File at(int kind) { return Folders.at(a.baseDir(), kind); }

    String place(int kind) { return kind == Folders.SETTINGS && !Folders.custom(kind) ? a.getString(R.string.folder_in_app) : shown(at(kind)); }

    String shown(File f) {
        StorageVolume v = a.getSystemService(StorageManager.class).getStorageVolume(f);
        File top = v == null ? null : v.getDirectory();
        return top != null && (f.equals(top) || f.getPath().startsWith(top.getPath() + "/")) ? v.getDescription(a) + f.getPath().substring(top.getPath().length()) : f.getPath();
    }

    private String day(long at) {
        java.util.Locale l = a.getResources().getConfiguration().getLocales().get(0);
        return new java.text.SimpleDateFormat(android.text.format.DateFormat.getBestDateTimePattern(l, "yMMMdHHmm"), l).format(new java.util.Date(at));
    }

    private static long time(int kind, File f) { return kind == Folders.SETTINGS ? f.lastModified() : Native.folderChanged(kind, f.getPath()) * 1000; }

    private String changed(int kind, File f) { return day(time(kind, f)); }

    private GameDialog both(int kind, File to, File now, String nowPlace, String more) {
        long there = time(kind, to), here = time(kind, now);
        String a1 = day(there), b1 = day(here);
        if (there > here + 2000) a1 = a.getString(R.string.folder_newer, a1);
        if (here > there + 2000) b1 = a.getString(R.string.folder_newer, b1);
        return new GameDialog(a).title(R.string.folder_both_title).message(a.getString(R.string.folder_there, shown(to), a1, b1, nowPlace) + more)
                .button(R.string.opt_cancel, null).primary();
    }

    void changeTo(int kind, File to) {
        if (kind == Folders.SETTINGS) changeSettings(to);
        else change(kind, to);
    }

    private void tell(CharSequence text) { new GameDialog(a).title(R.string.folders_title).message(text).button(R.string.opt_ok, null).show(); }

    private void tell(int text) { tell(a.getText(text)); }

    void show(int kind) {
        GameDialog d = new GameDialog(a).title(LABELS[kind]).button(R.string.opt_cancel, null)
                .message(a.getString(R.string.folder_now, place(kind)) + (Folders.custom(kind) ? "" : "\n\n" + a.getString(R.string.folder_uninstall))
                        + (kind == Folders.SETTINGS && Folders.custom(kind) ? "\n\n" + a.getString(R.string.folder_settings_info) : ""));
        if (Folders.custom(kind)) d.button(R.string.folder_usual, () -> toStandard(kind));
        d.button(R.string.folder_choose, () -> choose(kind)).show();
    }

    private void toStandard(int kind) {
        if (kind == Folders.SETTINGS)
            new GameDialog(a).title(R.string.folder_change_title).message(a.getString(R.string.folder_settings_back, shown(at(kind))))
                    .button(R.string.opt_cancel, null)
                    .button(R.string.folder_change, () -> {
                        if (Folders.use(a, kind, standard(kind))) Folders.load(a);
                        else tell(R.string.folder_not_saved);
                        a.folderMenu.run();
                    }).show();
        else if (kind == Folders.GAME && holds(kind, standard(kind))) askGame(standard(kind));
        else change(kind, standard(kind));
    }

    private void choose(int kind) {
        asked = kind;
        if (Folders.allowed()) pick();
        else new GameDialog(a).title(R.string.folder_allow_title).message(R.string.folder_allow_text)
                .button(R.string.opt_cancel, null)
                .button(R.string.folder_allow, this::askAccess).show();
    }

    private void pick() { a.startPicker(new Intent(Intent.ACTION_OPEN_DOCUMENT_TREE), MainActivity.PICK_FOLDER); }

    void askAccess() {
        if (!openAccess(MainActivity.ALLOW_FOLDERS)) tell(R.string.folder_no_access_page);
    }

    boolean openAccess(int request) { return openAccess(request, Settings.ACTION_MANAGE_APP_ALL_FILES_ACCESS_PERMISSION, Settings.ACTION_MANAGE_ALL_FILES_ACCESS_PERMISSION); }

    boolean openAccess(int request, String own, String all) {
        for (Intent i : new Intent[] {new Intent(own, Uri.fromParts("package", a.getPackageName(), null)), new Intent(all)})
            try {
                if (MainActivity.stub(a, i)) continue;
                a.startActivityForResult(i, request);
                return true;
            } catch (android.content.ActivityNotFoundException | SecurityException e) {
                Log.w("paintsplash", own + ": " + e);
            }
        return false;
    }

    void back(boolean picked, Uri tree) {
        int kind = asked;
        if (!picked) {
            if (kind < 0) {
                if (Folders.allowed()) tryAgain();
            } else if (Folders.allowed()) pick();
            else tell(R.string.folder_not_allowed);
            return;
        }
        asked = -1;
        if (tree == null || kind < 0) return;
        File f = path(tree);
        if (f == null) {
            tell(R.string.folder_not_local);
            return;
        }
        if (kind == Folders.SAVE && Backup.isEarlier(f)) {
            a.importCemu(tree);
            return;
        }
        File base = new File(Native.folderBase(kind, f.getPath()));
        if (kind == Folders.GAME) changeGame(base);
        else if (kind == Folders.SETTINGS) changeSettings(new File(base, Folders.in(kind, base).getName()));
        else change(kind, Folders.in(kind, base));
    }

    private File path(Uri tree) {
        if ("file".equals(tree.getScheme())) return new File(tree.getPath());
        String id = DocumentsContract.getTreeDocumentId(tree), from = tree.getAuthority();
        if ("com.android.providers.downloads.documents".equals(from)) {
            if (id.startsWith("raw:")) return new File(id.substring(4));
            return id.equals("downloads") ? Environment.getExternalStoragePublicDirectory(Environment.DIRECTORY_DOWNLOADS) : null;
        }
        int colon = id.indexOf(':');
        if (!"com.android.externalstorage.documents".equals(from) || colon < 0) return null;
        String volume = id.substring(0, colon), rest = id.substring(colon + 1);
        File top = null;
        if (volume.equals("primary")) top = Environment.getExternalStorageDirectory();
        else if (volume.equals("home")) top = Environment.getExternalStoragePublicDirectory(Environment.DIRECTORY_DOCUMENTS);
        else for (StorageVolume v : a.getSystemService(StorageManager.class).getStorageVolumes()) if (volume.equalsIgnoreCase(v.getUuid())) top = v.getDirectory();
        return top == null ? null : rest.isEmpty() ? top : new File(top, rest);
    }

    private static boolean holds(int kind, File f) { return Native.folderHolds(kind, f.getPath()); }

    private boolean fits(int kind, File to) {
        int fit = Folders.fit(a, kind, to);
        if (fit == Folders.GOOD) return true;
        tell(fit == Folders.SAME ? a.getString(R.string.folder_same)
                : a.getString(fit == Folders.INSIDE ? R.string.folder_inside : R.string.folder_read_only, shown(to.getParentFile())));
        return false;
    }

    private GameDialog question(String words) {
        return new GameDialog(a).message(words + "\n\n" + a.getString(R.string.folder_restart)).button(R.string.opt_cancel, null);
    }

    private void use(int kind, File to) {
        if (Folders.use(a, kind, to)) a.restartFresh();
        else tell(R.string.folder_not_saved);
    }

    private void copyTo(int kind, File to) {
        if (Folders.copyLater(a, kind, to)) a.restartFresh();
        else tell(R.string.folder_not_saved);
    }

    private void change(int kind, File to) {
        File now = at(kind);
        if (!fits(kind, to)) return;
        boolean there = holds(kind, to), mine = holds(kind, now);
        String[] files = to.list();
        if (kind == Folders.GAME && !there && files != null && files.length > 0) {
            tell(a.getString(R.string.folder_other_files, shown(to)));
            return;
        }
        String use = a.getString(R.string.folder_use, shown(to));
        if (!there && !mine) {
            question(use).title(R.string.folder_change_title).button(R.string.folder_change, () -> use(kind, to)).show();
        } else if (!there) {
            long mb = (Native.folderSize(kind, now.getPath()) + (1 << 20) - 1) >> 20;
            boolean stays = kind != Folders.GAME || Folders.ours(a, now);
            question(use + "\n\n" + a.getString(R.string.folder_copied, String.valueOf(mb)) + " " + a.getString(stays ? R.string.folder_old_stay : R.string.folder_own_stay, shown(now)))
                    .title(R.string.folder_change_title).button(R.string.folder_change, () -> copyTo(kind, to)).show();
        } else if (!mine) {
            question(a.getString(R.string.folder_there_only, shown(to), changed(kind, to))).title(R.string.folder_change_title)
                    .button(R.string.folder_use_those, () -> use(kind, to)).show();
        } else {
            both(kind, to, now, shown(now), "\n\n" + a.getString(R.string.folder_restart))
                    .button(R.string.folder_use_those, () -> use(kind, to)).button(R.string.folder_copy_mine, () -> copyTo(kind, to)).show();
        }
    }

    private void changeGame(File chosen) {
        for (File game : new File[] {chosen, Folders.in(Folders.GAME, chosen)})
            if (holds(Folders.GAME, game)) {
                askGame(game);
                return;
            }
        change(Folders.GAME, Folders.in(Folders.GAME, chosen));
    }

    private void askGame(File game) {
        if (game.equals(at(Folders.GAME))) tell(R.string.folder_same);
        else if (Native.checkGame(game.getPath()) != null) tell(R.string.folder_wrong_game);
        else question(a.getString(R.string.folder_game_there, shown(game), shown(at(Folders.GAME)))).title(R.string.folder_change_title)
                .button(R.string.folder_use_those, () -> use(Folders.GAME, game)).show();
    }

    private void changeSettings(File to) {
        if (!fits(Folders.SETTINGS, to)) return;
        Runnable mine = () -> {
            boolean ok = Folders.keepSettings(to) && Folders.write(a, to) && Folders.use(a, Folders.SETTINGS, to);
            if (ok) Folders.load(a);
            else tell(R.string.folder_not_saved);
            a.folderMenu.run();
        };
        if (!to.exists()) {
            new GameDialog(a).title(R.string.folder_change_title).message(a.getString(R.string.folder_use, shown(to)) + "\n\n" + a.getString(R.string.folder_settings_info))
                    .button(R.string.opt_cancel, null).button(R.string.folder_change, mine).show();
            return;
        }
        File now = Folders.custom(Folders.SETTINGS) ? at(Folders.SETTINGS) : new File(a.getDataDir(), "shared_prefs/settings.xml");
        both(Folders.SETTINGS, to, now, place(Folders.SETTINGS), "")
                .button(R.string.folder_use_those, () -> {
                    if (Folders.read(a, to) && Folders.use(a, Folders.SETTINGS, to)) a.restartFresh();
                    else tell(R.string.folder_settings_bad);
                })
                .button(R.string.folder_copy_mine, mine).show();
    }

    void deleteOld(int kind, File old) {
        new GameDialog(a).title(R.string.folder_old_title).message(a.getString(R.string.folder_old_text, shown(old)))
                .button(R.string.opt_cancel, null)
                .button(R.string.delete_save_go, () -> a.withProgress(R.string.folder_deleting, () -> Folders.dropOld(a, kind, old) ? "" : "!", r -> {
                    a.folderMenu.run();
                    if (!r.isEmpty()) tell(R.string.folder_not_deleted);
                })).destructive().show();
    }

    CharSequence missingText(List<Integer> missing) {
        StringBuilder where = new StringBuilder();
        for (int kind : missing) where.append(where.length() == 0 ? "" : "\n").append(a.getString(LABELS[kind])).append(": ").append(shown(at(kind)));
        android.text.SpannableStringBuilder t = new android.text.SpannableStringBuilder(a.getString(Folders.allowed() ? R.string.folder_missing_title : R.string.folder_allow_title));
        t.setSpan(new android.text.style.StyleSpan(android.graphics.Typeface.BOLD), 0, t.length(), 0);
        t.setSpan(new android.text.style.RelativeSizeSpan(1.2f), 0, t.length(), 0);
        return t.append("\n\n").append(Folders.allowed() ? a.getString(R.string.folder_missing_text, where) : where + "\n\n" + a.getString(R.string.folder_missing_allow));
    }

    void tryAgain() {
        if (Folders.missing(a.baseDir()).isEmpty()) a.restartApp();
        else a.showFoldersMissing(Folders.missing(a.baseDir()));
    }

    void askStandard(List<Integer> missing) {
        String words = "";
        if (missing.contains(Folders.SAVE)) {
            File usual = standard(Folders.SAVE);
            words = (holds(Folders.SAVE, usual) ? a.getString(R.string.folder_missing_save, changed(Folders.SAVE, usual)) : a.getString(R.string.folder_missing_no_save)) + "\n\n";
        }
        new GameDialog(a).title(R.string.folder_missing_sure).message(words + a.getString(R.string.folder_missing_back))
                .button(R.string.opt_back, null)
                .button(R.string.folder_usual, () -> {
                    Backup.cancelRemoval(a.getNoBackupFilesDir());
                    boolean ok = true;
                    for (int kind : missing) ok &= Folders.use(a, kind, standard(kind));
                    if (ok) a.restartFresh();
                    else tell(R.string.folder_not_saved);
                }).show();
    }

    void copy(int kind) {
        long from = SystemClock.elapsedRealtime();
        boolean runs = WorkService.Work.start(a, WorkService.Work.COPY, () -> {
            long[] r = Folders.copyNow(a.getApplicationContext());
            long took = SystemClock.elapsedRealtime() - from;
            if (took > PAGE_AFTER_MS) SystemClock.sleep(Math.max(0, PAGE_AFTER_MS + PAGE_STAYS_MS - took));
            Log.i("paintsplash", "folder copied: result " + r[0] + ", " + took + " ms");
            if (r[0] == Folders.DONE || r[0] == Folders.STOPPED) return null;
            return (r[0] == Folders.NO_SPACE ? a.spaceText(r[1], r[2]) : a.getString(r[0] == Folders.NOT_WRITTEN ? R.string.folder_not_written : R.string.folder_different))
                    + "\n\n" + a.getString(R.string.folder_failed_text, shown(at(kind)));
        });
        if (runs) a.getWindow().getDecorView().postDelayed(() -> {
            if (WorkService.Work.running() == WorkService.Work.COPY && !a.isDestroyed()) a.showWorkScreen(WorkService.Work.COPY);
        }, PAGE_AFTER_MS);
    }

    void copied(String err) {
        if (err == null) {
            a.checkAndStart();
            return;
        }
        new GameDialog(a).title(R.string.folder_failed_title).message(err)
                .cancelable(false).button(R.string.opt_ok, a::checkAndStart).show();
    }
}
