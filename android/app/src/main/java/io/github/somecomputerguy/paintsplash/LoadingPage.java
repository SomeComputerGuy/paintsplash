package io.github.somecomputerguy.paintsplash;

import android.view.View;
import android.widget.TextView;

final class LoadingPage {
    static final int LEAVE_MS = 250, ALONE_MS = 10000, ART_MS = 2000;
    private static final int FIND = 3;

    final View view;
    private final TextView title, detail;
    private final PaintProgressBar bar;
    private long state = -1;

    LoadingPage(View view, TextView title, TextView detail, PaintProgressBar bar) {
        this.view = view;
        this.title = title;
        this.detail = detail;
        this.bar = bar;
        bar.setMax(1000);
    }

    static boolean loading(long[] p) { return (p[0] == 1 || p[0] == FIND) && p[2] > 0; }

    void full() { bar.setProgress(1000); }

    void begin(boolean find) {
        title(find ? FIND : 1);
        bar.setProgress(0);
    }

    private void title(long now) {
        if (state == now) return;
        state = now;
        boolean find = now == FIND;
        String text = view.getResources().getString(find ? R.string.headstart_building : R.string.cache_loading);
        if (view instanceof SetupPage page) page.title(text, find);
        else title.setText(text);
    }

    void show(long[] p) {
        boolean find = p[0] == FIND;
        title(p[0]);
        detail.setText(view.getResources().getString(find ? R.string.headstart_building_detail : R.string.cache_loading_detail, (int) p[3]));
        bar.setProgress((int) Math.min(1000, p[1] * 1000 / p[2]));
    }
}
