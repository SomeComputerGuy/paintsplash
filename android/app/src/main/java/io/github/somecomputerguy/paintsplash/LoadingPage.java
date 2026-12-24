package io.github.somecomputerguy.paintsplash;

import android.view.View;
import android.widget.TextView;

final class LoadingPage {
    static final int LEAVE_MS = 250, ALONE_MS = 10000, ART_MS = 2000;

    final View view;
    private final TextView title, detail;
    private final PaintProgressBar bar;

    LoadingPage(View view, TextView title, TextView detail, PaintProgressBar bar) {
        this.view = view;
        this.title = title;
        this.detail = detail;
        this.bar = bar;
        bar.setMax(1000);
    }

    static boolean loading(long[] p) { return p[0] == 1 && p[2] > 0; }

    void full() { bar.setProgress(1000); }

    void begin() {
        String text = view.getResources().getString(R.string.cache_loading);
        if (view instanceof SetupPage page) page.title(text);
        else title.setText(text);
        bar.setProgress(0);
    }

    void show(long[] p) {
        detail.setText(view.getResources().getString(R.string.cache_loading_detail, (int) p[3]));
        bar.setProgress((int) Math.min(1000, p[1] * 1000 / p[2]));
    }
}
