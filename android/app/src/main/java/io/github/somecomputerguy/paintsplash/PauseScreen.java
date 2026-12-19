package io.github.somecomputerguy.paintsplash;

import android.app.Dialog;
import android.content.Context;
import android.graphics.Color;
import android.graphics.drawable.ColorDrawable;
import android.os.Bundle;
import android.view.Gravity;
import android.view.KeyEvent;
import android.view.View;
import android.view.ViewGroup;
import android.view.Window;
import android.view.WindowInsets;
import android.view.WindowInsetsController;
import android.widget.FrameLayout;
import android.widget.ImageView;

final class PauseScreen extends Dialog {
    private final DrcDisplay below;
    private boolean split;
    private final java.util.Set<Integer> downHere = new java.util.HashSet<>();

    PauseScreen(MainActivity a, DrcDisplay below) {
        super(a, android.R.style.Theme_Translucent_NoTitleBar_Fullscreen);
        this.below = below;
    }

    static View logoAndResume(Context c, Runnable resume, boolean split) {
        int w = c.getResources().getDisplayMetrics().widthPixels, h = c.getResources().getDisplayMetrics().heightPixels;
        int logoW = Math.round(Math.min(w * 0.8f, h * 0.7f * 4)), logoH = logoW / 4;
        FrameLayout col = new FrameLayout(c);
        ImageView logo = new ImageView(c);
        logo.setImageResource(R.drawable.pause_logo);
        logo.setScaleType(ImageView.ScaleType.FIT_CENTER);
        logo.setContentDescription(c.getString(R.string.pause_title));
        GameUi.OutlinedText b = new GameUi.OutlinedText(c);
        b.setText(c.getString(R.string.pause_resume));
        b.setOnClickListener(v -> resume.run());
        GameUi.artButton(b, true);
        b.outlines = GameUi.valueEdge(true);
        b.setMaxLines(1);
        b.fit = 0.5f;
        b.setFocusableInTouchMode(true);
        int bh = Math.round(logoH * 0.42f);
        b.setPadding(bh / 2, 0, bh / 2, 0);
        b.setMinWidth(Math.round(logoW * 0.4f));
        if (split) logo.setTranslationY(-(Math.round(logoH * 0.15f) + bh) / 2f);
        col.addView(logo, new FrameLayout.LayoutParams(logoW, logoH, Gravity.CENTER));
        int edge = h / 18;
        FrameLayout.LayoutParams blp = new FrameLayout.LayoutParams(-2, bh, Gravity.BOTTOM | Gravity.CENTER_HORIZONTAL);
        blp.bottomMargin = edge;
        col.addView(b, blp);
        b.addOnAttachStateChangeListener(new View.OnAttachStateChangeListener() {
            @Override
            public void onViewAttachedToWindow(View v) {
                WindowInsets in = v.getRootWindowInsets();
                if (in == null) return;
                blp.bottomMargin = Math.max(edge, in.getInsetsIgnoringVisibility(WindowInsets.Type.navigationBars() | WindowInsets.Type.mandatorySystemGestures()).bottom);
                v.setLayoutParams(blp);
                int top = h - blp.bottomMargin - bh;
                if (!split && (h + logoH) / 2 > top) logo.setTranslationY((top - h) / 2f);
            }

            @Override
            public void onViewDetachedFromWindow(View v) {}
        });
        b.post(b::requestFocus);
        return col;
    }

    static View fill(Context c) {
        ImageView bg = new ImageView(c);
        bg.setImageResource(R.drawable.pause_background);
        bg.setScaleType(ImageView.ScaleType.CENTER_CROP);
        return bg;
    }

    @Override
    protected void onCreate(Bundle state) {
        super.onCreate(state);
        Window w = getWindow();
        w.setBackgroundDrawable(new ColorDrawable(Color.BLACK));
        w.setLayout(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.MATCH_PARENT);
        w.getAttributes().layoutInDisplayCutoutMode = android.view.WindowManager.LayoutParams.LAYOUT_IN_DISPLAY_CUTOUT_MODE_SHORT_EDGES;
        FrameLayout root = new FrameLayout(getContext());
        split = below != null && below.showPause(this::dismiss);
        if (split) {
            ImageView banner = new ImageView(getContext());
            banner.setImageResource(R.drawable.pause_banner);
            banner.setScaleType(ImageView.ScaleType.CENTER_CROP);
            root.addView(banner, new FrameLayout.LayoutParams(-1, -1));
        } else {
            root.addView(fill(getContext()), new FrameLayout.LayoutParams(-1, -1));
            root.addView(logoAndResume(getContext(), this::dismiss, false), new FrameLayout.LayoutParams(-1, -1, Gravity.CENTER));
        }
        setContentView(root);
        WindowInsetsController ic = w.getInsetsController();
        if (ic != null) {
            ic.hide(WindowInsets.Type.systemBars());
            ic.setSystemBarsBehavior(WindowInsetsController.BEHAVIOR_SHOW_TRANSIENT_BARS_BY_SWIPE);
        }
    }

    @Override
    protected void onStart() {
        super.onStart();
        MainActivity.dialogShown(this);
    }

    @Override
    protected void onStop() {
        if (split) below.hidePause();
        MainActivity.dialogGone(this);
        super.onStop();
    }

    @Override
    public boolean onKeyDown(int code, KeyEvent e) {
        if (code != KeyEvent.KEYCODE_BUTTON_A && code != KeyEvent.KEYCODE_BUTTON_B) return super.onKeyDown(code, e);
        downHere.add(code);
        return true;
    }

    @Override
    public boolean onKeyUp(int code, KeyEvent e) {
        if ((code == KeyEvent.KEYCODE_BUTTON_A || code == KeyEvent.KEYCODE_BUTTON_B) && !downHere.remove(code)) return true;
        if (code == InputMapper.menuSelect() || code == InputMapper.menuBack()) {
            dismiss();
            return true;
        }
        return super.onKeyUp(code, e);
    }
}
