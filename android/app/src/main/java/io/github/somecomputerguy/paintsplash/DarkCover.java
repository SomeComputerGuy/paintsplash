package io.github.somecomputerguy.paintsplash;

import android.graphics.Color;
import android.graphics.drawable.GradientDrawable;
import android.view.Gravity;
import android.view.WindowManager;
import android.widget.FrameLayout;
import android.widget.LinearLayout;
import android.widget.TextView;

final class DarkCover extends FrameLayout {
    private static final long SHOWN_MS = 5000;

    private final MainActivity activity;
    private final LinearLayout way;
    private final Runnable hide = () -> show(false);

    DarkCover(MainActivity a) {
        super(a);
        activity = a;
        float d = getResources().getDisplayMetrics().density;
        setBackgroundColor(Color.BLACK);
        setVisibility(GONE);
        way = new LinearLayout(a);
        way.setOrientation(LinearLayout.VERTICAL);
        way.setGravity(Gravity.CENTER);
        way.addView(text(R.string.dark_text));
        TextView back = text(R.string.dark_use);
        int p = Math.round(24 * d);
        back.setPadding(p, p / 2, p, p / 2);
        GradientDrawable g = new GradientDrawable();
        g.setColor(0xFF303030);
        g.setCornerRadius(p);
        back.setBackground(g);
        back.setOnClickListener(v -> {
            MenuSounds.play(activity, MenuSounds.DECIDE);
            activity.setTvRole(Displays.IN_HAND);
        });
        LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(-2, -2);
        lp.topMargin = p;
        way.addView(back, lp);
        addView(way, new LayoutParams(-2, -2, Gravity.CENTER));
        setOnClickListener(v -> show(way.getVisibility() != VISIBLE));
    }

    private TextView text(int res) {
        TextView t = new TextView(getContext());
        t.setText(res);
        t.setTextColor(0xFFB0B0B0);
        t.setTextSize(20);
        t.setGravity(Gravity.CENTER);
        return t;
    }

    void cover(boolean on) {
        if (on == (getVisibility() == VISIBLE)) return;
        setVisibility(on ? VISIBLE : GONE);
        show(on);
    }

    private void show(boolean on) {
        way.setVisibility(on ? VISIBLE : INVISIBLE);
        removeCallbacks(hide);
        if (on) postDelayed(hide, SHOWN_MS);
        WindowManager.LayoutParams lp = activity.getWindow().getAttributes();
        lp.screenBrightness = getVisibility() == VISIBLE && !on ? WindowManager.LayoutParams.BRIGHTNESS_OVERRIDE_OFF : WindowManager.LayoutParams.BRIGHTNESS_OVERRIDE_NONE;
        activity.getWindow().setAttributes(lp);
    }
}
