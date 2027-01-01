package io.github.somecomputerguy.paintsplash;

import android.os.Environment;
import android.os.storage.StorageManager;
import android.os.storage.StorageVolume;
import android.text.format.Formatter;
import android.view.Gravity;
import android.view.View;
import android.widget.LinearLayout;
import android.widget.TextView;

import java.io.File;
import java.util.ArrayList;
import java.util.Arrays;
import java.util.List;
import java.util.Locale;
import java.util.function.Consumer;

final class FilePage {
    private static File last;

    private final MainActivity a;
    private final int title;
    private final String[] endings;
    private final boolean own;
    private final Consumer<File> done;
    private GameDialog dialog;
    private LinearLayout list;
    private File at;
    private int turn;

    FilePage(MainActivity a, int title, String[] endings, boolean own, Consumer<File> done) {
        this.a = a;
        this.title = title;
        this.endings = endings;
        this.own = own;
        this.done = done;
    }

    static boolean fits(String name, String[] endings) {
        String n = name.toLowerCase(Locale.ROOT);
        for (String e : endings) if (n.endsWith(e)) return true;
        return false;
    }

    void ask() {
        if (Folders.allowed()) {
            show();
            return;
        }
        GameDialog d = new GameDialog(a).title(R.string.folder_allow_title).message(R.string.files_allow_text)
                .button(R.string.opt_cancel, () -> done.accept(null))
                .button(R.string.tv_import_title, this::show)
                .button(R.string.folder_allow, () -> {
                    if (!a.folderPage.openAccess(MainActivity.ALLOW_FILES)) show();
                });
        d.setOnCancelListener(x -> done.accept(null));
        d.show();
    }

    void show() {
        list = new LinearLayout(a);
        list.setOrientation(LinearLayout.VERTICAL);
        list.setFocusable(true);
        list.setDescendantFocusability(LinearLayout.FOCUS_AFTER_DESCENDANTS);
        list.setDefaultFocusHighlightEnabled(false);
        android.util.DisplayMetrics m = a.getResources().getDisplayMetrics();
        list.setMinimumWidth(Math.min(m.widthPixels, GameUi.px(a, 620)));
        list.setMinimumHeight(m.heightPixels * 55 / 100 - GameUi.px(a, 32));
        dialog = new GameDialog(a).title(title).message(" ").content(list).back(this::up)
                .button(R.string.opt_cancel, () -> done.accept(null));
        if (endings == null) dialog.button(R.string.folder_choose, () -> done.accept(last = at));
        dialog.setOnCancelListener(d -> done.accept(null));
        File start = last;
        while (start != null && (!start.isDirectory() || start.list() == null || place(start) == null)) start = start.getParentFile();
        at = start;
        dialog.show();
        fill(null);
    }

    private List<Object[]> places() {
        List<Object[]> l = new ArrayList<>();
        if (Folders.allowed())
            for (StorageVolume v : a.getSystemService(StorageManager.class).getStorageVolumes()) {
                File top = v.getDirectory();
                if (top != null && Environment.MEDIA_MOUNTED.equals(v.getState())) l.add(new Object[] {v.getDescription(a), top});
            }
        if (own) {
            File f = a.importDir();
            f.mkdirs();
            l.add(new Object[] {a.getString(R.string.tv_import_title), f});
        }
        return l;
    }

    private File place(File f) {
        File best = null;
        for (Object[] p : places()) {
            File top = (File) p[1];
            if ((f.equals(top) || f.getPath().startsWith(top.getPath() + "/")) && (best == null || top.getPath().length() > best.getPath().length())) best = top;
        }
        return best;
    }

    private boolean up() {
        if (at == null) return false;
        File from = at, top = place(at);
        at = top == null || at.equals(top) ? null : at.getParentFile();
        fill(from);
        return true;
    }

    private static boolean holdsAny(File dir) {
        String[] in = dir.list((d, n) -> !n.startsWith("."));
        return in != null && in.length > 0;
    }

    private void open(File dir) {
        at = dir;
        fill(null);
    }

    private void fill(File from) {
        int mine = ++turn;
        File dir = at;
        if (dir == null) {
            List<Object[]> all = places();
            fill(all, from);
            return;
        }
        new Thread(() -> {
            List<Object[]> all = new ArrayList<>();
            File[] in = dir.listFiles(f -> !f.isHidden() && !(f.getName().equals("Android") && dir.equals(place(dir))) && (f.isDirectory() ? endings == null || holdsAny(f) : endings != null && fits(f.getName(), endings)));
            if (in != null) {
                Arrays.sort(in, (x, y) -> x.isDirectory() != y.isDirectory() ? (x.isDirectory() ? -1 : 1) : x.getName().compareToIgnoreCase(y.getName()));
                for (File f : in) all.add(f.isDirectory() ? new Object[] {f.getName(), f} : new Object[] {f.getName(), f, Formatter.formatShortFileSize(a, f.length())});
            }
            a.runOnUiThread(() -> {
                if (mine == turn && dialog.isShowing()) fill(all, from);
            });
        }, "files").start();
    }

    private void fill(List<Object[]> all, File from) {
        list.removeAllViews();
        dialog.setMessage(at == null ? " " : a.folderPage.shown(at));
        View focus = null;
        if (at != null) focus = row("‹  " + a.getString(R.string.opt_back), "", this::up);
        boolean first = true;
        for (Object[] e : all) {
            File f = (File) e[1];
            View r = e.length > 2 ? row((String) e[0], (String) e[2], () -> {
                last = f.getParentFile();
                dialog.setOnCancelListener(null);
                dialog.dismiss();
                done.accept(f);
            }) : row((String) e[0], "›", () -> open(f));
            if (first || f.equals(from)) focus = r;
            first = false;
        }
        if (all.isEmpty()) {
            TextView t = text(a.getString(R.string.opt_slot_empty));
            t.setPadding(GameUi.px(a, 18), GameUi.px(a, 12), 0, 0);
            list.addView(t);
        }
        if (endings == null) dialog.enable(1, at != null);
        dialog.toTop();
        if (focus != null && dialog.selects()) MainActivity.focusWhenLaidOut(focus);
    }

    private TextView text(CharSequence s) {
        TextView t = new TextView(a);
        t.setText(s);
        t.setTextColor(GameUi.INK);
        t.setTextSize(18);
        return t;
    }

    private View row(String name, String end, Runnable run) {
        LinearLayout r = new LinearLayout(a);
        r.setGravity(Gravity.CENTER_VERTICAL);
        r.setPadding(GameUi.px(a, 18), GameUi.px(a, 6), GameUi.px(a, 18), GameUi.px(a, 6));
        r.setMinimumHeight(GameUi.px(a, 48));
        r.setFocusable(true);
        r.setDefaultFocusHighlightEnabled(false);
        r.setBackground(GameUi.slotStates(a));
        r.addView(text(name), new LinearLayout.LayoutParams(0, -2, 1));
        if (!end.isEmpty()) {
            LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(-2, -2);
            lp.leftMargin = GameUi.px(a, 12);
            r.addView(text(end), lp);
        }
        r.setOnClickListener(v -> {
            MenuSounds.play(a, MenuSounds.DECIDE);
            run.run();
        });
        LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(-1, -2);
        lp.topMargin = GameUi.px(a, 6);
        list.addView(r, lp);
        return r;
    }
}
