package io.github.somecomputerguy.paintsplash;

import android.content.Context;
import android.graphics.Color;
import android.view.Gravity;
import android.view.ViewGroup;
import android.widget.FrameLayout;

/** One line over the picture, at its top or its bottom: the game listens to the GamePad's microphone, a scene can be fast-forwarded, the game is too slow. */
final class MicHint {
    private final int edge;
    private MenuText view;

    MicHint() { this(Gravity.TOP); }

    MicHint(int edge) { this.edge = edge; }

    boolean shown() { return view != null; }

    /** null: hidden */
    void show(FrameLayout over, String text) { show(over, text, null); }

    void show(FrameLayout over, String text, Runnable tapped) {
        if (view != null && view.getParent() != null) ((ViewGroup) view.getParent()).removeView(view);
        view = null;
        if (text == null) return;
        Context c = over.getContext();
        view = new MenuText(c);
        view.font(GameFont.get(GameFont.POP), Color.WHITE, 0, 0);
        view.setText(text);
        view.setTextColor(Color.WHITE);
        view.setTextSize(24);
        view.setPadding(GameUi.px(c, 24), GameUi.px(c, 10), GameUi.px(c, 24), GameUi.px(c, 10));
        view.setBackground(GameUi.slot(c, 0xD0101820, 0));
        if (tapped != null) {
            view.setOnClickListener(v -> tapped.run());
            view.setFocusable(false);
        }
        FrameLayout.LayoutParams at = new FrameLayout.LayoutParams(-2, -2, edge | Gravity.CENTER_HORIZONTAL);
        at.topMargin = at.bottomMargin = GameUi.px(c, 24);
        over.addView(view, at);
    }
}
