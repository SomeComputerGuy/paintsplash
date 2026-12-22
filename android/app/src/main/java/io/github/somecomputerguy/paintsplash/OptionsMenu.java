package io.github.somecomputerguy.paintsplash;

import android.app.Dialog;
import android.content.Context;
import android.graphics.Canvas;
import android.graphics.Color;
import android.graphics.ColorFilter;
import android.graphics.LinearGradient;
import android.graphics.Paint;
import android.graphics.Path;
import android.graphics.PixelFormat;
import android.graphics.RectF;
import android.graphics.Shader;
import android.graphics.Typeface;
import android.graphics.drawable.ColorDrawable;
import android.graphics.drawable.Drawable;
import android.graphics.drawable.GradientDrawable;
import android.graphics.drawable.StateListDrawable;
import android.os.Bundle;
import android.text.Layout;
import android.text.TextPaint;
import android.util.TypedValue;
import android.view.Gravity;
import android.view.InputDevice;
import android.view.KeyEvent;
import android.view.View;
import android.view.ViewGroup;
import android.view.Window;
import android.view.WindowInsets;
import android.view.WindowInsetsController;
import android.widget.FrameLayout;
import android.widget.ImageView;
import android.widget.LinearLayout;
import android.widget.ScrollView;
import android.widget.TextView;

import java.util.Random;

final class OptionsMenu extends Dialog {
    static int lastTab;
    static int slideSide = 1;
    private static final Random SIDES = new Random();

    private static final int SLATE = GameUi.SLATE, CYAN_DARK = GameUi.CYAN_DARK, INK = GameUi.INK, HINT = GameUi.HINT;
    private static final int YELLOW = GameUi.YELLOW, GLOW = GameUi.GLOW;

    private final MainActivity a;
    private final float dp;
    private final float s, tsBase;
    private float ts;
    private TextView hintLine;
    private float hintSp;
    private final boolean compact;
    private android.widget.HorizontalScrollView tabScroll;
    private int tab;
    private LinearLayout rows;
    private ScrollView scroll;
    private static final int TABS = 5;
    private static final GameUi.Palette[] TAB_COLORS = {GameUi.AMBER, GameUi.BLUE, GameUi.CORAL, GameUi.AMBER, GameUi.BLUE};
    private final TextView[] tabs = new TextView[TABS];
    private static final int[] TAB_NAMES = {R.string.opt_saves, R.string.opt_graphics, R.string.opt_controls, R.string.opt_game, R.string.opt_mods};

    private String languageAtOpen;

    private final boolean atStart;
    private boolean loadChosen;

    private final boolean gameStyle;
    private float unit, tabTop;
    private int tabInset;
    private RectF paper;
    private RectF pageArea;
    private int tabH;

    private final TextView[] footTabs = new TextView[2];

    private GameUi.OutlinedText footPlate(String label, String art, String down, int edge, Runnable run) {
        GameUi.OutlinedText t = new GameUi.OutlinedText(getContext());
        t.setText(label.toUpperCase(java.util.Locale.ROOT));
        GameUi.gamePill(t, art, down, edge);
        t.setFocusable(true);
        t.setDefaultFocusHighlightEnabled(false);
        t.setOnClickListener(v -> run.run());
        t.setPadding(0, 0, 0, 0);
        return t;
    }

    private GameUi.OutlinedText startPlate;

    private static final float CHOSEN_TEXT = 1.12f, CHOSEN_PLATE = 1.08f, CHOSEN_HEIGHT = 1.2f;

    private void sizeGameTabs() {
        float avail = pageArea.width() - px(16) - 4 * tabH * 0.12f - (infoRoom != null ? infoRoom.getLayoutParams().width : 0), margin = tabH * 0.3f;
        float[] w = new float[TABS];
        android.graphics.Paint p = new android.graphics.Paint();
        p.setTypeface(Typeface.create("sans-serif-black", Typeface.NORMAL));
        p.setTextSize(100);
        boolean font = true;
        for (TextView v : new TextView[] {tabs[0], tabs[1], tabs[2], tabs[3], tabs[4], startPlate, footTabs[0], footTabs[1]})
            if (v != null) font &= GameFont.covers(v.getText().toString());
        for (int i = 0; i < TABS && tabs[0] != null; i++) {
            String t = tabs[i].getText().toString();
            w[i] = font ? GameFont.width(t) / GameFont.cellHeight() : p.measureText(t) / 100f;
        }
        float cell = tabs[0] != null ? MenuRules.tabCell(w, avail, margin, tabH * 0.58f, CHOSEN_TEXT, CHOSEN_PLATE) : tabH * 0.58f;
        if (startPlate != null) {
            String t = startPlate.getText().toString();
            float c = cell * CHOSEN_TEXT, fw = font ? GameFont.width(t) / GameFont.cellHeight() : p.measureText(t) / 100f;
            startPlate.setTextSize(TypedValue.COMPLEX_UNIT_PX, c * 0.8f);
            startPlate.gameFontScale = font ? c / GameFont.cellHeight() : 0;
            int h = Math.round(tabH * CHOSEN_HEIGHT);
            startPlate.setPadding(0, tabInset, 0, Math.round(h * 0.1f));
            ViewGroup.LayoutParams lp = startPlate.getLayoutParams();
            lp.height = h + tabInset;
            lp.width = Math.round((fw * c + 2 * margin) * CHOSEN_PLATE);
            startPlate.setLayoutParams(lp);
        }
        for (int i = 0; i < TABS && tabs[0] != null; i++) {
            GameUi.OutlinedText v = (GameUi.OutlinedText) tabs[i];
            boolean on = i == tab;
            float c = cell * (on ? CHOSEN_TEXT : 1);
            v.setTextSize(TypedValue.COMPLEX_UNIT_PX, c * 0.8f);
            v.gameFontScale = font ? c / GameFont.cellHeight() : 0;
            int h = Math.round(tabH * (on ? CHOSEN_HEIGHT : 1));
            v.setPadding(0, tabInset, 0, Math.round(h * 0.1f));
            ViewGroup.LayoutParams lp = v.getLayoutParams();
            lp.height = h + tabInset;
            lp.width = Math.round((w[i] * c + 2 * margin) * (on ? CHOSEN_PLATE : 1));
            v.setLayoutParams(lp);
            v.invalidate();
        }
        for (TextView f : footTabs) {
            if (f == null) continue;
            GameUi.OutlinedText v = (GameUi.OutlinedText) f;
            String t = v.getText().toString();
            float fw = font ? GameFont.width(t) / GameFont.cellHeight() : p.measureText(t) / 100f;
            v.setTextSize(TypedValue.COMPLEX_UNIT_PX, cell * 0.8f);
            v.gameFontScale = font ? cell / GameFont.cellHeight() : 0;
            ViewGroup.LayoutParams lp = v.getLayoutParams();
            lp.width = Math.round(fw * cell + 2 * margin);
            v.setLayoutParams(lp);
            v.invalidate();
        }
    }
    private FrameLayout root;
    private android.widget.ProgressBar loading;
    private int artPending = 4;
    private View sheet, cast, infoRoom;
    private boolean artBg, space;
    private MenuBackground.Art art;

    private void showArt() {
        if (sheet == null) return;
        MenuArt.Art look = MenuArt.get();
        if (!space && MenuArt.canDraw(look)) {
            space = true;
            sheet.setBackground(new MenuArt.SpaceDrawable(look.space));
            sheet.setLayoutParams(new FrameLayout.LayoutParams(-1, -1));
        }
        if (!artBg) {
            art = MenuBackground.get();
            if (art != null) {
                artBg = true;
                if (!space) {
                    sheet.setBackground(new MenuBackground.Cover(art.bg));
                    sheet.setLayoutParams(new FrameLayout.LayoutParams(-1, -1));
                    if (hintLine != null) hintLine.setTextColor(MenuBackground.HINT);
                }
                cast.invalidate();
            }
        }
    }

    private boolean outline() { return MenuArt.outlined(MenuArt.border(a.prefs)); }

    private int ink(int plain) {
        if (space) return outline() ? MenuArt.FILL : MenuArt.PAPER_INK;
        return artBg ? MenuBackground.TEXT : plain;
    }

    private int faint(int plain) {
        if (space) return ink(plain);
        return artBg ? MenuBackground.HINT : plain;
    }

    private TextView menuText(boolean title) {
        MenuText t = new MenuText(getContext());
        if (!space) return t;
        GameFont.Font f = GameFont.get(MenuArt.textFont(MenuArt.border(a.prefs), title));
        if (outline()) {
            t.font(f, MenuArt.FILL, MenuArt.INK, GameFont.SHADOW);
            t.setShadowLayer(px(3), 0, px(1), MenuArt.INK);
        } else t.font(f, MenuArt.PAPER_INK, MenuArt.PAPER_INK, title ? GameFont.BOLD : 0);
        return t;
    }

    static final float STRIP_MARGIN = 10, STRIP_END = 64, TEXT_INSET = 5;

    private void strip(LinearLayout text) {
        MenuArt.Art look = MenuArt.get();
        if (!space || MenuArt.border(a.prefs) != MenuArt.STRIPS || look.paper == null || look.paperEnd == null) return;
        text.setBackground(new MenuArt.Strip(look, text, px(STRIP_MARGIN), px(STRIP_END)));
        int pad = MenuArt.Strip.pad(look, px(STRIP_END), px(STRIP_MARGIN));
        text.setPadding(pad, px(8), pad, px(8));
    }

    private void frameRows() {
        if (scroll == null || !gameStyle) return;
        MenuArt.Art look = MenuArt.get();
        boolean on = space && MenuArt.border(a.prefs) == MenuArt.PAPER && look.paper != null;
        int edge = on ? Math.round(unit * 720 / 1080 * 16) : 0;
        scroll.setBackground(on ? new MenuArt.Frame(look, edge) : null);
        scroll.setPadding(edge, edge, edge, edge);
        scroll.setScrollBarStyle(View.SCROLLBARS_INSIDE_OVERLAY);
        int gutter = GameUi.scrollGutter(getContext());
        rows.setPadding(gutter, px(10), gutter, px(10));
        if (hintLine == null || !space) return;
        hintLine.setTextColor(ink(0));
        hintLine.setShadowLayer(outline() ? px(3) : 0, 0, outline() ? px(1) : 0, MenuArt.INK);
    }

    private static final Random PEEK = new Random();
    private java.util.List<MenuLineup.Figure> peekers;
    private final int[] peekWho = new int[2];
    private final float[] peekPos = new float[2];
    private long peekAt;

    private void repeek() {
        if (peekers == null || peekers.isEmpty()) return;
        int n = peekers.size();
        peekWho[0] = PEEK.nextInt(n);
        peekWho[1] = n > 1 ? (peekWho[0] + 1 + PEEK.nextInt(n - 1)) % n : peekWho[0];
        peekPos[0] = PEEK.nextFloat();
        peekPos[1] = PEEK.nextFloat();
        peekAt = android.os.SystemClock.uptimeMillis();
        if (cast != null) cast.invalidate();
    }

    private final class Cast extends View {
        private final android.graphics.Paint paint = new android.graphics.Paint(android.graphics.Paint.FILTER_BITMAP_FLAG);
        private final MenuArt.Pacer pacer = new MenuArt.Pacer(this::invalidate);

        Cast() { super(OptionsMenu.this.getContext()); }

        private void drawPeekers(android.graphics.Canvas canvas) {
            if (peekers == null || peekers.isEmpty() || pageArea == null) return;
            float t = (android.os.SystemClock.uptimeMillis() - peekAt) / 1000f, room = Math.max(pageArea.left, getWidth() - pageArea.right);
            for (int side = 0; side < 2; side++) {
                MenuLineup.Figure f = peekers.get(peekWho[side]);
                float s = Math.min(room / (0.6f * f.wide), 150 * unit / f.tall), fw = f.wide * s, fh = f.tall * s;
                float[] p = DrcExtend.menuPeek(t, pageArea.top + fh, pageArea.bottom - fh, peekPos[side]);
                boolean left = side == 0;
                canvas.save();
                canvas.translate(left ? -fw / 2 + 0.6f * fw * p[1] : getWidth() + fw / 2 - 0.6f * fw * p[1], p[0]);
                canvas.rotate(left ? 10 : -10);
                MenuLineup.figure(canvas, f.img[f.walk.image(t * DrcExtend.FPS)], 0, fh / 2, s, left, paint);
                canvas.restore();
            }
            pacer.next();
        }

        private android.graphics.Rect box(View v) {
            android.graphics.Rect r = new android.graphics.Rect(0, 0, v.getWidth(), v.getHeight());
            root.offsetDescendantRectToMyCoords(v, r);
            return r;
        }

        @Override
        protected void onDraw(android.graphics.Canvas canvas) {
            drawPeekers(canvas);
            if (!artBg || art == null || footTabs[0] == null || footTabs[1] == null) return;
            android.graphics.Rect q = box(footTabs[0]), b = box(footTabs[1]);
            float bottom = Math.min(q.bottom, getHeight());
            float[][] at = MenuBackground.row(art.seen, q.right, b.left, bottom, bottom - q.top, tabH * 0.12f);
            if (at == null) return;
            for (int i = 0; i < at.length; i++) canvas.drawBitmap(art.cast[i], null, new RectF(at[i][0], at[i][1], at[i][2], at[i][3]), paint);
        }
    }

    private void infoAt(int x) {
        ViewGroup.LayoutParams lp = infoRoom.getLayoutParams();
        int room = Math.max(0, Math.round(pageArea.right - px(8) - x + tabH * 0.12f));
        if (lp.width == room) return;
        lp.width = room;
        infoRoom.setLayoutParams(lp);
        if (loading == null) sizeGameTabs();
    }

    private void artDone() {
        if (--artPending > 0 || loading == null || closing || !isShowing()) return;
        ((ViewGroup) loading.getParent()).removeView(loading);
        loading = null;
        showArt();
        sizeGameTabs();
        fill();
        root.setVisibility(View.VISIBLE);
        if (root.getTranslationX() != 0) slideIn();
        checkMenu();
    }

    OptionsMenu(MainActivity a) { this(a, false); }

    OptionsMenu(MainActivity a, boolean atStart) {
        super(a, android.R.style.Theme_Translucent_NoTitleBar_Fullscreen);
        this.a = a;
        this.atStart = atStart;
        gameStyle = true;
        languageAtOpen = a.gameLanguage();
        MenuSounds.prepare(a);
        GameIcons.prepare(a, this::artDone);
        GameFont.prepare(a, this::artDone);
        MenuArt.prepare(a, this::artDone);
        MenuBackground.prepare(a.getFilesDir(), a.gameDir(), this::artDone);
        DrcExtend.peekers(a, list -> {
            peekers = list;
            repeek();
        });
        dp = a.getResources().getDisplayMetrics().density;
        tab = lastTab;
        android.graphics.Rect win = a.getWindowManager().getCurrentWindowMetrics().getBounds();
        float wDp = win.width() / dp, hDp = win.height() / dp;
        if (gameStyle) {
            android.graphics.Insets cut = android.graphics.Insets.NONE;
            WindowInsets wi = a.getWindow().getDecorView().getRootWindowInsets();
            if (wi != null) cut = wi.getInsets(WindowInsets.Type.displayCutout());
            float w = win.width(), h = win.height();
            unit = Math.min(w / 1280f, h / 720f);
            paper = new RectF(cut.left + 20 * unit, h / 2 - 350 * unit, w - cut.right - 20 * unit, h / 2 + 350 * unit);
            float[] page = MenuRules.pageArea(w, h, unit, cut.top, cut.bottom);
            pageArea = new RectF(paper.left + 44 * unit, page[0], paper.right - 44 * unit, page[1]);
            tabTop = MenuRules.tabTop(h, unit);
            tabInset = Math.round(MenuRules.tabInset(cut.top, tabTop));
        }
        if (gameStyle) {
            tabH = Math.round(92 * unit);
            wDp = pageArea.width() / dp * 1.25f;
            hDp = pageArea.height() / dp * 1.25f;
        }
        s = Math.max(0.75f, Math.min(1f, Math.min(wDp / 1100f, hDp / 600f)));
        tsBase = 1 - (1 - s) * 0.6f;
        scaleText();
        compact = gameStyle || wDp < 1000 || hDp < 520;
        arrowW = px(56);
    }

    private int px(float v) { return Math.round(v * dp * s); }

    private void scaleText() { ts = tsBase * AppDensity.textScale(a.prefs) / a.getResources().getConfiguration().fontScale; }

    private void sp(TextView v, float size) { v.setTextSize(TypedValue.COMPLEX_UNIT_SP, size * ts); }

    @Override
    protected void onCreate(Bundle state) {
        super.onCreate(state);
        Window w = getWindow();
        w.setBackgroundDrawable(new ColorDrawable(atStart ? SLATE : Color.TRANSPARENT));
        if (!atStart) w.setWindowAnimations(0);
        w.setLayout(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.MATCH_PARENT);
        w.getAttributes().layoutInDisplayCutoutMode = android.view.WindowManager.LayoutParams.LAYOUT_IN_DISPLAY_CUTOUT_MODE_SHORT_EDGES;

        root = new FrameLayout(getContext());
        if (!atStart) root.setBackgroundColor(SLATE);
        if (!gameStyle) root.setOnApplyWindowInsetsListener((v, in) -> {
            android.graphics.Insets c = in.getInsets(WindowInsets.Type.displayCutout());
            v.setPadding(c.left, c.top, c.right, c.bottom);
            return in;
        });
        LinearLayout panel = new LinearLayout(getContext());
        panel.setOrientation(LinearLayout.VERTICAL);
        if (!gameStyle) panel.setBackground(new GameUi.Parchment(getContext()));
        if (gameStyle) {
            sheet = new View(getContext());
            sheet.setBackground(new GameUi.GameSheet(getContext()));
            FrameLayout.LayoutParams slp = new FrameLayout.LayoutParams(Math.round(paper.width()), Math.round(paper.height()));
            slp.leftMargin = Math.round(paper.left);
            slp.topMargin = Math.round(paper.top);
            root.addView(sheet, slp);
            root.addView(cast = new Cast(), new FrameLayout.LayoutParams(-1, -1));
            showArt();
        }
        if (compact) panel.setPadding(px(20), px(12), px(20), px(8));
        else panel.setPadding(px(28), px(18), px(28), px(14));
        FrameLayout.LayoutParams plp = new FrameLayout.LayoutParams(-1, -1);
        if (compact) plp.setMargins(px(10), px(8), px(10), px(8));
        else plp.setMargins(px(26), px(18), px(26), px(18));
        if (gameStyle) {
            plp = new FrameLayout.LayoutParams(Math.round(pageArea.width()), Math.round(pageArea.height()));
            plp.leftMargin = Math.round(pageArea.left);
            plp.topMargin = Math.round(pageArea.top);
            panel.setPadding(px(8), px(4), px(8), px(4));
        }
        root.addView(panel, plp);

        LinearLayout top = new LinearLayout(getContext());
        top.setGravity(Gravity.CENTER_VERTICAL);
        LinearLayout strip = new LinearLayout(getContext());
        strip.setGravity(Gravity.CENTER_VERTICAL);
        strip.setPadding(px(2), px(2), px(2), px(2));
        tabScroll = new android.widget.HorizontalScrollView(getContext());
        tabScroll.setHorizontalScrollBarEnabled(false);
        tabScroll.setOverScrollMode(View.OVER_SCROLL_NEVER);
        tabScroll.addView(strip, new FrameLayout.LayoutParams(-2, -2));
        top.addView(tabScroll, new LinearLayout.LayoutParams(0, -2, 1));
        ImageView info = null;
        FrameLayout.LayoutParams ilp = null;
        if (gameStyle && !atStart) {
            info = new ImageView(getContext());
            info.setImageDrawable(new GameUi.InfoIcon(getContext()));
            info.setScaleType(ImageView.ScaleType.FIT_CENTER);
            info.setFocusable(true);
            info.setContentDescription(a.getString(R.string.menu_about));
            info.setImageTintMode(android.graphics.PorterDuff.Mode.MULTIPLY);
            info.setImageTintList(GameUi.pressTint());
            info.setOnClickListener(v -> { sound(MenuSounds.DECIDE); a.showLicenses(); });
            android.util.DisplayMetrics m = getContext().getResources().getDisplayMetrics();
            int size = BannerFit.cornerSize(m.widthPixels, m.heightPixels), winW = a.getWindowManager().getCurrentWindowMetrics().getBounds().width();
            ilp = new FrameLayout.LayoutParams(size, size, Gravity.TOP | Gravity.RIGHT);
            top.addView(infoRoom = new android.widget.Space(getContext()), new LinearLayout.LayoutParams(0, 0));
            infoAt(BannerFit.corner(winW, size, (int) (12 * dp), 0, 0, 0, false, new java.util.ArrayList<>())[0]);
            final FrameLayout.LayoutParams lp = ilp;
            info.setOnApplyWindowInsetsListener((v, in) -> {
                infoAt(MainActivity.placeCorner(v, lp, in, false, a.getWindowManager().getCurrentWindowMetrics().getBounds().width(), dp)[0]);
                return in;
            });
        }
        if (atStart) {
            TextView v = new GameUi.OutlinedText(getContext());
            v.setText(a.getString(R.string.start_states_title).toUpperCase(java.util.Locale.ROOT));
            v.setContentDescription(a.getString(R.string.start_states_title_hint));
            v.setTypeface(Typeface.create("sans-serif-black", Typeface.NORMAL));
            v.setTextColor(Color.WHITE);
            v.setGravity(Gravity.CENTER);
            v.setPadding(px(26), px(6), px(26), px(8));
            v.setBackground(new GameUi.TabPlate(getContext(), true, TAB_COLORS[0]));
            sp(v, 26);
            ((GameUi.OutlinedText) v).outline = TAB_COLORS[0].dark;
            v.setFocusable(true);
            v.setOnClickListener(x -> closeToGame());
            if (gameStyle) {
                GameUi.Palette pal = TAB_COLORS[0];
                v.setBackground(new GameUi.TabPlate(getContext(), true, pal));
                v.setTextColor(pal.dark);
                ((GameUi.OutlinedText) v).outline = Color.WHITE;
                startPlate = (GameUi.OutlinedText) v;
            }
            strip.addView(v, new LinearLayout.LayoutParams(-2, -2));
        }
        for (int i = 0; i < TABS && !atStart; i++) {
            final int t = i;
            TextView v = new GameUi.OutlinedText(getContext());
            v.setText(a.getString(TAB_NAMES[i]).toUpperCase(java.util.Locale.ROOT));
            v.setTypeface(Typeface.create("sans-serif-black", Typeface.NORMAL));
            v.setTextColor(Color.WHITE);
            v.setGravity(Gravity.CENTER);
            v.setPadding(px(26), px(6), px(26), px(8));
            v.setFocusable(true);
            v.setOnClickListener(x -> changeTab(t, Integer.signum(t - tab)));
            tabs[i] = v;
            v.setDefaultFocusHighlightEnabled(false);
            LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(-2, -2);
            lp.rightMargin = px(10);
            if (gameStyle) {
                lp = new LinearLayout.LayoutParams(-2, tabH);
                lp.rightMargin = i < TABS - 1 ? Math.round(tabH * 0.12f) : 0;
                v.setPadding(0, 0, 0, 0);
                v.setMaxLines(1);
            }
            strip.addView(v, lp);
        }
        if (gameStyle) {
            strip.setGravity(Gravity.TOP);
            strip.setBaselineAligned(false);
            strip.setPadding(px(2), 0, px(2), px(2));
        }
        if (!atStart && !gameStyle) {
            TextView back = barButton(a.getString(R.string.opt_back), v -> onBackPressed());
            LinearLayout.LayoutParams backLp = new LinearLayout.LayoutParams(px(130), px(46));
            backLp.leftMargin = px(10);
            top.addView(back, backLp);
        }
        LinearLayout.LayoutParams topLp = new LinearLayout.LayoutParams(-1, -2);
        if (gameStyle) {
            topLp.topMargin = Math.round(tabTop - pageArea.top) - px(4);
            panel.setClipChildren(false);
            panel.setClipToPadding(false);
            root.setClipChildren(false);
        }
        panel.addView(top, topLp);

        LinearLayout body = new LinearLayout(getContext());
        scroll = new ScrollView(getContext());
        rows = new LinearLayout(getContext());
        rows.setOrientation(LinearLayout.VERTICAL);
        rows.setPadding(0, px(10), 0, px(10));
        scroll.addView(rows, new FrameLayout.LayoutParams(-1, -2));
        scroll.setVerticalFadingEdgeEnabled(false);
        GameUi.themeScroll(scroll);
        body.addView(scroll, new LinearLayout.LayoutParams(0, -1, 1));
        panel.addView(body, new LinearLayout.LayoutParams(-1, 0, 1));

        TextView hint = new TextView(getContext());
        hint.setText(atStart ? R.string.start_states_pad_hint : R.string.opt_pad_hint);
        hint.setTextColor(HINT);
        hintLine = hint;
        sp(hint, hintSp = 13);
        hint.setGravity(Gravity.END | Gravity.CENTER_VERTICAL);
        if (compact) {
            LinearLayout bottom = new LinearLayout(getContext());
            bottom.setGravity(Gravity.CENTER_VERTICAL);
            bottom.setPadding(0, px(6), 0, 0);
            TextView quit = barButton(a.getString(R.string.opt_quit), v -> askQuit());
            LinearLayout.LayoutParams qlp = new LinearLayout.LayoutParams(px(130), px(46));
            qlp.rightMargin = px(10);
            if (gameStyle) {
                quit = footTabs[0] = footPlate(a.getString(R.string.opt_quit), GameIcons.QUIT, GameIcons.QUIT_DOWN, GameUi.CORAL.dark, this::askQuit);
                qlp = new LinearLayout.LayoutParams(-2, tabH);
                qlp.rightMargin = Math.round(tabH * 0.12f);
            }
            bottom.addView(quit, qlp);
            sp(hint, hintSp = 11);
            hint.setMaxLines(2);
            hint.setEllipsize(android.text.TextUtils.TruncateAt.END);
            if (gameStyle) {
                sp(hint, hintSp = 14);
                hint.setTextColor(faint(GameUi.OPTION_HINT));
                hint.setGravity(Gravity.CENTER);
                hint.setPadding(px(8), px(4), px(8), 0);
                if (atStart) panel.addView(hint, new LinearLayout.LayoutParams(-1, -2));
                bottom.addView(new android.widget.Space(getContext()), new LinearLayout.LayoutParams(0, 0, 1));
            } else {
                bottom.addView(hint, new LinearLayout.LayoutParams(0, -2, 1));
            }
            LinearLayout.LayoutParams blp = new LinearLayout.LayoutParams(-1, -2);
            if (gameStyle && !atStart) {
                GameUi.OutlinedText t = footPlate(a.getString(R.string.opt_back), GameIcons.BACK, GameIcons.BACK_DOWN, 0xFF1E1E1E, this::onBackPressed);
                footTabs[1] = t;
                LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(-2, tabH);
                lp.leftMargin = Math.round(tabH * 0.12f);
                bottom.addView(t, lp);
            }
            panel.addView(bottom, blp);
            for (TextView f : footTabs) if (f != null && cast != null) f.addOnLayoutChangeListener((v, l, t, r, b, ol, ot, or, ob) -> cast.invalidate());
        } else {
            panel.addView(hint, new LinearLayout.LayoutParams(-1, -2));
        }

        if (info != null) root.addView(info, ilp);
        setContentView(root);
        fitToWindow(root);
        if (artPending > 0) {
            root.setVisibility(View.INVISIBLE);
            loading = new android.widget.ProgressBar(getContext());
            addContentView(loading, new FrameLayout.LayoutParams(-2, -2, Gravity.CENTER));
        }
        WindowInsetsController ic = w.getInsetsController();
        if (ic != null) {
            ic.hide(WindowInsets.Type.systemBars());
            ic.setSystemBarsBehavior(WindowInsetsController.BEHAVIOR_SHOW_TRANSIENT_BARS_BY_SWIPE);
        }
        if (atStart) {
            page = this::startPage;
            fill();
            if (gameStyle) sizeGameTabs();
        } else {
            selectTab(tab);
            if (artPending <= 0) checkMenu();
        }
    }

    @Override
    public void onWindowFocusChanged(boolean hasFocus) {
        super.onWindowFocusChanged(hasFocus);
        if (hasFocus && padOpened) {
            padOpened = false;
            tabs[tab].requestFocusFromTouch();
        }
        if (hasFocus && lostFocus) fill();
        if (!hasFocus) lostFocus = true;
    }

    private boolean lostFocus;
    private boolean padOpened;

    @Override
    public boolean onKeyDown(int code, KeyEvent e) {
        switch (code) {
            case KeyEvent.KEYCODE_BUTTON_L1: if (!atStart) changeTab((tab + TABS - 1) % TABS, -1); return true;
            case KeyEvent.KEYCODE_BUTTON_R1: if (!atStart) changeTab((tab + 1) % TABS, 1); return true;
            case KeyEvent.KEYCODE_BUTTON_A: case KeyEvent.KEYCODE_BUTTON_B: {
                if (code == InputMapper.menuBack()) { onBackPressed(); return true; }
                View f = getCurrentFocus();
                if (f != null) f.performClick();
                return true;
            }
            case KeyEvent.KEYCODE_BUTTON_MODE: return true;
            case KeyEvent.KEYCODE_BUTTON_SELECT:
                if (e.getRepeatCount() == 0) rows.postDelayed(selectHeld, 600);
                return true;
            default:
                if (atStart || (a.inputMapper().bitFor(code) & Native.PLUS) == 0) return super.onKeyDown(code, e);
                if (e.getRepeatCount() == 0) closeToGame();
                return true;
        }
    }

    private void sound(int s) { MenuSounds.play(a, s); }

    private void changeTab(int t, int dir) {
        boolean move = t != tab;
        if (move) sound(MenuSounds.TAB);
        selectTab(t);
        if (move && tab == t) slide(rows, dir * rows.getWidth(), 0, MenuRules.TAB_FRAMES, null);
        if (move && tab == t) repeek();
        if (move && artBg) MenuBackground.repose(a.getFilesDir(), () -> {
            MenuBackground.Art now = MenuBackground.get();
            if (!artBg || now == null) return;
            art = now;
            cast.invalidate();
        });
    }

    static void slide(View v, float from, float to, int frames, Runnable end) {
        v.animate().cancel();
        v.setTranslationX(from);
        android.view.ViewPropertyAnimator an = v.animate().translationX(to).setDuration(MenuRules.frames(frames)).setInterpolator(MenuRules::ease);
        if (end != null) an.withEndAction(end);
        an.start();
    }

    private int windowWidth() { return a.getWindowManager().getCurrentWindowMetrics().getBounds().width(); }

    private void slideIn() {
        slide(root, root.getTranslationX(), 0, MenuRules.OPEN_FRAMES, () -> {
            if (cast != null) cast.invalidate();
        });
    }

    private boolean closing;

    private void askQuit() {
        sound(MenuSounds.DECIDE);
        new GameDialog(getContext()).title(R.string.opt_quit).message(R.string.quit_confirm)
                .button(R.string.opt_cancel, null)
                .button(R.string.opt_quit, a::quitApp).destructive().show();
    }

    @Override
    public boolean dispatchKeyEvent(KeyEvent e) {
        int code = e.getKeyCode();
        boolean dpad = e.getAction() == KeyEvent.ACTION_DOWN && (code == KeyEvent.KEYCODE_DPAD_UP || code == KeyEvent.KEYCODE_DPAD_DOWN
                || code == KeyEvent.KEYCODE_DPAD_LEFT || code == KeyEvent.KEYCODE_DPAD_RIGHT);
        View before = dpad ? getCurrentFocus() : null;
        if (closing) return true;
        if (dpad && before != null && e.getRepeatCount() == 0) {
            int row = subRows.contains(before) ? MenuRules.ROW_SUBMENU
                    : before.getTag() == GameUi.TITLE && before.getParent() == rows && page != null ? MenuRules.ROW_TITLE : -1;
            int act = row < 0 ? MenuRules.PAD_NONE : MenuRules.padKey(row, padDx(code));
            if (act == MenuRules.PAD_OPEN) {
                before.performClick();
                return true;
            }
            if (act == MenuRules.PAD_BACK) {
                onBackPressed();
                return true;
            }
        }
        boolean r = super.dispatchKeyEvent(e);
        if (before != null && getCurrentFocus() != before) sound(MenuSounds.CURSOR);
        return r;
    }

    private static int padDx(int code) { return code == KeyEvent.KEYCODE_DPAD_RIGHT ? 1 : code == KeyEvent.KEYCODE_DPAD_LEFT ? -1 : 0; }

    private Runnable page;
    private boolean onPacksPage;
    private final java.util.ArrayDeque<Runnable> pageStack = new java.util.ArrayDeque<>();
    private final java.util.ArrayDeque<Integer> openers = new java.util.ArrayDeque<>();
    private Runnable filledPage;
    private int filledTab = -1;

    private final java.util.Map<View, Runnable> opens = new java.util.HashMap<>();
    private final java.util.Map<GameUi.OutlinedText, String[]> values = new java.util.LinkedHashMap<>();

    private void pageRow(int label, int hint, String value, Runnable p) {
        LinearLayout r = row(label, hint);
        opens.put(r, p);
        submenu(r, value, () -> openPage(p));
    }

    private void checkMenu() {
        if (!atStart && MainActivity.buttonCheck()) rows.post(this::walkMenu);
    }

    private void walkMenu() {
        java.util.ArrayDeque<Object[]> todo = new java.util.ArrayDeque<>();
        for (int t = TABS - 1; t >= 0; t--) todo.push(new Object[] {t, null, a.getString(TAB_NAMES[t])});
        walkNext(todo, tab);
    }

    private void walkNext(java.util.ArrayDeque<Object[]> todo, int back) {
        Object[] step = todo.poll();
        if (step == null) {
            selectTab(back);
            android.util.Log.i("MenuCheck", "done");
            return;
        }
        int t = (Integer) step[0];
        selectTab(t);
        page = (Runnable) step[1];
        fill();
        rows.postDelayed(() -> {
            java.util.List<Object[]> sub = walkPage(t, (String) step[2]);
            for (int i = sub.size() - 1; i >= 0; i--) todo.push(sub.get(i));
            walkNext(todo, back);
        }, 250);
    }

    private java.util.List<Object[]> walkPage(int t, String path) {
        String group = "";
        int n = 0;
        java.util.List<Object[]> sub = new java.util.ArrayList<>();
        for (int i = 0; i < rows.getChildCount(); i++) {
            View v = rows.getChildAt(i);
            if (v.getTag() == HEADING) group = String.valueOf(((TextView) v).getText());
            boolean row = v instanceof LinearLayout || v instanceof TextView && v.hasOnClickListeners() && v.getTag() != GameUi.TITLE;
            if (!row) continue;
            n++;
            String label = firstText(v);
            android.util.Log.i("MenuCheck", "row " + path + " | " + label + " | " + group + (v.getTag() == DISABLED ? " | disabled" : ""));
            if (opens.containsKey(v)) sub.add(new Object[] {t, opens.get(v), path + " › " + label});
        }
        android.util.Log.i("MenuCheck", "page " + path + " | rows=" + n);
        int[] at = new int[2];
        for (java.util.Map.Entry<GameUi.OutlinedText, String[]> e : values.entrySet()) {
            GameUi.OutlinedText b = e.getKey();
            b.getLocationInWindow(at);
            java.util.List<String> bad = new java.util.ArrayList<>();
            RectF[] p = b.parts();
            for (int i = 0; i <= 2; i += 2)
                if (p[i] != null && (p[i].left < 0 || p[i].top < 0 || p[i].right > b.getWidth() || p[i].bottom > b.getHeight()))
                    bad.add((i == 0 ? "left" : "right") + " arrow outside " + p[i].toShortString() + " in " + b.getWidth() + "x" + b.getHeight());
            if (p[1] != null) {
                if (p[1].left < 0 || p[1].right > b.getWidth()) bad.add("text outside " + p[1].toShortString());
                if (p[0] != null && p[1].left < p[0].right) bad.add("text over left arrow");
                if (p[2] != null && p[1].right > p[2].left) bad.add("text over right arrow");
            }
            int avail = b.getWidth() - b.getCompoundPaddingLeft() - b.getCompoundPaddingRight();
            android.util.Log.i("MenuCheck", "button " + path + " | " + b.getText() + " | w=" + b.getWidth() + " right=" + (at[0] + b.getWidth())
                    + " values=" + e.getValue().length + " | " + (bad.isEmpty() ? "ok" : String.join("; ", bad)));
            for (String s : e.getValue())
                android.util.Log.i("MenuCheck", "value " + path + " | " + s + " | fit="
                        + String.format(java.util.Locale.ROOT, "%.2f", Math.min(1f, avail / Math.max(1f, b.textWidth(s, b.getHeight())))));
        }
        logArt(path, rows);
        return sub;
    }

    private static void logArt(String path, View v) {
        if (v instanceof ViewGroup)
            for (int i = 0; i < ((ViewGroup) v).getChildCount(); i++) logArt(path, ((ViewGroup) v).getChildAt(i));
        if (!(v instanceof GameUi.OutlinedText)) return;
        GameUi.OutlinedText b = (GameUi.OutlinedText) v;
        RectF[] p = b.parts();
        Drawable[] d = b.getCompoundDrawables();
        for (int i = 0; i <= 2; i += 2) {
            if (p[i] == null || !(d[i].getCurrent() instanceof android.graphics.drawable.BitmapDrawable)) continue;
            android.graphics.Bitmap bm = ((android.graphics.drawable.BitmapDrawable) d[i].getCurrent()).getBitmap();
            android.graphics.Rect o = GameUi.opaque(bm);
            float sx = p[i].width() / bm.getWidth(), sy = p[i].height() / bm.getHeight();
            boolean icon = b.getText().length() == 0;
            android.util.Log.i("MenuCheck", String.format(java.util.Locale.ROOT, "art %s | %s | %s %s | pill=%dx%d art=%.1f,%.1f,%.1f,%.1f",
                    path, icon ? b.getContentDescription() : b.getText(), icon ? "icon" : "value", i == 0 ? "left" : "right",
                    b.getWidth(), b.getHeight(), p[i].left + o.left * sx, p[i].top + o.top * sy,
                    p[i].left + o.right * sx, p[i].top + o.bottom * sy));
        }
    }

    private static String firstText(View v) {
        if (v instanceof TextView) return String.valueOf(((TextView) v).getText());
        if (v instanceof ViewGroup)
            for (int i = 0; i < ((ViewGroup) v).getChildCount(); i++) {
                String t = firstText(((ViewGroup) v).getChildAt(i));
                if (t != null) return t;
            }
        return null;
    }

    private void openPage(Runnable p) {
        int[] at = focusPath(getCurrentFocus());
        openers.push(at == null ? -1 : at[0]);
        if (page != null) pageStack.push(page);
        page = p;
        fill();
        scroll.scrollTo(0, 0);
        int n = rows.getChildCount();
        boolean[][] f = focusables();
        int first = MenuRules.firstFocus(f[0], f[1]);
        if (first >= 0) rows.getChildAt(first).requestFocus();
        else if (n > 0) rows.getChildAt(0).requestFocus();
    }

    private boolean[][] focusables() {
        int n = rows.getChildCount();
        boolean[] can = new boolean[n], delete = new boolean[n];
        for (int i = 0; i < n; i++) {
            View v = rows.getChildAt(i);
            can[i] = v.getTag() != GameUi.TITLE && v.isEnabled()
                    && (v.isFocusable() || v instanceof ViewGroup && !v.getFocusables(View.FOCUS_DOWN).isEmpty());
            delete[i] = v.getTag() == DELETE;
        }
        return new boolean[][] {can, delete};
    }

    private void popPage() {
        page = pageStack.poll();
        Integer at = openers.poll();
        fill();
        if (at != null && at >= 0 && at < rows.getChildCount()) rows.getChildAt(at).requestFocus();
    }

    private int[] focusPath(View f) {
        if (f == null || rows == null) return null;
        if (f.getParent() == rows) return new int[] {rows.indexOfChild(f), -1};
        if (!(f.getParent() instanceof ViewGroup) || ((View) f.getParent()).getParent() != rows) return null;
        ViewGroup row = (ViewGroup) f.getParent();
        return new int[] {rows.indexOfChild(row), row.indexOfChild(f)};
    }

    @Override
    public void onBackPressed() {
        if (atStart) dismiss();
        else if (onPacksPage && a.askRestartForPacks(this::onBackPressed)) {
        } else if (page != null) {
            sound(MenuSounds.CANCEL);
            popPage();
        } else {
            closeToGame();
        }
    }

    void closeToGame() {
        if (closing || !atStart && a.askRestartForPacks(this::closeToGame)) return;
        if (loading != null || !MenuRules.menuFx(atStart, a.inFront())) {
            closing = true;
            dismiss();
            return;
        }
        closing = true;
        sound(MenuSounds.CLOSE);
        MenuMusic.fadeOut(MenuRules.frames(MenuRules.CLOSE_FRAMES));
        slideSide = MenuRules.side(SIDES);
        a.menuClosing();
        slide(root, root.getTranslationX(), slideSide * windowWidth(), MenuRules.CLOSE_FRAMES, () -> {
            if (isShowing() && !a.isDestroyed()) dismiss();
        });
    }

    @Override
    public boolean dispatchTouchEvent(android.view.MotionEvent e) { return closing || super.dispatchTouchEvent(e); }

    private boolean pausedGame;
    private boolean onlyOnGamePad;

    void onlyOnGamePad(boolean on) {
        onlyOnGamePad = on;
        if (getWindow() == null) return;
        android.view.WindowManager.LayoutParams lp = getWindow().getAttributes();
        lp.alpha = on ? 0f : 1f;
        getWindow().setAttributes(lp);
    }

    @Override
    protected void onStart() {
        super.onStart();
        if (onlyOnGamePad) onlyOnGamePad(true);
        MainActivity.dialogShown(this);
        a.menuPace();
        boolean fx = MenuRules.menuFx(atStart, a.inFront());
        if (fx) slideSide = MenuRules.side(SIDES);
        pausedGame = !atStart;
        a.menuShown(true, pausedGame);
        if (fx) {
            sound(MenuSounds.OPEN);
            root.setTranslationX(slideSide * windowWidth());
            if (root.getVisibility() == View.VISIBLE) slideIn();
        }
        ((android.hardware.input.InputManager) a.getSystemService(Context.INPUT_SERVICE)).registerInputDeviceListener(devices, null);
    }

    @Override
    protected void onStop() {
        if (rows != null) rows.removeCallbacks(reloadSounds);
        if (screens != null) screens.stop();
        MainActivity.dialogGone(this);
        a.menuShown(false, pausedGame);
        pausedGame = false;
        ((android.hardware.input.InputManager) a.getSystemService(Context.INPUT_SERVICE)).unregisterInputDeviceListener(devices);
        super.onStop();
    }

    private void fitToWindow(View content) {
        android.graphics.Rect win = a.getWindowManager().getCurrentWindowMetrics().getBounds();
        View parent = (View) content.getParent();
        if (parent == null || win.width() <= 0 || win.height() <= 0) return;
        parent.addOnLayoutChangeListener((v, l, t, r, b, ol, ot, or, ob) -> {
            if (r - l <= 0 || b - t <= 0) return;
            float fx = (r - l) / (float) win.width(), fy = (b - t) / (float) win.height();
            boolean same = Math.abs(fx - 1) < 0.01f && Math.abs(fy - 1) < 0.01f || Math.abs(fx - fy) > 0.01f;
            float sx = same ? 1 : fx, sy = same ? 1 : fy;
            if (Math.abs(sx - content.getScaleX()) < 0.005f && Math.abs(sy - content.getScaleY()) < 0.005f) return;
            android.util.Log.i("paintsplash", "options page: window " + (r - l) + "x" + (b - t) + ", laid out for " + win.width() + "x" + win.height());
            v.post(() -> {
                content.setLayoutParams(same ? new FrameLayout.LayoutParams(-1, -1) : new FrameLayout.LayoutParams(win.width(), win.height()));
                content.setPivotX(0);
                content.setPivotY(0);
                content.setScaleX(sx);
                content.setScaleY(sy);
            });
        });
    }

    private int arrowW;
    private void pageTitle(int title) { pageTitle(a.getString(title)); }

    private void pageTitle(String title) {
        MenuText t = band(title, true);
        Drawable back = new GameUi.Glyph(GameFont.FONT, GameUi.BACK_GLYPH, Color.WHITE, MenuArt.INK);
        int bh = Math.round(t.getTextSize() * 1.1f);
        back.setBounds(0, 0, bh, bh);
        t.setCompoundDrawables(back, null, null, null);
        t.setCompoundDrawablePadding(px(10));
        t.setFocusable(true);
        t.setDefaultFocusHighlightEnabled(false);
        t.setBackground(new android.graphics.drawable.LayerDrawable(new Drawable[] {new GameUi.GameBand(getContext(), GameIcons.HEADER),
                states(new ColorDrawable(0), new GameUi.CursorCorners())}));
        t.setOnClickListener(v -> onBackPressed());
        t.setTag(GameUi.TITLE);
    }

    private void frameGenPage() {
        pageTitle(R.string.opt_framegen);
        if (!a.hasFrameGenDll()) {
            note(a.getString(R.string.fg_about));
            submenu(R.string.opt_fg_choose_dll, R.string.fg_not_installed, "", a::pickDll);
            return;
        }
        String err = Native.frameGenError();
        if (a.frameGenSwitchedOn() && !err.isEmpty()) note(a.getString(R.string.fg_error, err));
        boolean live = FrameRate.lossless(frameRate(frameRates()));
        if (!live) note(a.getString(R.string.fg_needs_rate));
        String[] modes = {a.getString(R.string.fg_performance), a.getString(R.string.fg_quality)};
        choice(R.string.opt_fg_network, R.string.opt_fg_network_hint, modes, a.prefs.getBoolean("fg_quality", false) ? 1 : 0, i -> a.setFrameGen("fg_quality", i == 1));
        if (!live) dimLast();
        String[] flows = new String[MainActivity.FG_FLOW_SCALES.length];
        for (int i = 0; i < flows.length; i++) flows[i] = Math.round(Float.parseFloat(MainActivity.FG_FLOW_SCALES[i]) * 100) + "%";
        choice(R.string.opt_fg_flow, R.string.opt_fg_flow_hint, flows, indexOf(MainActivity.FG_FLOW_SCALES, a.prefs.getString("fg_flow_scale", "0.5"), 1),
                i -> a.setFrameGenFlow(MainActivity.FG_FLOW_SCALES[i]));
        if (!live) dimLast();
        toggle(R.string.opt_fg_ui, R.string.opt_fg_ui_hint, a.prefs.getBoolean("fg_ui_detection", true), on -> a.setFrameGen("fg_ui_detection", on));
        if (!live) dimLast();
        LinearLayout dll = row(R.string.opt_fg_choose_dll, a.frameGenDllTested() ? R.string.fg_dll_tested_hint : R.string.fg_dll_untested_hint);
        addTrash(dll, a.getString(R.string.opt_fg_remove_dll), this::askRemoveDll);
        submenu(dll, "", a::pickDll);
    }

    private static final Object DISABLED = new Object(), DELETE = new Object();

    private void dimLast() {
        View r = rows.getChildAt(rows.getChildCount() - 1);
        r.setEnabled(false);
        r.setFocusable(false);
        r.setClickable(false);
        r.setAlpha(0.4f);
        r.setTag(DISABLED);
    }

    private int[] frameRates() { return FrameRate.values(a.hasFrameGenDll(), a.displayHz()); }

    private int frameRate(int[] rates) { return a.frameRate(rates); }

    private void addTrash(LinearLayout row, String desc, Runnable ask) { addIconButton(row, R.drawable.opt_trash, desc, ask); }

    private GameUi.OutlinedText addIconButton(LinearLayout row, int art, String desc, Runnable run) {
        LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(iconW(), valueH());
        lp.rightMargin = px(10);
        GameUi.OutlinedText b = iconButton(art, desc, run);
        row.addView(b, lp);
        row.setOnKeyListener((v, code, e) -> e.getAction() == KeyEvent.ACTION_DOWN && code == KeyEvent.KEYCODE_DPAD_LEFT && b.requestFocus());
        b.setOnKeyListener((v, code, e) -> e.getAction() == KeyEvent.ACTION_DOWN && code == KeyEvent.KEYCODE_DPAD_RIGHT && row.requestFocus());
        return b;
    }

    private void rumbleButton(LinearLayout row) {
        int state = MenuRules.rumbleTest(a.prefs.getBoolean("rumble", true), a.canRumble());
        if (state == MenuRules.RUMBLE_ABSENT) return;
        GameUi.OutlinedText b = (GameUi.OutlinedText) GameUi.barButton(getContext(), a.getString(R.string.opt_rumble_test), v -> { sound(MenuSounds.DECIDE); a.testRumble(); }, true, true);
        GameUi.sizeValue(b, valueH());
        b.setDefaultFocusHighlightEnabled(false);
        LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(-2, valueH());
        lp.rightMargin = px(10);
        row.addView(b, lp);
        row.setOnKeyListener((v, code, e) -> e.getAction() == KeyEvent.ACTION_DOWN && code == KeyEvent.KEYCODE_DPAD_LEFT && b.requestFocus());
        b.setOnKeyListener((v, code, e) -> e.getAction() == KeyEvent.ACTION_DOWN && code == KeyEvent.KEYCODE_DPAD_RIGHT && row.requestFocus());
        if (state == MenuRules.RUMBLE_ACTIVE) return;
        b.setEnabled(false);
        b.setFocusable(false);
        b.setAlpha(0.4f);
        row.setOnKeyListener(null);
    }

    private void deleteRow(int label, int hint, int go, Runnable ask) {
        LinearLayout r = row(label, hint);
        GameUi.OutlinedText b = new GameUi.OutlinedText(getContext());
        b.setText(a.getString(go));
        GameUi.stripButton(b);
        b.setContentDescription(a.getString(label));
        b.setPadding(px(26), 0, px(26), 0);
        b.setMinWidth(iconW());
        r.setTag(DELETE);
        b.setFocusable(false);
        b.setClickable(false);
        b.setDuplicateParentStateEnabled(true);
        values.put(b, new String[] {b.getText().toString()});
        r.addView(b, new LinearLayout.LayoutParams(-2, valueH()));
        r.setOnClickListener(x -> { sound(MenuSounds.DECIDE); ask.run(); });
    }

    private GameUi.OutlinedText iconButton(int art, String desc, Runnable ask) {
        int h = valueH();
        GameUi.OutlinedText b = new GameUi.OutlinedText(getContext());
        GameUi.gameValue(b);
        Drawable d = getContext().getDrawable(art);
        int ih = Math.round(h * 0.9f);
        d.setBounds(0, 0, ih * d.getIntrinsicWidth() / d.getIntrinsicHeight(), ih);
        b.setCompoundDrawables(d, null, null, null);
        b.setPadding((iconW() - d.getBounds().width()) / 2, 0, 0, 0);
        b.setContentDescription(desc);
        b.setFocusable(true);
        b.setDefaultFocusHighlightEnabled(false);
        b.setOnClickListener(v -> { sound(MenuSounds.DECIDE); ask.run(); });
        return b;
    }

    private void askRemoveDll() {
        new GameDialog(getContext()).title(R.string.opt_fg_remove_dll).message(R.string.opt_fg_remove_confirm)
                .button(R.string.opt_cancel, null)
                .button(R.string.opt_fg_remove_dll, () -> { a.removeFrameGenDll(); fill(); }).destructive().show();
    }

    private void gpuDriverPage() {
        pageTitle(R.string.opt_gpu_driver);
        note(a.getString(R.string.gpu_driver_about));
        String running = Native.gpuDriverInfo();
        if (!running.isEmpty()) note(a.getString(R.string.gpu_driver_running, running));
        if (Native.gpuDriverFellBack()) note(a.getString(R.string.gpu_driver_fell_back, a.gpuDriverLabel()));
        String cur = a.gpuDriverId();
        driverRow(a.getString(R.string.gpu_driver_system), a.getString(R.string.gpu_driver_system_hint), cur.isEmpty(),
                () -> a.chooseGpuDriver("", a.getString(R.string.gpu_driver_system)), null);
        GpuDrivers.Driver bundled = GpuDrivers.bundled(getContext());
        if (bundled != null) {
            boolean active = bundled.id.equals(cur);
            driverRow(bundled.name + " (" + a.getString(R.string.gpu_driver_bundled) + ")", bundled.version, active, () -> {
                GameDialog dlg = new GameDialog(getContext()).title(bundled.name)
                        .message(bundled.version + (bundled.description.isEmpty() ? "" : "\n\n" + bundled.description))
                        .button(R.string.opt_cancel, null);
                if (!active) dlg.button(R.string.gpu_driver_use, () -> {
                    String id = GpuDrivers.seedBundled(getContext());
                    if (id != null) a.chooseGpuDriver(id, bundled.name);
                });
                dlg.show();
            }, null);
        }
        for (GpuDrivers.Driver d : GpuDrivers.list(getContext())) {
            boolean active = d.id.equals(cur);
            driverRow(d.name, d.version, active, () -> {
                GameDialog dlg = new GameDialog(getContext()).title(d.name)
                        .message(d.version + (d.description.isEmpty() ? "" : "\n\n" + d.description))
                        .button(R.string.gpu_driver_remove, () -> askRemoveDriver(d, active)).destructive();
                if (active) dlg.primary();
                else dlg.button(R.string.gpu_driver_use, () -> a.chooseGpuDriver(d.id, d.name)).primary();
                dlg.button(R.string.opt_cancel, null).show();
            }, () -> askRemoveDriver(d, active));
        }
        submenu(R.string.gpu_driver_install, R.string.gpu_driver_install_hint, "", a::pickDriver);
    }

    private void askRemoveDriver(GpuDrivers.Driver d, boolean active) {
        if (active) {
            a.removeGpuDriver(d.id, this::fill);
            return;
        }
        new GameDialog(getContext()).title(a.getString(R.string.gpu_driver_remove_named, d.name))
                .message(R.string.gpu_driver_remove_confirm)
                .button(R.string.opt_cancel, null)
                .button(R.string.gpu_driver_remove, () -> a.removeGpuDriver(d.id, this::fill)).destructive().show();
    }

    private void driverRow(String label, String hint, boolean active, Runnable click, Runnable remove) {
        LinearLayout r = rowText(label, hint == null || hint.isEmpty() ? null : hint);
        r.setOnClickListener(x -> click.run());
        if (gameStyle) {
            if (remove != null) addTrash(r, a.getString(R.string.gpu_driver_remove_named, label), remove);
            GameUi.OutlinedText b = active ? checkButton() : valueButton("", false, true);
            values.put(b, new String[0]);
            r.addView(b, new LinearLayout.LayoutParams(iconW(), valueH()));
            return;
        }
        TextView v = new TextView(getContext());
        v.setText(active ? "✓" : "›");
        v.setTextColor(active ? GameUi.GREEN.dark : INK);
        sp(v, active ? 22 : 16);
        v.setTypeface(Typeface.create("sans-serif-medium", Typeface.BOLD));
        r.addView(v, new LinearLayout.LayoutParams(-2, -2));
    }

    private GameUi.OutlinedText checkButton() {
        int h = valueH();
        GameUi.OutlinedText b = valueButton("", false, false);
        GameUi.gameValue(b);
        Drawable d = getContext().getDrawable(R.drawable.opt_check);
        int ih = Math.round(h * 0.9f), iw = ih * d.getIntrinsicWidth() / d.getIntrinsicHeight();
        d.setBounds(0, 0, iw, ih);
        b.setCompoundDrawables(d, null, null, null);
        b.setPadding((iconW() - iw) / 2, 0, 0, 0);
        b.setContentDescription("✓");
        return b;
    }

    private void devicesPage() {
        pageTitle(R.string.opt_page_devices);
        note(a.getString(a.tv ? R.string.devices_note_tv : R.string.devices_note));
        toggle(R.string.opt_pad_host, R.string.opt_pad_host_hint, a.prefs.getBoolean("pad_host", a.tv), a::setPadHost);
        if (!a.tv) submenu(R.string.opt_pad_play, R.string.opt_pad_play_hint, "", a::becomePad);
        submenu(R.string.opt_pad_screen, R.string.opt_pad_screen_hint, "", a::becomeScreen);
        submenu(R.string.opt_pad_cast, R.string.opt_pad_cast_hint, "", () -> a.localNetwork.use(() -> openPage(castPage)));
        toggle(R.string.opt_start_choice, R.string.opt_start_choice_hint, a.prefs.getBoolean(MainActivity.PREF_START_CHOICE, false),
                on -> a.prefs.edit().putBoolean(MainActivity.PREF_START_CHOICE, on).apply());
    }

    private ScreenFinder screens;
    private final Runnable castPage = this::castPage;

    private void castPage() {
        pageTitle(R.string.opt_pad_cast);
        if (screens == null) screens = new ScreenFinder(getContext(), () -> { if (page == castPage) fill(); });
        if (a.localNetwork.allowed()) screens.start();
        java.util.List<ScreenFinder.Screen> l = screens.found();
        note(a.getString(l.isEmpty() ? R.string.pad_cast_looking : R.string.pad_cast_pick));
        for (ScreenFinder.Screen s : l)
            driverRow(s.name, null, false, () -> a.inviteScreen(s, ok -> {
                if (ok) dismiss();
            }), null);
    }

    private void note(String text) {
        TextView t = menuText(false);
        t.setText(text);
        t.setTextColor(ink(INK));
        sp(t, ROW_HINT);
        t.setPadding(px(12), px(4), px(12), px(14));
        rows.addView(t, new LinearLayout.LayoutParams(-1, -2));
    }

    private void perfPage() {
        pageTitle(R.string.opt_perf);
        toggle(R.string.perf_show, 0, a.prefs.getBoolean("perf_hud", false), a::setPerfHud);
        if (a.hasSecondDisplay()) {
            boolean bottom = MenuRules.bottomLive(true, a.drcOnSecondDisplay(), a.gameOnSecondDisplay());
            choice(R.string.opt_perf_screen, bottom ? R.string.opt_perf_screen_hint : R.string.opt_second_screen_off_hint,
                    a.getResources().getStringArray(R.array.menu_screens), a.perfBottom() ? 1 : 0, a::setPerfScreen);
            if (!bottom) dimLast();
        }
        int bits = a.prefs.getInt("perf_items", PerfLine.ALL);
        for (int i = 0; i < MainActivity.PERF_BITS.length; i++) {
            int bit = MainActivity.PERF_BITS[i];
            indentNext = true;
            toggle(MainActivity.PERF_LABELS[i], 0, (bits & bit) != 0, on -> a.setPerfItem(bit, on));
            if (!a.prefs.getBoolean("perf_hud", false)) dimLast();
        }
        if (!a.perfMovable()) return;
        submenu(R.string.opt_perf_move, R.string.opt_perf_move_hint, "", () -> {
            a.movePerfOverlay();
            dismiss();
        });
        submenu(R.string.opt_perf_reset, 0, "", () -> { a.resetPerfOverlay(); fill(); });
    }

    private final Runnable selectHeld = this::closeToGame;

    @Override
    public boolean onKeyUp(int code, KeyEvent e) {
        if (code == KeyEvent.KEYCODE_BUTTON_SELECT) {
            rows.removeCallbacks(selectHeld);
            return true;
        }
        if (code == KeyEvent.KEYCODE_BUTTON_MODE) {
            closeToGame();
            return true;
        }
        return super.onKeyUp(code, e);
    }

    @Override
    public void dismiss() {
        if (!a.isDestroyed() && !a.gameLanguage().equals(languageAtOpen)) {
            languageAtOpen = a.gameLanguage();
            a.askRestartForLanguage(true);
        }
        rows.removeCallbacks(selectHeld);
        if (atStart && !loadChosen) Native.setStartHold(false);
        MenuBackground.release();
        super.dismiss();
    }

    private void selectTab(int t) {
        if (onPacksPage && a.askRestartForPacks(() -> selectTab(t))) return;
        page = null;
        pageStack.clear();
        openers.clear();
        tab = lastTab = t;
        for (int i = 0; i < TABS; i++) {
            boolean on = i == t;
            GameUi.Palette pal = TAB_COLORS[i];
            if (gameStyle) {
                tabs[i].setBackground(new GameUi.TabPlate(getContext(), on, pal));
                tabs[i].setTextColor(on ? pal.dark : Color.WHITE);
                ((GameUi.OutlinedText) tabs[i]).outline = on ? Color.WHITE : pal.dark;
                continue;
            }
            tabs[i].setBackground(new GameUi.TabPlate(getContext(), on, pal));
            sp(tabs[i], on ? 26 : 21);
            ((GameUi.OutlinedText) tabs[i]).outline = on ? pal.dark : pal.muted().dark;
        }
        if (gameStyle) sizeGameTabs();
        for (int i = 0; i < TABS; i++) tabs[i].setFocusedByDefault(i == t);
        if (getCurrentFocus() != null) tabs[t].requestFocus();
        View sel = tabs[t];
        tabScroll.post(() -> tabScroll.smoothScrollTo(sel.getLeft() - (tabScroll.getWidth() - sel.getWidth()) / 2, 0));
        fill();
        scroll.scrollTo(0, 0);
    }

    private void fill() {
        if (rows == null) return;
        a.menuPace();
        int[] focusAt = page == filledPage && tab == filledTab ? focusPath(getCurrentFocus()) : null;
        rows.removeAllViews();
        opens.clear();
        values.clear();
        onPacksPage = false;
        if (screens != null && page != castPage) screens.stop();
        if (page != null) page.run();
        else if (tab == 0) saves();
        else if (tab == 1) graphics();
        else if (tab == 2) controls();
        else if (tab == 3) game();
        else mods();
        if (!onPacksPage) orderHeld = null;
        frameRows();
        sizeValues();
        filledPage = page;
        filledTab = tab;
        if (focusAt != null && rows.getChildCount() > 0) {
            if (focusAt[0] >= rows.getChildCount()) focusAt = new int[] {rows.getChildCount() - 1, -1};
            View r = rows.getChildAt(focusAt[0]);
            if (!(focusAt[1] >= 0 && r instanceof ViewGroup && focusAt[1] < ((ViewGroup) r).getChildCount()
                    && ((ViewGroup) r).getChildAt(focusAt[1]).requestFocus()) && !r.requestFocus()) {
                boolean[][] f = focusables();
                int next = MenuRules.focusFrom(f[0], f[1], focusAt[0]);
                if (next >= 0) rows.getChildAt(next).requestFocus();
            }
        }
        View first = rows.getChildAt(0);
        MainActivity.checkButtons(page == null ? "options tab " + tab
                : "options page " + (first instanceof TextView ? ((TextView) first).getText() : ""), rows, true);
    }

    static final int[] AUTO_STATE_MINUTES = {0, 2, 5, 10};

    private void saves() {
        group(R.string.opt_group_saving);
        pageRow(R.string.opt_page_states, 0, "", this::statesPage);
        int minutes = Native.getOption("auto_state");
        int cur = 0;
        for (int i = 0; i < AUTO_STATE_MINUTES.length; i++) if (AUTO_STATE_MINUTES[i] == minutes) cur = i;
        choice(R.string.opt_auto_state, R.string.opt_auto_state_hint, a.getResources().getStringArray(R.array.auto_state_modes), cur,
                i -> a.setAutoState(AUTO_STATE_MINUTES[i]));
        toggle(R.string.opt_leave_state, R.string.opt_leave_state_hint, a.prefs.getBoolean("leave_state", false),
                on -> a.prefs.edit().putBoolean("leave_state", on).apply());
        choice(R.string.opt_start_mode, R.string.opt_start_mode_hint, a.getResources().getStringArray(R.array.start_modes), a.startMode(),
                i -> a.prefs.edit().putInt("start_mode", i).apply());
        pageRow(R.string.opt_page_backup, 0, "", this::backupPage);
        choice(R.string.opt_save_path, R.string.opt_save_path_hint, a.getResources().getStringArray(R.array.save_path_modes), Native.getOption("save_path"),
                i -> { Native.setOption("save_path", i); a.prefs.edit().putInt("save_path", i).apply(); });
        group(R.string.opt_group_delete);
        deleteRow(R.string.opt_delete_save, R.string.opt_delete_save_hint, R.string.delete_save_go, a::askDeleteSave);
        deleteRow(R.string.opt_reset_settings, R.string.opt_reset_settings_hint, R.string.reset_settings_go, a::askResetSettings);
    }

    private void statesPage() {
        pageTitle(R.string.opt_page_states);
        for (int slot = 1; slot <= 5; slot++) slotRow(slot, slotLabel(slot), true);
        boolean auto = Native.getOption("auto_state") != 0;
        for (int slot = 6; slot <= 7; slot++)
            if (auto || Native.saveSlotInfo(slot)[0].equals("1")) slotRow(slot, slotLabel(slot), false);
        if (Native.saveSlotInfo(8)[0].equals("1")) slotRow(8, slotLabel(8), false);
    }

    private void backupPage() {
        pageTitle(R.string.opt_page_backup);
        submenu(R.string.opt_backup_save, R.string.opt_backup_save_hint, "", a::backupSave);
        submenu(R.string.opt_restore_save, R.string.opt_restore_save_hint, "", a::restoreSave);
        submenu(R.string.opt_export, R.string.opt_export_hint, "", a::chooseExport);
        submenu(R.string.opt_import, R.string.opt_import_hint, "", a::chooseImport);
    }

    private void startPage() {
        java.util.List<Integer> slots = MainActivity.usedStateSlots(a.baseDir());
        if (slots.remove(Integer.valueOf(8))) slots.add(0, 8);
        for (int slot : slots) slotRow(slot, slotLabel(slot), false);
    }

    private String slotLabel(int slot) {
        return slot == 8 ? a.getString(R.string.opt_last_slot)
                : slot > 5 ? a.getString(R.string.opt_auto_slot, slot - 5) : a.getString(R.string.opt_slot, slot);
    }

    private void slotRow(int slot, String label, boolean canSave) {
        String[] info = Native.saveSlotInfo(slot);
        boolean used = info[0].equals("1"), compatible = info[1].equals("1");
        String when = info[2];
        long created = info.length > 5 ? Long.parseLong(info[5]) : 0;
        if (created > 0) {
            java.util.Locale loc = a.getResources().getConfiguration().getLocales().get(0);
            when = new java.text.SimpleDateFormat(android.text.format.DateFormat.getBestDateTimePattern(loc, "MMMdHHmmss"), loc)
                    .format(new java.util.Date(created * 1000));
        }
        String desc = !used ? a.getString(R.string.opt_slot_empty)
                : info[3].isEmpty() ? when : when + " · " + info[3];
        if (used && info[4].equals("pro"))
            desc += " · " + a.getString(R.string.controller_pro);
        if (used && !compatible) desc = a.getString(R.string.opt_slot_incompatible, desc);
        LinearLayout r = rowText(label, desc);
        ImageView pic = new ImageView(getContext());
        pic.setScaleType(ImageView.ScaleType.CENTER_CROP);
        if (used) thumbnail(slot, pic);
        GradientDrawable frame = new GradientDrawable();
        frame.setColor(0x33000000);
        frame.setCornerRadius(px(6));
        pic.setBackground(frame);
        pic.setClipToOutline(true);
        LinearLayout.LayoutParams plp = new LinearLayout.LayoutParams(px(112), px(63));
        plp.rightMargin = px(16);
        r.addView(pic, 0, plp);
        final int n = slot;
        TextView probe = smallButton(a.getString(R.string.opt_slot_save), true, null);
        float words = Math.max(probe.getPaint().measureText(a.getString(R.string.opt_slot_save)),
                probe.getPaint().measureText(a.getString(R.string.opt_slot_load)));
        LinearLayout.LayoutParams blp = new LinearLayout.LayoutParams(Math.max(px(112), Math.round(words) + px(24) + valueH()), gameStyle ? valueH() : px(44));
        blp.leftMargin = px(10);
        if (canSave) {
            TextView save = smallButton(a.getString(R.string.opt_slot_save), true, v -> {
                if (!used) saveTo(n);
                else new GameDialog(getContext()).title(label).message(a.getString(R.string.state_overwrite, n))
                        .button(R.string.opt_cancel, null)
                        .button(R.string.opt_slot_save, () -> saveTo(n)).show();
            });
            r.addView(save, blp);
        } else if (!atStart) {
            r.addView(new View(getContext()), blp);
        }
        TextView load = smallButton(a.getString(R.string.opt_slot_load), used && compatible, v -> {
            if (pausedGame) {
                pausedGame = false;
                a.releaseMenuPause();
            }
            Native.loadState(n);
            if (atStart) {
                loadChosen = true;
                android.widget.Toast.makeText(a, R.string.start_states_loading, android.widget.Toast.LENGTH_SHORT).show();
            }
            a.showStateResult();
            dismiss();
        });
        r.addView(load, new LinearLayout.LayoutParams(blp));
        r.setFocusable(false);
        r.setBackground(gameStyle ? new ColorDrawable(0) : slot(0x1F000000, 0));
    }

    private void saveTo(int slot) {
        final String before = String.join("|", Native.saveSlotInfo(slot));
        final long until = android.os.SystemClock.uptimeMillis() + 20000;
        a.saveState(slot);
        rows.postDelayed(new Runnable() {
            @Override
            public void run() {
                if (!isShowing()) return;
                if (!String.join("|", Native.saveSlotInfo(slot)).equals(before)) {
                    fill();
                    rows.postDelayed(() -> { if (isShowing()) fill(); }, 1500);
                }
                else if (android.os.SystemClock.uptimeMillis() < until) rows.postDelayed(this, 300);
            }
        }, 300);
    }

    private static final java.util.HashMap<String, android.graphics.Bitmap> thumbs = new java.util.HashMap<>();
    private static final java.util.concurrent.ExecutorService thumbLoader = java.util.concurrent.Executors.newSingleThreadExecutor();

    private void thumbnail(int slot, ImageView pic) {
        java.io.File f = MainActivity.stateFile(a.baseDir(), slot, "png");
        String key = f.getPath() + "@" + f.lastModified();
        synchronized (thumbs) {
            if (thumbs.containsKey(key)) {
                pic.setImageBitmap(thumbs.get(key));
                return;
            }
        }
        thumbLoader.execute(() -> {
            android.graphics.Bitmap b = null;
            if (f.exists()) {
                android.graphics.BitmapFactory.Options o = new android.graphics.BitmapFactory.Options();
                o.inSampleSize = 8;
                b = android.graphics.BitmapFactory.decodeFile(f.getPath(), o);
            }
            synchronized (thumbs) {
                thumbs.keySet().removeIf(k -> k.startsWith(f.getPath() + "@"));
                thumbs.put(key, b);
            }
            android.graphics.Bitmap shown = b;
            if (shown != null) pic.post(() -> pic.setImageBitmap(shown));
        });
    }

    private TextView smallButton(String text, boolean enabled, View.OnClickListener click) {
        TextView b = barButton(text, click);
        if (!gameStyle) sp(b, 15);
        b.setEnabled(enabled);
        b.setFocusable(enabled);
        if (!enabled) b.setAlpha(0.4f);
        return b;
    }

    private void graphics() {
        group(R.string.opt_group_picture);
        String[] profiles = {a.getString(R.string.preset_custom), a.getString(R.string.profile_ayn_thor)};
        choice(R.string.opt_profile, R.string.opt_profile_hint, profiles, Profiles.current(a.prefs), i -> {
            if (i == Profiles.CUSTOM) a.prefs.edit().putInt(Profiles.KEY, Profiles.CUSTOM).apply();
            else Profiles.apply(a, i);
        });
        pageRow(R.string.opt_page_res, R.string.opt_page_res_hint,
                a.resolutionLabel(MainActivity.RES_SCALES[indexOf(MainActivity.RES_SCALES, a.prefs.getString("res_scale", "auto"), 0)]), this::resolutionPage);
        pageRow(R.string.opt_page_quality, R.string.opt_page_quality_hint, "", this::qualityPage);
        int[] rates = frameRates();
        int rate = frameRate(rates);
        String[] rateNames = new String[rates.length];
        for (int i = 0; i < rates.length; i++)
            rateNames[i] = rates[i] == FrameRate.OFF ? a.getString(R.string.interp_off)
                    : rates[i] == FrameRate.BUILTIN ? a.getString(R.string.fps_builtin) : a.getString(R.string.fps_lossless, 30 * rates[i]);
        choice(R.string.opt_interp, R.string.opt_interp_hint, rateNames, indexOf(rates, rate), i -> {
            a.setFpsGenerated(FrameRate.builtin(rates[i]));
            if (!FrameRate.lossless(rates[i])) {
                if (a.frameGenSwitchedOn()) a.setFrameGen("fg_enabled", false);
                a.menuPace();
                return;
            }
            a.setFrameGenMultiplier(rates[i]);
            if (!a.frameGenSwitchedOn()) a.enableFrameGen(this::fill);
            a.menuPace();
        });
        indentNext = true;
        pageRow(R.string.opt_framegen, !a.hasFrameGenDll() ? R.string.fg_not_installed
                : a.frameGenDllTested() ? R.string.fg_dll_tested_hint : R.string.fg_dll_untested_hint, a.frameGenLabel(), this::frameGenPage);
        pageRow(R.string.opt_page_advanced, R.string.opt_page_advanced_hint, "", this::advancedPage);
        screens();
    }

    private void resolutionPage() {
        pageTitle(R.string.opt_page_res);
        String[] res = new String[MainActivity.RES_SCALES.length];
        String[] resDrc = new String[MainActivity.RES_SCALES.length];
        for (int i = 0; i < res.length; i++) {
            res[i] = a.resolutionLabel(MainActivity.RES_SCALES[i]);
            resDrc[i] = a.resolutionLabel(MainActivity.RES_SCALES[i], 480);
        }
        choice(R.string.opt_resolution, R.string.opt_resolution_hint, res, indexOf(MainActivity.RES_SCALES, a.prefs.getString("res_scale", "auto"), 0), a::setResolution);
        choice(R.string.opt_drc_resolution, R.string.opt_resolution_hint, resDrc, indexOf(MainActivity.RES_SCALES, a.prefs.getString("res_scale_drc", "auto"), 0), a::setDrcResolution);
        String[] dyn = new String[MainActivity.DYN_RES_MINS.length];
        int dynCur = 0;
        for (int i = 0; i < dyn.length; i++) {
            int m = MainActivity.DYN_RES_MINS[i];
            dyn[i] = m == 0 ? a.getString(R.string.opt_off) : a.getString(R.string.dyn_res_down_to, Math.round(7.2f * m) + "p");
            if (m == a.prefs.getInt("dyn_res_min", 0)) dynCur = i;
        }
        choice(R.string.opt_upscale, R.string.opt_upscale_hint, a.getResources().getStringArray(R.array.upscale_modes),
               Native.getOption("upscale"), a::setUpscale);
        choice(R.string.opt_dyn_res, R.string.opt_dyn_res_hint, dyn, dynCur, a::setDynResMin);
        choice(R.string.opt_display_res, R.string.opt_display_res_hint, a.getResources().getStringArray(R.array.display_res_modes),
               a.prefs.getInt("display_res", MainActivity.DISPLAY_RES_AUTO), a::setDisplayRes);
    }

    private void qualityPage() {
        pageTitle(R.string.opt_page_quality);
        choice(R.string.opt_ao, R.string.opt_ao_hint, a.getResources().getStringArray(R.array.ao_modes), Native.getOption("ao_mode"), a::setAo);
        toggle(R.string.opt_ao_hires, R.string.opt_ao_hires_hint, Native.getOption("ao_hires") != 0, on -> a.setBool("ao_hires", on));
        toggle(R.string.opt_distant_shadows, R.string.opt_distant_shadows_hint, Native.getOption("distant_shadows") != 0,
               on -> a.setBool("distant_shadows", on));
        {
            int[] pcts = {0, 25, 50, 75, 100, 125, 150, 200};
            String[] labels = new String[pcts.length];
            int cur = 4, saved = a.prefs.getInt("bloom_strength", 100);
            for (int i = 0; i < pcts.length; i++) {
                labels[i] = pcts[i] == 0 ? a.getString(R.string.opt_off) : pcts[i] + "%";
                if (pcts[i] == saved) cur = i;
            }
            choice(R.string.opt_bloom, R.string.opt_bloom_hint, labels, cur, i -> a.setBloom(pcts[i]));
        }
        toggle(R.string.opt_aniso, R.string.opt_aniso_hint, Native.getOption("aniso") != 0, on -> a.setBool("aniso", on));
        toggle(R.string.opt_area_blur, R.string.opt_area_blur_hint, Native.getOption("area_blur") != 0, on -> a.setBool("area_blur", on));
    }

    private void screens() {
        group(R.string.opt_page_screen);
        boolean second = a.hasSecondDisplay();
        boolean bottom = MenuRules.bottomLive(second, a.drcOnSecondDisplay(), a.gameOnSecondDisplay());
        if (second) {
            String[] where = {a.getString(R.string.drc_second_display), a.getString(R.string.drc_in_layout), a.getString(R.string.drc_game_there)};
            choice(R.string.opt_drc_display, R.string.opt_drc_display_hint, where, a.gameOnSecondDisplay() ? 2 : a.drcOnSecondDisplay() ? 0 : 1, i -> {
                if (i == 2) a.setGameOnSecondDisplay();
                else a.setDrcOnSecondDisplay(i == 0);
                fill();
            });
        }
        String[] layouts = a.getResources().getStringArray(R.array.layouts);
        if (!MainActivity.NEW_TOUCH_CONTROLS) layouts = java.util.Arrays.copyOf(layouts, MainActivity.LAYOUT_ON_DEMAND);
        int layout = a.layoutSetting();
        if (layout >= layouts.length) layout = MainActivity.LAYOUT_INSET;
        boolean layoutLive = MenuRules.layoutLive(second, a.drcOnSecondDisplay(), a.gameOnSecondDisplay());
        indentNext = second;
        choice(R.string.opt_layout, layoutLive ? R.string.opt_layout_hint : R.string.opt_layout_off_hint, layouts, layout, a::setLayout);
        if (!layoutLive) dimLast();
        if (second || a.drcShapeApplies()) {
            boolean live = a.drcShapeApplies();
            String[] shapes = a.drcExtendApplies() ? new String[] {a.getString(R.string.drc_shape_fit), a.getString(R.string.drc_shape_stretch), a.getString(R.string.drc_shape_extend)}
                    : new String[] {a.getString(R.string.drc_shape_fit), a.getString(R.string.drc_shape_stretch)};
            indentNext = second;
            choice(R.string.opt_drc_shape, live ? R.string.opt_drc_shape_hint : R.string.opt_second_screen_off_hint, shapes, a.drcShape(), i -> {
                a.setDrcShape(i);
                fill();
            });
            if (!live) dimLast();
        }
        if (second) {
            choice(R.string.opt_menu_screen, bottom ? R.string.opt_menu_screen_hint : R.string.opt_second_screen_off_hint,
                    a.getResources().getStringArray(R.array.menu_screens), a.menuBottom() ? 1 : 0, i -> {
                        a.setMenuScreen(i);
                        fill();
                    });
            if (!bottom) dimLast();
            boolean look = MenuRules.lookLive(bottom, a.menuBottom(), a.drcShape());
            indentNext = true;
            choice(R.string.opt_menu_button_look, look ? R.string.opt_menu_button_look_hint
                    : bottom && a.menuBottom() && a.drcShape() == DrcShape.EXTEND ? R.string.opt_menu_button_look_extend_hint
                    : R.string.opt_menu_button_look_off_hint,
                    a.getResources().getStringArray(R.array.menu_button_looks), MenuRules.look(bottom, a.menuBottom(), a.drcShape(), MenuArt.buttonLook(a.prefs)), a::setMenuButtonLook);
            if (!look) dimLast();
        }
        boolean extendPlace = !MenuRules.placeLive(bottom, a.menuBottom(), a.drcShape());
        indentNext = second;
        choice(R.string.opt_menu_place, extendPlace ? R.string.opt_menu_place_extend_hint : R.string.opt_menu_place_hint,
                a.getResources().getStringArray(R.array.menu_places), MenuRules.place(bottom, a.menuBottom(), a.drcShape(), a.menuPlace(a.menuBottom() && second)), a::setMenuPlace);
        if (extendPlace) dimLast();
        choice(R.string.opt_aspect, R.string.opt_aspect_hint, a.getResources().getStringArray(R.array.aspect_modes), a.prefs.getInt("tv_aspect", 0), a::setTvAspect);
        choice(R.string.opt_render_aspect, R.string.opt_render_aspect_hint, a.getResources().getStringArray(R.array.render_aspect_modes),
               a.prefs.getInt("render_aspect", 0), a::setRenderAspect);
        choice(R.string.opt_orientation, R.string.opt_orientation_hint, a.getResources().getStringArray(R.array.orientation_modes),
                a.screenOrientation(), a::setScreenOrientation);
        if (BuildConfig.REMOTE_PLAY)
            pageRow(R.string.opt_page_devices, R.string.opt_page_devices_hint, a.padHostState(), this::devicesPage);
    }

    private void advancedPage() {
        pageTitle(R.string.opt_page_advanced);
        if (GpuDrivers.supported())
            pageRow(R.string.opt_gpu_driver, R.string.opt_gpu_driver_hint, a.gpuDriverLabel(), this::gpuDriverPage);
        boolean vsync = MenuRules.vsyncLive(frameRate(frameRates()));
        toggle(R.string.opt_vsync, R.string.opt_vsync_hint, !vsync || Native.getOption("vsync") != 0, on -> a.setBool("vsync", on));
        if (!vsync) dimLast();
        choice(R.string.opt_record_thread, R.string.opt_record_thread_hint, a.getResources().getStringArray(R.array.record_thread_modes),
                a.prefs.getInt("record_thread", 0), a::setRecordThread);
        toggle(R.string.opt_cs_task_perf, R.string.opt_cs_task_perf_hint, a.prefs.getBoolean("cs_task_perf", true),
                on -> a.prefs.edit().putBoolean("cs_task_perf", on).apply());
        pageRow(R.string.opt_perf, R.string.opt_perf_hint, a.getString(a.prefs.getBoolean("perf_hud", false) ? R.string.opt_on : R.string.opt_off),
                this::perfPage);
        if (a.debuggable())
            submenu(R.string.opt_capture, R.string.opt_capture_hint, "", () -> Native.setOption("capture", 1));
        group(R.string.opt_group_delete);
        deleteRow(R.string.opt_shaders, R.string.opt_shaders_hint, R.string.delete_save_go, a::askClearShaders);
    }

    private final Runnable reloadSounds = this::reloadSoundsNow;

    private void reloadSoundsNow() {
        if (a.isDestroyed()) return;
        MenuSounds.release();
        MenuSounds.prepare(a);
    }

    private void game() {
        group(R.string.opt_group_text);
        int[] langs = a.gameLanguages();
        String[] names = new String[langs.length];
        int curLang = 0;
        for (int i = 0; i < langs.length; i++) {
            names[i] = MainActivity.LANGUAGE_NAMES[langs[i]];
            if (MainActivity.LANGUAGES[langs[i]].equals(a.gameLanguage())) curLang = i;
        }
        choice(R.string.opt_language, R.string.opt_language_hint, names, curLang, i -> a.setGameLanguage(MainActivity.LANGUAGES[langs[i]]));
        String[] sizes = new String[AppDensity.TEXT_SIZES.length];
        for (int i = 0; i < sizes.length; i++) sizes[i] = AppDensity.TEXT_SIZES[i] + "%";
        choice(R.string.opt_text_size, R.string.opt_text_size_hint, sizes, a.prefs.getInt("text_size", AppDensity.TEXT_DEFAULT), i -> {
            a.setTextSize(i);
            scaleText();
            sp(hintLine, hintSp);
        });
        if (space)
            choice(R.string.opt_menu_border, R.string.opt_menu_border_hint, a.getResources().getStringArray(R.array.menu_borders),
                    MenuArt.border(a.prefs), i -> MenuArt.setBorder(a.prefs, i));
        group(R.string.opt_group_sound);
        String[] boosts = new String[MenuRules.BOOST_MAX + 1];
        for (int i = 0; i < boosts.length; i++) boosts[i] = i == 0 ? a.getString(R.string.opt_audio_boost_off) : a.getString(R.string.opt_audio_boost_db, i);
        choice(row(R.string.opt_audio_boost, 0), boosts, MenuRules.boost(a.prefs.getInt("audio_boost_db", 0)), false, i -> {
            a.prefs.edit().putInt("audio_boost_db", i).apply();
            Native.setOption("audio_boost_db", i);
            MenuMusic.boost(i);
            rows.removeCallbacks(reloadSounds);
            rows.postDelayed(reloadSounds, 400);
        });
        toggle(R.string.opt_low_latency_audio, R.string.opt_low_latency_audio_hint, a.prefs.getBoolean("low_latency_audio", false),
                on -> a.prefs.edit().putBoolean("low_latency_audio", on).apply());
        group(R.string.opt_group_delete);
        deleteRow(R.string.opt_remove_game, R.string.opt_remove_game_hint, R.string.remove_game_go, a::askRemoveGame);
    }

    private void mods() {
        group(R.string.opt_group_mods);
        toggle(R.string.opt_skip_fade, R.string.opt_skip_fade_hint, a.prefs.getBoolean("skip_fade", true),
                on -> a.prefs.edit().putBoolean("skip_fade", on).apply());
        boolean slow = a.prefs.getBoolean("slow_walk", false);
        toggle(R.string.opt_slow_walk, R.string.opt_slow_walk_hint, slow, on -> {
            a.prefs.edit().putBoolean("slow_walk", on).apply();
            fill();
        });
        if (slow) {
            indentNext = true;
            ownButtonRow(InputMapper.OWN_SLOW);
            String[] shares = new String[MainActivity.SLOW_WALK_SHARES.length];
            for (int k = 0; k < shares.length; k++) shares[k] = MainActivity.SLOW_WALK_SHARES[k] + "%";
            int cur = java.util.Arrays.binarySearch(MainActivity.SLOW_WALK_SHARES, a.prefs.getInt("slow_walk_share", 30));
            indentNext = true;
            choice(R.string.opt_slow_walk_share, R.string.opt_slow_walk_share_hint, shares, Math.max(cur, 0),
                    k -> a.prefs.edit().putInt("slow_walk_share", MainActivity.SLOW_WALK_SHARES[k]).apply());
        }
        group(R.string.opt_group_third_party);
        int packsOn = ModPacks.countOn(a.baseDir(), a.prefs);
        pageRow(R.string.opt_packs, R.string.opt_packs_hint, packsOn > 0 ? a.getString(R.string.packs_on_count, packsOn) : "",
                this::packsPage);
    }

    private void packsPage() {
        onPacksPage = true;
        pageTitle(R.string.opt_packs);
        note(a.getString(R.string.packs_about));
        submenu(R.string.packs_import, R.string.packs_import_hint, "", () -> a.pickPacks(this::fill));
        java.io.File base = a.baseDir();
        java.util.List<String> folders = ModPacks.list(base);
        if (folders.isEmpty()) note(a.getString(R.string.packs_none));
        java.util.Map<String, String> names = new java.util.HashMap<>();
        for (String f : folders) {
            ModPacks.Info info = ModPacks.describe(base, a.gameDir(), a.prefs, f);
            boolean on = ModPacks.isOn(a.prefs, f);
            names.put(f, info.name);
            toggle(rowText(info.name, info.summary(a)), on, v -> packsEdit(() -> ModPacks.setOn(base, a.prefs, f, v), false));
            if (on)
                for (String[] c : info.categories) {
                    String[] presets = java.util.Arrays.copyOfRange(c, 2, c.length);
                    int cur = java.util.Arrays.asList(presets).indexOf(c[1]);
                    indentNext = true;
                    choice(rowText(c[0].isEmpty() ? a.getString(R.string.packs_preset) : c[0], null), presets, cur, k -> packsEdit(() -> {
                        ModPacks.select(a.prefs, f, c[0], presets[k]);
                        ModPacks.writeEnabled(base, a.prefs);
                    }, false));
                }
            indentNext = true;
            pageRow(R.string.packs_details, 0, "", () -> packDetailPage(f));
        }
        java.util.List<String> order = ModPacks.order(base, a.prefs);
        if (order.size() >= 2) packOrder(order, names);
        else orderHeld = null;
        if (a.packsChanged) {
            note(a.getString(R.string.packs_restart_note));
            note(a.getString(R.string.packs_title_hint));
            addAction(rows, R.string.packs_restart, a::restartForPacks);
        }
    }

    private void packsEdit(Runnable change, boolean refill) {
        java.io.File f = new java.io.File(ModPacks.dir(a.baseDir()), "enabled.txt");
        String before = readText(f);
        change.run();
        if (!before.equals(readText(f))) a.markPacksChanged();
        if (refill) fill();
    }

    private static String readText(java.io.File f) {
        try {
            return new String(java.nio.file.Files.readAllBytes(f.toPath()), java.nio.charset.StandardCharsets.UTF_8);
        } catch (java.io.IOException | RuntimeException e) {
            return "";
        }
    }

    private String orderHeld;

    private void packOrder(java.util.List<String> order, java.util.Map<String, String> names) {
        heading(a.getString(R.string.packs_order), false);
        note(a.getString(R.string.packs_order_note));
        if (!order.contains(orderHeld)) orderHeld = null;
        java.io.File base = a.baseDir();
        java.util.List<java.util.Set<String>> files = new java.util.ArrayList<>();
        for (String f : order) files.add(ModPacks.contentFiles(base, f));
        java.util.List<LinearLayout> list = new java.util.ArrayList<>();
        for (int i = 0; i < order.size(); i++) {
            String f = order.get(i);
            String name = names.containsKey(f) ? names.get(f) : f;
            StringBuilder over = new StringBuilder();
            for (int j = 0; j < i; j++) {
                int n = 0;
                for (String x : files.get(i)) if (files.get(j).contains(x)) n++;
                if (n == 0) continue;
                String other = names.containsKey(order.get(j)) ? names.get(order.get(j)) : order.get(j);
                over.append(over.length() > 0 ? ", " : "").append(a.getResources().getQuantityString(R.plurals.packs_order_files, n, other, n));
            }
            boolean held = f.equals(orderHeld);
            String hint = held ? a.getString(R.string.packs_order_moving)
                    : over.length() > 0 ? a.getString(R.string.packs_order_over, over.toString()) : null;
            LinearLayout r = rowText((i + 1) + ".  " + name, hint);
            if (held) r.setBackground(states(slot(GLOW, YELLOW), slot(GLOW, YELLOW)));
            ImageView grip = new ImageView(getContext());
            grip.setImageResource(R.drawable.opt_grip);
            grip.setPadding(0, px(8), 0, px(8));
            r.addView(grip, new LinearLayout.LayoutParams(px(64), px(52)));
            list.add(r);
        }
        for (int i = 0; i < list.size(); i++) {
            final int idx = i;
            LinearLayout r = list.get(i);
            String f = order.get(i);
            r.setOnClickListener(v -> {
                if (v.isInTouchMode()) return;
                orderHeld = f.equals(orderHeld) ? null : f;
                int at = rows.indexOfChild(v);
                fill();
                if (at >= 0 && at < rows.getChildCount()) rows.getChildAt(at).requestFocus();
            });
            r.setOnKeyListener((v, code, e) -> {
                if (!f.equals(orderHeld) || (code != KeyEvent.KEYCODE_DPAD_UP && code != KeyEvent.KEYCODE_DPAD_DOWN)) return false;
                if (e.getAction() != KeyEvent.ACTION_DOWN) return true;
                int to = idx + (code == KeyEvent.KEYCODE_DPAD_UP ? -1 : 1);
                if (to < 0 || to >= order.size()) return true;
                int at = rows.indexOfChild(v) + to - idx;
                moveInOrder(order, idx, to);
                if (at >= 0 && at < rows.getChildCount()) rows.getChildAt(at).requestFocus();
                return true;
            });
            r.getChildAt(r.getChildCount() - 1).setOnTouchListener(new View.OnTouchListener() {
                private float y0;
                private int to = idx;

                @Override
                public boolean onTouch(View v, android.view.MotionEvent e) {
                    switch (e.getActionMasked()) {
                        case android.view.MotionEvent.ACTION_DOWN:
                            v.getParent().requestDisallowInterceptTouchEvent(true);
                            y0 = e.getRawY();
                            to = idx;
                            r.setElevation(px(8));
                            r.animate().scaleX(1.03f).scaleY(1.03f).setDuration(80).start();
                            return true;
                        case android.view.MotionEvent.ACTION_MOVE: {
                            float dy = e.getRawY() - y0;
                            r.setTranslationY(dy);
                            float mid = r.getTop() + dy + r.getHeight() / 2f;
                            int t = idx;
                            for (int j = 0; j < list.size(); j++) {
                                View o = list.get(j);
                                float c = o.getTop() + o.getHeight() / 2f;
                                if (j < idx && mid < c) t = Math.min(t, j);
                                if (j > idx && mid > c) t = Math.max(t, j);
                            }
                            to = t;
                            int step = r.getHeight() + ((LinearLayout.LayoutParams) r.getLayoutParams()).bottomMargin;
                            for (int j = 0; j < list.size(); j++) {
                                if (j == idx) continue;
                                float ty = j > idx && j <= to ? -step : j < idx && j >= to ? step : 0;
                                if (list.get(j).getTranslationY() != ty) list.get(j).animate().translationY(ty).setDuration(120).start();
                            }
                            return true;
                        }
                        case android.view.MotionEvent.ACTION_UP:
                            if (to != idx) moveInOrder(order, idx, to);
                            else back();
                            return true;
                        case android.view.MotionEvent.ACTION_CANCEL:
                            back();
                            return true;
                        default:
                            return true;
                    }
                }

                private void back() {
                    for (View o : list) o.animate().translationY(0).setDuration(120).start();
                    r.animate().scaleX(1f).scaleY(1f).setDuration(80).withEndAction(() -> r.setElevation(0)).start();
                }
            });
        }
    }

    private void moveInOrder(java.util.List<String> order, int from, int to) {
        java.util.List<String> o = new java.util.ArrayList<>(order);
        o.add(to, o.remove(from));
        packsEdit(() -> {
            ModPacks.setOrder(a.prefs, o);
            ModPacks.writeEnabled(a.baseDir(), a.prefs);
        }, true);
    }

    private void packDetailPage(String folder) {
        java.io.File base = a.baseDir();
        ModPacks.Info info = ModPacks.describe(base, a.gameDir(), a.prefs, folder);
        pageTitle(info.name);
        if (!info.description.isEmpty()) note(info.description);
        StringBuilder b = new StringBuilder(info.summary(a));
        if (info.hasPatches) b.append("\n").append(a.getString(R.string.packs_groups, info.groups, info.groupsOther));
        if (info.versions != null) b.append("\n").append(a.getString(R.string.packs_versions, info.versions));
        if (info.contentAdded > 0) {
            b.append("\n").append(a.getResources().getQuantityString(R.plurals.packs_added, info.contentAdded, info.contentAdded));
            for (String f : info.added) b.append("\n   ").append(f);
        }
        for (String u : info.unsupported) b.append("\n").append(a.getString(R.string.packs_unsupported, u));
        for (String n : info.notes) b.append("\n").append(n);
        b.append("\n").append(a.getString(R.string.packs_folder, folder));
        note(b.toString());
        group(R.string.opt_group_delete);
        deleteRow(R.string.packs_delete, 0, R.string.delete_save_go, () -> new GameDialog(getContext()).title(info.name).message(R.string.packs_delete_confirm)
                .button(R.string.opt_cancel, null)
                .button(R.string.packs_delete, () -> {
                    packsEdit(() -> ModPacks.delete(base, a.prefs, folder), false);
                    popPage();
                }).destructive().show());
    }

    private void controls() {
        group(R.string.opt_group_controller);
        pageRow(R.string.opt_page_controller, R.string.opt_page_controller_hint, "", this::controllerPage);
        if (a.sourceChoice(true)) pageRow(R.string.opt_motion, R.string.opt_motion_hint, sourceValue("motion", "motion_from"), this::motionPage);
        else toggle(sourceRow(R.string.opt_motion, R.string.opt_motion_hint, R.string.opt_motion_hint_missing, true),
                a.prefs.getBoolean("motion", true), a::setMotion);
        if (a.sourceChoice(false)) pageRow(R.string.opt_rumble, R.string.opt_rumble_hint, sourceValue("rumble", "rumble_on"), this::rumblePage);
        else {
            LinearLayout r = sourceRow(R.string.opt_rumble, R.string.opt_rumble_hint, R.string.opt_rumble_hint_missing, false);
            rumbleButton(r);
            toggle(r, a.prefs.getBoolean("rumble", true), a::setRumble);
        }
        group(R.string.opt_group_touch);
        choice(R.string.opt_onscreen, R.string.opt_onscreen_hint, a.getResources().getStringArray(R.array.onscreen_modes),
                OnscreenControls.mode(a.prefs, a.tv), a::setOnscreenMode);
        if (MainActivity.NEW_TOUCH_CONTROLS) {
            String[] styles = {a.getString(R.string.controls_classic), a.getString(R.string.controls_flexible)};
            choice(R.string.opt_controls_style, R.string.opt_controls_style_hint, styles, a.prefs.getInt("controls_style", 0), i -> {
                a.prefs.edit().putInt("controls_style", i).apply();
                a.applyControlsAppearance();
            });
            if (!touchLive()) dimLast();
        }
        pageRow(R.string.opt_page_touch, R.string.opt_page_touch_hint, "", this::touchPage);
    }

    private LinearLayout sourceRow(int label, int hint, int missing, boolean motion) {
        InputDevice d = ControllerInfo.firstNotPassedOn(motion);
        return rowText(a.getString(label), d == null ? a.getString(hint) : a.getString(missing, d.getName()));
    }

    private String[] sources(boolean both) {
        String[] l = {a.getString(R.string.opt_src_auto), a.getString(R.string.opt_src_device), a.getString(R.string.opt_src_controller),
                a.getString(R.string.opt_src_both)};
        return both ? l : java.util.Arrays.copyOf(l, 3);
    }

    private String sourceValue(String on, String from) {
        if (!a.prefs.getBoolean(on, true)) return a.getString(R.string.opt_off);
        String[] l = sources(true);
        return l[Math.max(0, Math.min(l.length - 1, a.prefs.getInt(from, MainActivity.SRC_AUTO)))];
    }

    private void motionPage() {
        pageTitle(R.string.opt_motion);
        boolean on = a.prefs.getBoolean("motion", true);
        toggle(R.string.opt_motion, R.string.opt_motion_hint, on, a::setMotion);
        if (on) choice(R.string.cd_motion_from, R.string.opt_motion_from_hint, sources(false),
                a.prefs.getInt("motion_from", MainActivity.SRC_AUTO), a::setMotionFrom);
    }

    private void rumblePage() {
        pageTitle(R.string.opt_rumble);
        boolean on = a.prefs.getBoolean("rumble", true);
        LinearLayout r = row(R.string.opt_rumble, R.string.opt_rumble_hint);
        rumbleButton(r);
        toggle(r, on, a::setRumble);
        if (on) choice(R.string.cd_rumble_on, R.string.opt_rumble_on_hint, sources(true),
                a.prefs.getInt("rumble_on", MainActivity.SRC_AUTO), a::setRumbleOn);
    }

    private boolean touchLive() { return OnscreenControls.mode(a.prefs, a.tv) != OnscreenControls.NEVER; }

    private void touchPage() {
        pageTitle(R.string.opt_page_touch);
        boolean live = touchLive();
        if (MainActivity.NEW_TOUCH_CONTROLS) {
            submenu(R.string.opt_controls_edit, R.string.opt_controls_edit_hint, "", () -> {
                a.editControls();
                dismiss();
            });
            if (!live) dimLast();
        }
        String[] sizes = new String[MainActivity.CONTROL_SIZES.length];
        int cur = 2;
        for (int i = 0; i < sizes.length; i++) {
            sizes[i] = Math.round(MainActivity.CONTROL_SIZES[i] * 100) + "%";
            if (Math.abs(MainActivity.CONTROL_SIZES[i] - a.prefs.getFloat("controls_scale", 1f)) < 0.01f) cur = i;
        }
        choice(R.string.opt_onscreen_size, R.string.opt_onscreen_size_hint, sizes, cur, i -> {
            a.prefs.edit().putFloat("controls_scale", MainActivity.CONTROL_SIZES[i]).apply();
            a.applyControlsAppearance();
        });
        if (!live) dimLast();
        if (MainActivity.NEW_TOUCH_CONTROLS) {
            toggle(R.string.opt_stick_follows, R.string.opt_stick_follows_hint, a.prefs.getBoolean("stick_follows", true), on -> {
                a.prefs.edit().putBoolean("stick_follows", on).apply();
                a.applyControlsAppearance();
            });
            if (!live) dimLast();
            if (a.prefs.getInt("controls_style", 0) == 1) {
                toggle(R.string.opt_show_sticks, R.string.opt_show_sticks_hint, a.prefs.getBoolean("controls_show_sticks", true), on -> {
                    a.prefs.edit().putBoolean("controls_show_sticks", on).apply();
                    a.applyControlsAppearance();
                });
                if (!live) dimLast();
            }
            if (a.prefs.getInt("controls_style", 0) == 0) {
                String[] faces = {a.getString(R.string.blind_face_diamond), a.getString(R.string.blind_face_swipe)};
                choice(R.string.opt_classic_face, R.string.opt_blind_face_hint, faces, a.prefs.getInt("controls_classic_face", 0), i -> {
                    a.prefs.edit().putInt("controls_classic_face", i).apply();
                    a.applyControlsAppearance();
                });
                if (!live) dimLast();
            }
        }
        if (MainActivity.NEW_TOUCH_CONTROLS) pageRow(R.string.opt_page_blind, R.string.opt_controls_blind_hint, "", this::blindPage);
    }

    private void blindPage() {
        pageTitle(R.string.opt_page_blind);
        toggle(R.string.opt_controls_blind, R.string.opt_controls_blind_hint, a.prefs.getBoolean("controls_blind", true), on -> {
            a.prefs.edit().putBoolean("controls_blind", on).apply();
            a.applyControlsAppearance();
        });
        if (a.prefs.getBoolean("controls_blind", true)) {
            indentNext = true;
            submenu(R.string.opt_controls_edit_blind, R.string.opt_controls_edit_blind_hint, "", () -> {
                a.editBlindControls();
                dismiss();
            });
            String[] faces = {a.getString(R.string.blind_face_diamond), a.getString(R.string.blind_face_swipe)};
            indentNext = true;
            choice(R.string.opt_blind_face, R.string.opt_blind_face_hint, faces, a.prefs.getInt("controls_blind_face", 1), i -> {
                a.prefs.edit().putInt("controls_blind_face", i).apply();
                a.applyControlsAppearance();
            });
        }
        int[] pct = {0, 25, 50, 75};
        String[] names = new String[pct.length];
        int sel = 0, now = a.prefs.getInt("controls_tv_backdrop", 50);
        for (int i = 0; i < pct.length; i++) {
            names[i] = pct[i] == 0 ? a.getString(R.string.opt_off) : pct[i] + "%";
            if (pct[i] == now) sel = i;
        }
        choice(R.string.opt_controls_tv_backdrop, R.string.opt_controls_tv_backdrop_hint, names, sel, i -> {
            a.prefs.edit().putInt("controls_tv_backdrop", pct[i]).apply();
            a.applyControlsAppearance();
        });
    }

    private void controllerPage() {
        pageTitle(R.string.opt_page_controller);
        submenu(R.string.cs_title, R.string.cs_menu_hint, "", () -> {
            if (!a.startControllerSetup(this::fill))
                new GameDialog(getContext()).title(R.string.cs_title).message(R.string.cs_no_controller).button(R.string.opt_ok, null).show();
        });
        pageRow(R.string.opt_buttons, R.string.opt_buttons_hint,
                a.getString(a.inputMapper().isDefaultMap() ? R.string.opt_buttons_default : R.string.opt_buttons_custom),
                this::buttonsPage);
        if (!ControllerInfo.connected(null).isEmpty())
            pageRow(R.string.cd_title, R.string.cd_hint, "", detailsPage);
    }

    private final Runnable detailsPage = this::controllerDetailsPage;

    private void controllerDetailsPage() {
        pageTitle(R.string.cd_title);
        InputDevice inUse = a.controllerInUse();
        java.util.List<InputDevice> pads = ControllerInfo.connected(inUse);
        for (InputDevice d : pads) {
            if (pads.size() > 1) heading(d.getName(), true);
            for (ControllerInfo.Section s : ControllerInfo.describe(a, d, inUse != null && d.getId() == inUse.getId())) {
                heading(s.title, false);
                for (String[] r : s.rows) {
                    if (r[0] == null) note(r[1]);
                    else rowText(r[0], r[1]);
                }
            }
        }
    }

    private static final Object HEADING = new Object();

    private void group(int label) {
        heading(a.getString(label), false);
    }

    private void heading(String text, boolean big) { band(text, big).setTag(HEADING); }

    private MenuText band(String text, boolean big) {
        MenuText t = new MenuText(getContext());
        t.setText(text);
        if (space) t.font(GameFont.get(GameFont.POP_O), MenuArt.FILL, MenuArt.INK, GameFont.SHADOW);
        t.setTextColor(Color.WHITE);
        t.setShadowLayer(px(3), 0, px(1), MenuArt.INK);
        sp(t, big ? HEAD_SIZE_BIG : HEAD_SIZE);
        t.setTypeface(Typeface.create("sans-serif-black", Typeface.NORMAL));
        t.setGravity(Gravity.CENTER);
        t.setPadding(px(40), px(8), px(40), px(10));
        t.setBackground(new GameUi.GameBand(getContext(), GameIcons.HEADER));
        LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(-1, -2);
        lp.topMargin = rows.getChildCount() == 0 ? 0 : px(SECTION_GAP);
        lp.bottomMargin = px(ROW_GAP);
        rows.addView(t, lp);
        return t;
    }

    private final android.hardware.input.InputManager.InputDeviceListener devices = new android.hardware.input.InputManager.InputDeviceListener() {
        @Override public void onInputDeviceAdded(int id) { changed(); }
        @Override public void onInputDeviceRemoved(int id) { changed(); }
        @Override public void onInputDeviceChanged(int id) { changed(); }

        private void changed() {
            if (page == detailsPage && ControllerInfo.connected(null).isEmpty()) onBackPressed();
            else if (page != null || tab == 2) fill();
        }
    };

    private void ownButtonRow(int own) {
        InputMapper m = a.inputMapper();
        LinearLayout r = rowText(a.getString(R.string.opt_jump_button), a.getString(R.string.opt_jump_button_hint));
        buttonValue(r, m.map[own]);
        r.setOnClickListener(x -> pickButton(own, buttonNames()[own]));
    }

    private String[] buttonNames() {
        String[] wiiu = a.getResources().getStringArray(R.array.wiiu_buttons);
        String[] n = java.util.Arrays.copyOf(wiiu, InputMapper.WIIU.length);
        n[InputMapper.OWN_SLOW] = a.getString(R.string.opt_slow_walk);
        return n;
    }

    private void buttonValue(LinearLayout r, int code) {
        if (gameStyle) {
            GameUi.OutlinedText b = valueButton(InputMapper.shortName(code), false, true);
            values.put(b, new String[] {InputMapper.shortName(code)});
            r.addView(b, new LinearLayout.LayoutParams(-2, valueH()));
            return;
        }
        TextView v = new TextView(getContext());
        v.setText(InputMapper.buttonName(code) + "  ›");
        v.setTextColor(INK);
        sp(v, 16);
        v.setTypeface(Typeface.create("sans-serif-medium", Typeface.BOLD));
        r.addView(v, new LinearLayout.LayoutParams(-2, -2));
    }

    private void pickButton(int i, String name) {
        InputMapper m = a.inputMapper();
        new GameDialog(getContext()).title(name)
                .message(a.getString(R.string.opt_buttons_press, name, InputMapper.buttonName(m.map[i])))
                .button(R.string.opt_cancel, null)
                .captureButton(code -> {
                    java.util.List<Integer> clash = InputMapper.own(i) ? m.clashes(code) : java.util.Collections.emptyList();
                    if (clash.isEmpty()) {
                        if (InputMapper.own(i)) a.assignOwnButton(i, code, false);
                        else a.assignButton(i, code);
                        fill();
                        return;
                    }
                    askClash(i, name, code, clash);
                })
                .show();
    }

    private void askClash(int i, String name, int code, java.util.List<Integer> clash) {
        InputMapper m = a.inputMapper();
        String[] names = buttonNames();
        StringBuilder w = new StringBuilder();
        for (int j : clash) w.append(w.length() == 0 ? "" : ", ").append(names[j]);
        int target = m.moveTarget(i, code);
        String msg = a.getString(R.string.opt_jump_clash, InputMapper.buttonName(code), w, name);
        msg += "\n\n" + (target != 0 ? a.getString(R.string.opt_jump_clash_move, w, InputMapper.buttonName(target))
                : a.getString(R.string.opt_jump_clash_nofree, w));
        GameDialog d = new GameDialog(getContext()).title(name).message(msg);
        if (target != 0) d.button(R.string.opt_jump_move, () -> { a.assignOwnButton(i, code, false); fill(); });
        d.button(R.string.opt_cancel, null).show();
    }

    private void buttonsPage() {
        pageTitle(R.string.opt_buttons);
        String pad = a.padName();
        note((pad != null ? a.getString(R.string.cs_buttons_for, pad) + "\n\n" : "") + a.getString(R.string.opt_buttons_note));
        InputMapper m = a.inputMapper();
        String[] names = buttonNames();
        for (int i = 0; i < InputMapper.WIIU.length; i++) {
            final int n = i;
            LinearLayout r = rowText(names[i], null);
            buttonValue(r, m.map[i]);
            r.setOnClickListener(x -> pickButton(n, names[n]));
        }
        submenu(R.string.opt_buttons_reset, 0, "", () -> { a.resetButtons(); fill(); });
    }

    private static int indexOf(int[] arr, int v) {
        for (int i = 0; i < arr.length; i++) if (arr[i] == v) return i;
        return 0;
    }

    private static int indexOf(String[] arr, String v, int fallback) {
        for (int i = 0; i < arr.length; i++)
            if (arr[i].equals(v)) return i;
        return fallback;
    }

    interface IntSetter { void set(int v); }
    interface BoolSetter { void set(boolean v); }

    private boolean indentNext;

    private LinearLayout row(int label, int hint) {
        return rowText(a.getString(label), hint != 0 ? a.getString(hint) : null);
    }

    static final float ROW_TITLE = 22, ROW_HINT = 17, HEAD_SIZE = 24, HEAD_SIZE_BIG = 26, ROW_GAP = 8, SECTION_GAP = 16, INDENT = 28;

    private LinearLayout rowText(String label, String hint) {
        LinearLayout r = new LinearLayout(getContext());
        r.setGravity(Gravity.CENTER_VERTICAL);
        r.setPadding(px(16), px(10), px(16), px(10));
        r.setMinimumHeight(px(58));
        r.setFocusable(true);
        r.setDefaultFocusHighlightEnabled(false);
        if (gameStyle) r.setBackground(states(new ColorDrawable(0), new GameUi.CursorCorners()));
        else r.setBackground(states(slot(0x1F000000, 0), slot(GLOW, YELLOW)));
        LinearLayout text = new LinearLayout(getContext());
        text.setOrientation(LinearLayout.VERTICAL);
        TextView t = menuText(true);
        t.setText(label);
        t.setTextColor(ink(gameStyle ? GameUi.OPTION_TEXT : INK));
        sp(t, ROW_TITLE);
        t.setTypeface(Typeface.create("sans-serif-medium", Typeface.NORMAL));
        text.addView(t, new LinearLayout.LayoutParams(-2, -2));
        if (hint != null) {
            TextView h = menuText(false);
            h.setText(hint);
            h.setTextColor(faint(gameStyle ? GameUi.OPTION_HINT : HINT));
            sp(h, ROW_HINT);
            text.addView(h, new LinearLayout.LayoutParams(-2, -2));
        }
        if (gameStyle) {
            text.setPadding(px(TEXT_INSET), 0, 0, 0);
            strip(text);
        }
        LinearLayout.LayoutParams tlp = new LinearLayout.LayoutParams(0, -2, 1);
        tlp.rightMargin = px(12);
        r.addView(text, tlp);
        LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(-1, -2);
        lp.bottomMargin = px(ROW_GAP);
        if (indentNext) lp.leftMargin = px(INDENT);
        indentNext = false;
        rows.addView(r, lp);
        return r;
    }

    private void toggle(int label, int hint, boolean on, BoolSetter set) {
        toggle(row(label, hint), on, set);
    }

    private void toggle(LinearLayout r, boolean on, BoolSetter set) {
        TextView pill = GameUi.pill(getContext(), on, gameStyle);
        if (gameStyle) {
            GameUi.sizeValue((GameUi.OutlinedText) pill, valueH());
            values.put((GameUi.OutlinedText) pill, new String[] {a.getString(R.string.opt_on), a.getString(R.string.opt_off)});
        } else sp(pill, 16);
        r.addView(pill, new LinearLayout.LayoutParams(px(gameStyle ? 112 : 92), gameStyle ? valueH() : px(38)));
        r.setOnClickListener(v -> { sound(MenuSounds.DECIDE); set.set(!on); fill(); });
    }

    private void choice(int label, int hint, String[] values, int cur, IntSetter set) {
        choice(row(label, hint), values, cur, true, set);
    }

    private void choice(LinearLayout r, String[] values, int cur, IntSetter set) {
        choice(r, values, cur, true, set);
    }

    private void choice(LinearLayout r, String[] values, int cur, boolean wrap, IntSetter set) {
        int idx = Math.max(0, Math.min(values.length - 1, cur));
        Runnable dec = () -> {
            int to = MenuRules.step(idx, values.length, -1, wrap);
            if (!wrap && to == idx) return;
            sound(MenuSounds.DECIDE); set.set(to); fill();
        };
        Runnable inc = () -> {
            int to = MenuRules.step(idx, values.length, 1, wrap);
            if (!wrap && to == idx) return;
            sound(MenuSounds.DECIDE); set.set(to); fill();
        };
        if (gameStyle) {
            int h = valueH();
            GameUi.OutlinedText value = valueButton(values[idx], true, true);
            this.values.put(value, values);
            float[] at = {-1};
            r.setOnTouchListener((v, e) -> { at[0] = e.getX() - value.getLeft(); return false; });
            r.addView(value, new LinearLayout.LayoutParams(-2, h));
            r.setOnClickListener(v -> {
                boolean back = at[0] >= 0 && at[0] < value.getWidth() / 2f;
                at[0] = -1;
                (back ? dec : inc).run();
            });
        } else {
            TextView prev = arrow("◀"), next = arrow("▶");
            TextView value = new TextView(getContext());
            value.setText(values[idx]);
            value.setTextColor(INK);
            sp(value, 16);
            value.setTypeface(Typeface.create("sans-serif-medium", Typeface.BOLD));
            value.setGravity(Gravity.CENTER);
            value.setMinWidth(px(150));
            r.addView(prev, new LinearLayout.LayoutParams(px(40), px(40)));
            r.addView(value, new LinearLayout.LayoutParams(-2, -2));
            r.addView(next, new LinearLayout.LayoutParams(px(40), px(40)));
            prev.setOnClickListener(v -> dec.run());
            next.setOnClickListener(v -> inc.run());
            r.setOnClickListener(v -> inc.run());
        }
        r.setOnKeyListener((v, code, e) -> {
            if (e.getAction() != KeyEvent.ACTION_DOWN) return false;
            int act = MenuRules.padKey(MenuRules.ROW_VALUE, padDx(code));
            if (act == MenuRules.PAD_DEC) dec.run();
            else if (act == MenuRules.PAD_INC) inc.run();
            return act != MenuRules.PAD_NONE;
        });
    }

    private int valueH() { return px(48); }

    private int iconW() { return Math.round(valueH() * 1.3f); }

    private void sizeValues() {
        if (!gameStyle) return;
        int h = valueH();
        float need = px(150);
        for (java.util.Map.Entry<GameUi.OutlinedText, String[]> e : values.entrySet())
            for (String s : e.getValue())
                need = Math.max(need, e.getKey().getCompoundPaddingLeft() + e.getKey().getCompoundPaddingRight() + e.getKey().textWidth(s, h));
        int w = Math.min(Math.round(need), px(300));
        for (java.util.Map.Entry<GameUi.OutlinedText, String[]> e : values.entrySet()) {
            GameUi.OutlinedText b = e.getKey();
            if (e.getValue().length == 0) continue;
            b.getLayoutParams().width = w;
            b.setEllipsize(android.text.TextUtils.TruncateAt.END);
            float avail = w - b.getCompoundPaddingLeft() - b.getCompoundPaddingRight(), text = b.getPaint().measureText(String.valueOf(b.getText()));
            if (text > avail) b.setTextSize(TypedValue.COMPLEX_UNIT_PX, b.getTextSize() * Math.max(0.75f, avail / text));
        }
    }

    private GameUi.OutlinedText valueButton(String text, boolean left, boolean right) {
        int h = valueH();
        GameUi.OutlinedText v = new GameUi.OutlinedText(getContext());
        v.setText(text);
        GameUi.gameValue(v);
        GameUi.sizeValue(v, h);
        v.setDuplicateParentStateEnabled(true);
        Drawable[] d = new Drawable[2];
        for (int i = 0; i < 2; i++) {
            if (i == 0 ? !left : !right) continue;
            d[i] = GameUi.optionArrow(i == 0);
            int ah = Math.round(h * 0.5f);
            d[i].setBounds(0, 0, ah, ah);
        }
        v.setCompoundDrawables(d[0], null, d[1], null);
        v.setCompoundDrawablePadding(text.isEmpty() ? 0 : Math.round(h * 0.06f));
        int side = Math.round(h * 0.35f), pad = Math.round(h * 0.45f);
        Drawable icon = d[0] != null ? d[0] : d[1];
        if (text.isEmpty() && icon != null) side = pad = (iconW() - icon.getBounds().width()) / 2;
        v.setPadding(left ? side : pad, 0, right ? side : pad, 0);
        if (text.isEmpty()) v.setMinWidth(iconW());
        return v;
    }

    private void submenu(int label, int hint, String value, Runnable open) {
        submenu(row(label, hint), value, open);
    }

    private void submenu(String label, String hint, String value, Runnable open) {
        submenu(rowText(label, hint), value, open);
    }

    private final java.util.Set<View> subRows = java.util.Collections.newSetFromMap(new java.util.WeakHashMap<>());

    private void submenu(LinearLayout r, String value, Runnable open) {
        TextView v = new TextView(getContext());
        v.setText(value.isEmpty() ? "›" : value + "  ›");
        v.setTextColor(INK);
        sp(v, 16);
        v.setTypeface(Typeface.create("sans-serif-medium", Typeface.BOLD));
        subRows.add(r);
        if (gameStyle) {
            GameUi.OutlinedText b = valueButton("", false, true);
            values.put(b, new String[0]);
            r.addView(b, new LinearLayout.LayoutParams(iconW(), valueH()));
            r.setOnClickListener(x -> {
                sound(MenuSounds.DECIDE);
                b.animate().translationX(px(10)).setDuration(70).withEndAction(() ->
                        b.animate().translationX(0).setDuration(90).withEndAction(open).start()).start();
            });
            return;
        }
        r.addView(v, new LinearLayout.LayoutParams(-2, -2));
        r.setOnClickListener(x -> { sound(MenuSounds.DECIDE); open.run(); });
    }

    private TextView arrow(String s) {
        TextView t = new TextView(getContext());
        t.setText(s);
        t.setTextColor(0xFFD9B400);
        sp(t, 20);
        t.setGravity(Gravity.CENTER);
        return t;
    }

    private void addAction(LinearLayout col, int label, Runnable run) {
        TextView b = barButton(a.getString(label), v -> run.run());
        LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(-1, gameStyle ? valueH() : px(54));
        lp.bottomMargin = px(12);
        col.addView(b, lp);
    }

    private TextView barButton(String text, View.OnClickListener click) {
        TextView b = GameUi.barButton(getContext(), text, click, gameStyle, gameStyle);
        if (gameStyle) GameUi.sizeValue((GameUi.OutlinedText) b, valueH());
        else {
            sp(b, 18);
            b.setPadding(px(16), 0, px(16), 0);
        }
        return b;
    }

    private Drawable slot(int fill, int stroke) { return GameUi.slot(getContext(), fill, stroke); }

    private static StateListDrawable states(Drawable normal, Drawable lit) { return GameUi.states(normal, lit); }
}
