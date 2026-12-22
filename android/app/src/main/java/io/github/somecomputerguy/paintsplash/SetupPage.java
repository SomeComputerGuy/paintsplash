package io.github.somecomputerguy.paintsplash;

import android.content.Context;
import android.graphics.Canvas;
import android.graphics.Paint;
import android.graphics.Rect;
import android.graphics.RectF;
import android.os.SystemClock;
import android.view.Gravity;
import android.view.View;
import android.view.WindowInsets;
import android.widget.FrameLayout;
import android.widget.LinearLayout;
import android.widget.ScrollView;
import android.widget.TextView;

import java.util.ArrayList;
import java.util.List;

final class SetupPage extends FrameLayout {
    static final float GAP = 24, LEAST = 60, LOGO_TALL = 0.3f, LOGO_WIDE = 0.6f, ROW_SHARE = 0.4f;
    private static final int CARD_WIDE = 560, BUTTON_TEXT = 17;

    static final class Place {
        float k, cardTop, logoMid, logoTall, rowScale;
    }

    static Place place(float w, float h, float card, float rowTall) {
        Place p = new Place();
        p.k = Math.min(h, 1.5f * w) / 1080;
        float gap = GAP * p.k, least = LEAST * p.k, free = Math.max(0, h - card - 4 * gap);
        float row = Math.min(rowTall * p.k, ROW_SHARE * free);
        if (row < least) row = 0;
        p.rowScale = row / rowTall;
        p.logoTall = Math.min(LOGO_TALL * h, free - row);
        if (p.logoTall < least) p.logoTall = 0;
        float slack = Math.max(0, h - card - row - p.logoTall - (p.logoTall > 0 ? 3 : 2) * gap - (row > 0 ? gap : 0)) / 3;
        p.logoMid = gap + slack + p.logoTall / 2;
        p.cardTop = Math.max(0, Math.min(h - card, gap + slack + (p.logoTall > 0 ? p.logoTall + gap + slack : slack / 2)));
        return p;
    }

    private final SetupArt.Look look;
    private final MenuArt.SpaceDrawable space;
    private final Paint paint = new Paint(Paint.FILTER_BITMAP_FLAG);
    private final MenuArt.Pacer pacer = new MenuArt.Pacer(this::frame);
    private final LinearLayout card;
    private Place at;
    private float[] slots;
    private PaintProgressBar bar;
    private final SetupCorners corners;

    private SetupPage(Context c, SetupArt.Look look) {
        super(c);
        this.look = look;
        space = new MenuArt.SpaceDrawable(look.space);
        corners = SetupCorners.create(look.lineup);
        card = new LinearLayout(c);
        card.setOrientation(LinearLayout.VERTICAL);
        card.setGravity(Gravity.CENTER_HORIZONTAL);
        card.setBackground(new GameUi.Parchment(c));
        card.setPadding(px(24), px(16), px(24), px(16));
        LayoutParams lp = new LayoutParams(px(CARD_WIDE), -2, Gravity.CENTER_HORIZONTAL | Gravity.TOP);
        lp.setMargins(px(12), px(12), px(12), px(12));
        addView(card, lp);
    }

    static SetupPage work(Context c, SetupArt.Look look, String title, TextView detail, PaintProgressBar bar, GameUi.OutlinedText stop) {
        SetupPage p = new SetupPage(c, look);
        GameUi.OutlinedText t = new GameUi.OutlinedText(c);
        t.setText(title);
        t.setTextSize(18);
        GameUi.stripButton(t);
        t.setPadding(p.px(40), 0, p.px(40), 0);
        p.card.addView(t, new LinearLayout.LayoutParams(-2, p.px(46)));
        p.card.addView(detail, p.below(6));
        bar.useMeter();
        p.bar = bar;
        p.card.addView(bar, p.below(2));
        stop.setTextSize(BUTTON_TEXT);
        GameUi.gamePill(stop, GameIcons.QUIT, GameIcons.QUIT_DOWN, GameUi.CORAL.dark);
        p.card.addView(stop, p.button(2));
        return p;
    }

    static SetupPage message(Context c, SetupArt.Look look, String message, GameUi.OutlinedText... buttons) {
        SetupPage p = new SetupPage(c, look);
        TextView m = text(c);
        m.setText(message);
        ScrollView scroll = new ScrollView(c);
        GameUi.themeScroll(scroll);
        scroll.addView(m);
        p.card.addView(scroll, new LinearLayout.LayoutParams(-1, -2, 1));
        for (GameUi.OutlinedText b : buttons) {
            b.setTextSize(BUTTON_TEXT);
            b.setPadding(p.px(18), 0, p.px(18), 0);
        }
        p.card.addView(new ButtonGrid(c, java.util.Arrays.asList(buttons), buttons.length, p.px(52), p.px(10)), p.below(14));
        return p;
    }

    static TextView text(Context c) {
        MenuText t = new MenuText(c);
        t.font(GameFont.get(GameFont.POP), MenuArt.PAPER_INK, MenuArt.PAPER_INK, 0);
        t.setTextColor(MenuArt.PAPER_INK);
        t.setTextSize(17);
        t.setGravity(Gravity.CENTER_HORIZONTAL);
        return t;
    }

    private int px(float v) { return GameUi.px(getContext(), v); }

    private LinearLayout.LayoutParams below(float gap) {
        LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(-1, -2);
        lp.topMargin = px(gap);
        return lp;
    }

    private LinearLayout.LayoutParams button(float gap) {
        LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(px(190), px(48));
        lp.topMargin = px(gap);
        return lp;
    }

    @Override
    protected void onMeasure(int wSpec, int hSpec) {
        card.getLayoutParams().width = Math.min(px(CARD_WIDE), MeasureSpec.getSize(wSpec) - px(24));
        super.onMeasure(wSpec, hSpec);
    }

    @Override
    protected void onLayout(boolean changed, int l, int t, int r, int b) {
        super.onLayout(changed, l, t, r, b);
        at = place(r - l, b - t, card.getMeasuredHeight(), MenuLineup.tallest(look.lineup.bottom));
        slots = MenuLineup.slots(look.lineup.bottom, at.rowScale);
        card.layout(card.getLeft(), Math.round(at.cardTop), card.getRight(), Math.round(at.cardTop) + card.getMeasuredHeight());
        if (corners != null) {
            float rowTop = at.rowScale > 0 ? b - t - GAP * at.k - MenuLineup.tallest(look.lineup.bottom) * at.rowScale : b - t;
            corners.layout(r - l, at, new RectF(card.getLeft(), card.getTop(), card.getRight(), card.getBottom()), rowTop, logoWide(r - l), taken());
        }
    }

    private float logoWide(int w) { return Math.min(LOGO_WIDE * w, at.logoTall * look.lineup.logo.getWidth() / look.lineup.logo.getHeight()); }

    private List<RectF> taken() {
        List<RectF> all = new ArrayList<>();
        for (int i = 0; i < getChildCount(); i++) {
            View v = getChildAt(i);
            if (v != card) all.add(new RectF(v.getLeft(), v.getTop(), v.getRight(), v.getBottom()));
        }
        WindowInsets in = getRootWindowInsets();
        if (in != null && in.getDisplayCutout() != null)
            for (Rect c : in.getDisplayCutout().getBoundingRects()) all.add(new RectF(c));
        return all;
    }

    private void frame() {
        invalidate();
        if (bar != null) bar.move();
    }

    @Override
    protected void dispatchDraw(Canvas c) {
        int w = getWidth(), h = getHeight();
        float t = (SystemClock.uptimeMillis() - look.since) / 1000f;
        space.setBounds(0, 0, w, h);
        space.draw(c);
        MenuLineup.Lineup l = look.lineup;
        float wide = logoWide(w);
        if (corners != null) corners.draw(c, t, getContext() instanceof MainActivity a ? a.setupLineup() : null);
        if (wide > 0) MenuLineup.logo(c, l, w / 2f, at.logoMid, wide, at.k, t, paint);
        if (at.rowScale > 0) MenuLineup.drawRow(c, l.bottom, slots, h - GAP * at.k, at.rowScale, w, t, 0, 1, paint);
        super.dispatchDraw(c);
        pacer.next();
    }
}
