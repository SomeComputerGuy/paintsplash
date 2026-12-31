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
    static final float UPRIGHT = 1.15f, UPRIGHT_LOGO = 0.95f, LOGO_LEAST = 0.92f, UPRIGHT_ROW = 0.26f, STARS_TALL = 200, PEEK_TALL = 180, PEEK_SHARE = 0.6f, ROW_MORE = 0.3f, OVER_LOGO = 0.3f, UNDER_LOGO = 0.35f;
    private static final int CARD_WIDE = 560, BUTTON_TEXT = 17, STRIP_TALL = 46;

    static final class Place {
        float k, cardTop, logoMid, logoTall, logoMost, rowScale;
        boolean upright;
    }

    static Place place(float w, float h, float card, float rowTall) { return place(w, h, h, card, rowTall); }

    static Place place(float w, float h, float side, float card, float rowTall) {
        Place p = new Place();
        p.k = Math.min(side, 1.5f * w) / 1080;
        p.logoMost = LOGO_WIDE * w;
        float gap = GAP * p.k, least = LEAST * p.k, free = Math.max(0, h - card - 4 * gap);
        float row = Math.min(rowTall * p.k, ROW_SHARE * free);
        if (row < least) row = 0;
        p.rowScale = row / rowTall;
        p.logoTall = Math.min(LOGO_TALL * side, free - row);
        if (p.logoTall < least) p.logoTall = 0;
        float slack = Math.max(0, h - card - row - p.logoTall - (p.logoTall > 0 ? 3 : 2) * gap - (row > 0 ? gap : 0)) / 3;
        p.logoMid = gap + slack + p.logoTall / 2;
        p.cardTop = Math.max(0, Math.min(h - card, gap + slack + (p.logoTall > 0 ? p.logoTall + gap + slack : slack / 2)));
        return p;
    }

    static Place upright(float w, float h, float card, float rowTall, float logoMost, float logoShape, float logoHalf, List<RectF> taken) {
        Place p = new Place();
        p.upright = true;
        p.k = Math.min(h, 1.5f * w) / 1080;
        p.logoMost = logoMost;
        float gap = GAP * p.k, least = LEAST * p.k, top = gap;
        float row = Math.min(rowTall * p.k, UPRIGHT_ROW * Math.max(0, h - card - 4 * gap));
        if (row < least) row = 0;
        for (RectF r : taken) if (r.left < w / 2 && r.right > w / 2 && r.top < h / 2) top = Math.max(top, r.bottom + gap);
        float room = h - card - row - top - (row > 0 ? 3 : 2) * gap;
        for (int i = 0; i <= taken.size(); i++) {
            float full = p.logoMost / logoShape;
            p.logoTall = Math.min(room, Math.max(LOGO_LEAST * full, Math.min(full, room - STARS_TALL * p.k)));
            if (p.logoTall < least) p.logoTall = 0;
            float slack = Math.max(0, room - p.logoTall), stars = Math.min(slack, STARS_TALL * p.k), peek = Math.min(PEEK_SHARE * (slack - stars), PEEK_TALL * p.k);
            float more = ROW_MORE * Math.min(row, slack - stars - peek), rest = slack - stars - peek - more, half = p.logoTall * logoShape * logoHalf + gap;
            p.rowScale = (row + more) / rowTall;
            p.logoMid = top + stars + OVER_LOGO * rest + p.logoTall / 2;
            p.cardTop = Math.max(0, Math.min(h - card, p.logoMid + p.logoTall / 2 + gap + UNDER_LOGO * rest));
            for (RectF r : taken)
                if (r.top < p.logoMid + p.logoTall / 2 + gap && r.bottom > p.logoMid - p.logoTall / 2 - gap && r.left < w / 2 + half && r.right > w / 2 - half)
                    p.logoMost = Math.min(p.logoMost, Math.max(0, Math.max(w / 2 - r.right, r.left - w / 2) - gap) / logoHalf);
        }
        return p;
    }

    private final SetupArt.Look look;
    private final MenuArt.SpaceDrawable space;
    private final Paint paint = new Paint(Paint.FILTER_BITMAP_FLAG);
    private final MenuArt.Pacer pacer = new MenuArt.Pacer(this::frame);
    private final LinearLayout card;
    private final float logoHalf;
    private Place at;
    private float[] slots;
    private PaintProgressBar bar;
    private GameUi.OutlinedText strip;
    private SetupCorners corners;
    private final List<RectF> keptCorners = new ArrayList<>();
    private int keptWide, keptTall, keptCard;

    private SetupPage(Context c, SetupArt.Look look) {
        super(c);
        setWillNotDraw(false);
        this.look = look;
        space = new MenuArt.SpaceDrawable(look.space);
        logoHalf = SetupCorners.logoHalf(look.lineup.logo);
        corners = SetupCorners.create(look.lineup, logoHalf);
        card = new LinearLayout(c);
        card.setOrientation(LinearLayout.VERTICAL);
        card.setGravity(Gravity.CENTER_HORIZONTAL);
        card.setBackground(new GameUi.Parchment(c));
        card.setPadding(px(24), px(16), px(24), px(16));
        LayoutParams lp = new LayoutParams(px(CARD_WIDE), -2, Gravity.CENTER_HORIZONTAL | Gravity.TOP);
        lp.setMargins(px(12), px(12), px(12), px(12));
        addView(card, lp);
    }

    static SetupPage work(Context c, SetupArt.Look look, String title, TextView detail, PaintProgressBar bar, GameUi.OutlinedText pad, GameUi.OutlinedText stop) {
        SetupPage p = new SetupPage(c, look);
        p.progress(detail, bar);
        p.title(title);
        stop.setTextSize(BUTTON_TEXT);
        GameUi.gamePill(stop, GameIcons.QUIT, GameIcons.QUIT_DOWN, GameUi.CORAL.dark);
        pad.setTextSize(BUTTON_TEXT);
        p.card.addView(pair(c, pad, p.px(310), stop, p.px(190), p.px(48)), p.below(2));
        return p;
    }

    static LinearLayout pair(Context c, View first, int firstWide, View second, int secondWide, int tall) {
        LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(firstWide, tall);
        int gap = GameUi.px(c, 12);
        LinearLayout row = new LinearLayout(c) {
            @Override
            protected void onMeasure(int wSpec, int hSpec) {
                boolean wide = MeasureSpec.getSize(wSpec) >= firstWide + gap + secondWide;
                setOrientation(wide ? HORIZONTAL : VERTICAL);
                lp.setMargins(0, 0, wide ? gap : 0, wide ? 0 : gap);
                super.onMeasure(wSpec, hSpec);
            }
        };
        row.setGravity(Gravity.CENTER);
        row.addView(first, lp);
        row.addView(second, new LinearLayout.LayoutParams(secondWide, tall));
        return row;
    }

    static SetupPage loading(Context c, SetupArt.Look look, TextView detail, PaintProgressBar bar) {
        SetupPage p = new SetupPage(c, look);
        p.progress(detail, bar);
        return p;
    }

    void goOn(SetupPage before) {
        if (before.look != look) return;
        corners = before.corners;
        keptWide = before.getWidth();
        keptTall = before.getHeight();
        if (bar != null && before.bar != null) keptCard = before.card.getHeight();
        for (int i = 0; i < before.getChildCount(); i++)
            if (before.getChildAt(i) != before.card) keptCorners.add(box(before.getChildAt(i)));
    }

    private static RectF box(View v) { return new RectF(v.getLeft(), v.getTop(), v.getRight(), v.getBottom()); }

    private void progress(TextView detail, PaintProgressBar bar) {
        strip = new GameUi.OutlinedText(getContext());
        strip.setTextSize(18);
        GameUi.stripButton(strip);
        strip.setPadding(px(40), 0, px(40), 0);
        card.addView(strip, new LinearLayout.LayoutParams(-2, px(STRIP_TALL)));
        card.addView(detail, below(6));
        bar.useMeter();
        this.bar = bar;
        card.addView(bar, below(2));
    }

    void title(String text) { strip.setText(text); }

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
        p.card.addView(new ButtonGrid(c, java.util.Arrays.asList(buttons), buttons.length > GameUi.ButtonRows.ONE_ROW ? 2 : buttons.length, p.px(52), p.px(10)), p.below(14));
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

    @Override
    protected void onMeasure(int wSpec, int hSpec) {
        card.setMinimumHeight(MeasureSpec.getSize(wSpec) == keptWide && MeasureSpec.getSize(hSpec) == keptTall ? keptCard : 0);
        card.getLayoutParams().width = Math.min(px(CARD_WIDE), MeasureSpec.getSize(wSpec) - px(24));
        super.onMeasure(wSpec, hSpec);
    }

    @Override
    protected void onLayout(boolean changed, int l, int t, int r, int b) {
        super.onLayout(changed, l, t, r, b);
        float rowTall = MenuLineup.tallest(look.lineup.bottom);
        at = b - t > UPRIGHT * (r - l) ? upright(r - l, b - t, card.getMeasuredHeight(), rowTall, UPRIGHT_LOGO * card.getMeasuredWidth() / (2 * logoHalf), logoShape(), logoHalf, taken())
                : place(r - l, b - t, r - l < b - t ? b - t : AppDensity.side(getContext(), r - l, b - t), card.getMeasuredHeight(), rowTall);
        slots = MenuLineup.slots(look.lineup.bottom, at.rowScale);
        card.layout(card.getLeft(), Math.round(at.cardTop), card.getRight(), Math.round(at.cardTop) + card.getMeasuredHeight());
        if (corners != null) {
            float rowTop = at.rowScale > 0 ? b - t - GAP * at.k - rowTall * at.rowScale : b - t;
            corners.layout(r - l, at, new RectF(card.getLeft(), card.getTop(), card.getRight(), card.getBottom()), rowTop, logoWide(), taken());
        }
    }

    private float logoShape() { return (float) look.lineup.logo.getWidth() / look.lineup.logo.getHeight(); }

    private float logoWide() { return Math.min(at.logoMost, at.logoTall * logoShape()); }

    private List<RectF> taken() {
        List<RectF> all = new ArrayList<>();
        for (int i = 0; i < getChildCount(); i++) {
            View v = getChildAt(i);
            if (v != card) all.add(box(v));
        }
        if (getWidth() == keptWide && getHeight() == keptTall) all.addAll(keptCorners);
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
        float wide = logoWide();
        if (corners != null) corners.draw(c, t, getContext() instanceof MainActivity a ? a.setupLineup() : null);
        if (wide > 0) MenuLineup.logo(c, l, w / 2f, at.logoMid, wide, at.k, t, paint);
        if (at.rowScale > 0) MenuLineup.drawRow(c, l.bottom, slots, h - GAP * at.k, at.rowScale, w, t, 0, 1, paint);
        super.dispatchDraw(c);
        pacer.next();
    }
}
