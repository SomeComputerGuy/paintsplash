package io.github.somecomputerguy.paintsplash;

import android.content.Context;
import android.graphics.Color;
import android.view.Gravity;
import android.view.ViewGroup;
import android.widget.FrameLayout;

/** The line over the picture while the game listens to the GamePad's microphone (the Megaphone card). */
final class MicHint {
    private MenuText view;

    boolean shown() { return view != null; }

    /** null: hidden */
    void show(FrameLayout over, String text) {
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
        FrameLayout.LayoutParams at = new FrameLayout.LayoutParams(-2, -2, Gravity.TOP | Gravity.CENTER_HORIZONTAL);
        at.topMargin = GameUi.px(c, 24);
        over.addView(view, at);
    }
}
