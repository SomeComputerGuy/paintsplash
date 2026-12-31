package io.github.somecomputerguy.paintsplash;

import android.app.Dialog;
import android.content.Context;
import android.graphics.Canvas;
import android.graphics.Color;
import android.graphics.Paint;
import android.graphics.RectF;
import android.graphics.Typeface;
import android.graphics.drawable.ColorDrawable;
import android.graphics.drawable.Drawable;
import android.graphics.drawable.GradientDrawable;
import android.graphics.drawable.StateListDrawable;
import android.os.Bundle;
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
    static final boolean UNUSED_CARDS = false;
    private static final Random SIDES = new Random();

    private static final int SLATE = GameUi.SLATE, INK = GameUi.INK;
    private static final int YELLOW = GameUi.YELLOW, GLOW = GameUi.GLOW;

    private final MainActivity a;
    private final float dp;
    private final float s, tsBase;
    private float ts;
    private android.widget.HorizontalScrollView tabScroll;
    private int tab;
    private LinearLayout rows;
    private ScrollView scroll;
    private static final int TABS = 6, CONTROLS = 3;
    private static final GameUi.Palette[] TAB_COLORS = {GameUi.AMBER, GameUi.BLUE, GameUi.CORAL};
    private final TextView[] tabs = new TextView[TABS];
    private static final int[] TAB_NAMES = {R.string.opt_saves, R.string.opt_graphics, R.string.opt_group_sound, R.string.opt_controls, R.string.opt_game, R.string.opt_mods};

    private String languageAtOpen;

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
        GameUi.corners(t);
        t.setPadding(0, 0, 0, 0);
        return t;
    }

    private static final float CHOSEN_TEXT = 1.12f, CHOSEN_PLATE = 1.08f, CHOSEN_HEIGHT = 1.2f;

    private void sizeGameTabs() {
        float avail = pageArea.width() - px(16) - (TABS - 1) * tabH * 0.12f
                - (musicRoom != null ? musicRoom.getLayoutParams().width : 0)
                - (infoRoom != null ? infoRoom.getLayoutParams().width : 0), margin = tabH * 0.2f, footMargin = tabH * 0.3f;
        float[] w = new float[TABS];
        android.graphics.Paint p = new android.graphics.Paint();
        p.setTypeface(Typeface.create("sans-serif-black", Typeface.NORMAL));
        p.setTextSize(100);
        boolean font = true;
        for (TextView[] all : new TextView[][] {tabs, footTabs})
            for (TextView v : all) if (v != null) font &= GameFont.covers(v.getText().toString());
        for (int i = 0; i < TABS; i++) {
            String t = tabs[i].getText().toString();
            w[i] = font ? GameFont.width(t) / GameFont.cellHeight() : p.measureText(t) / 100f;
        }
        float cell = MenuRules.tabCell(w, avail, margin, tabH * 0.58f, CHOSEN_TEXT, CHOSEN_PLATE);
        for (int i = 0; i < TABS; i++) {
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
            lp.width = Math.round(fw * cell + 2 * footMargin);
            v.setLayoutParams(lp);
            v.invalidate();
        }
    }
    private FrameLayout root;
    private android.widget.ProgressBar loading;
    private int artPending = 4;
    private View sheet, cast, musicRoom, infoRoom;
    private ImageView music;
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
                if (!space && art.bg != null) {
                    sheet.setBackground(new MenuBackground.Cover(art.bg));
                    sheet.setLayoutParams(new FrameLayout.LayoutParams(-1, -1));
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
        if (scroll == null) return;
        MenuArt.Art look = MenuArt.get();
        boolean on = space && MenuArt.border(a.prefs) == MenuArt.PAPER && look.paper != null;
        int edge = on ? Math.round(unit * 720 / 1080 * 16) : 0;
        scroll.setBackground(on ? new MenuArt.Frame(look, edge) : null);
        scroll.setPadding(edge, edge, edge, edge);
        scroll.setScrollBarStyle(View.SCROLLBARS_INSIDE_OVERLAY);
        int gutter = GameUi.scrollGutter(getContext());
        rows.setPadding(gutter, px(10), gutter, px(10));
    }

    private static final Random PEEK = new Random();
    private MenuLineup.Figure[] peekers;
    private final float[] peekPos = new float[2];
    private long peekAt;

    private void repeek() {
        DrcExtend.peekers(a, two -> {
            peekers = two;
            peekPos[0] = PEEK.nextFloat();
            peekPos[1] = PEEK.nextFloat();
            peekAt = android.os.SystemClock.uptimeMillis();
            if (cast != null) cast.invalidate();
        });
    }

    private final class Cast extends View {
        private final android.graphics.Paint paint = new android.graphics.Paint(android.graphics.Paint.FILTER_BITMAP_FLAG);
        private final MenuArt.Pacer pacer = new MenuArt.Pacer(this::invalidate);

        Cast() { super(OptionsMenu.this.getContext()); }

        private void drawPeekers(android.graphics.Canvas canvas) {
            if (peekers == null || pageArea == null) return;
            float t = (android.os.SystemClock.uptimeMillis() - peekAt) / 1000f, room = Math.max(pageArea.left, getWidth() - pageArea.right);
            for (int side = 0; side < 2; side++) {
                MenuLineup.Figure f = peekers[side];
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

    private void musicAt(int rightEdge) {
        if (musicRoom == null) return;
        ViewGroup.LayoutParams lp = musicRoom.getLayoutParams();
        int room = Math.max(0, Math.round(rightEdge - (pageArea.left + px(8)) + tabH * 0.12f));
        if (lp.width == room) return;
        lp.width = room;
        musicRoom.setLayoutParams(lp);
        if (loading == null && tabs[TABS - 1] != null) sizeGameTabs();
    }

    private void checkMusicIcon() {
        if (music == null) return;
        if (GameIcons.get(GameIcons.MUSIC) == null || GameIcons.get(GameIcons.MUSIC_OFF) == null || GameIcons.get(GameIcons.INFO_OFF) == null) {
            music.setVisibility(View.GONE);
            musicAt(0);
        } else {
            music.invalidate();
        }
    }

    private void infoAt(int x) {
        ViewGroup.LayoutParams lp = infoRoom.getLayoutParams();
        int room = Math.max(0, Math.round(pageArea.right - px(8) - x + tabH * 0.12f));
        if (lp.width == room) return;
        lp.width = room;
        infoRoom.setLayoutParams(lp);
        if (loading == null && tabs[TABS - 1] != null) sizeGameTabs();
    }

    private void artDone() {
        if (--artPending > 0 || loading == null || closing || !isShowing()) return;
        ((ViewGroup) loading.getParent()).removeView(loading);
        loading = null;
        showArt();
        checkMusicIcon();
        sizeGameTabs();
        fill();
        root.setVisibility(View.VISIBLE);
        if (root.getTranslationX() != 0) slideIn();
        shownInstead();
        checkMenu();
    }

    OptionsMenu(MainActivity a) {
        super(a, android.R.style.Theme_Translucent_NoTitleBar_Fullscreen);
        this.a = a;
        languageAtOpen = a.gameLanguage();
        MenuSounds.prepare(a);
        GameIcons.prepare(a, this::artDone);
        GameFont.prepare(a, this::artDone);
        MenuArt.prepare(a, () -> {
            artDone();
            MenuBackground.prepare(a.getFilesDir(), a.gameDir(), this::artDone);
        });
        repeek();
        dp = a.getResources().getDisplayMetrics().density;
        tab = lastTab;
        android.graphics.Rect win = a.getWindowManager().getCurrentWindowMetrics().getBounds();
        float wDp = win.width() / dp, hDp = win.height() / dp;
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
        tabH = Math.round(92 * unit);
        wDp = pageArea.width() / dp * 1.25f;
        hDp = pageArea.height() / dp * 1.25f;
        s = Math.max(0.75f, Math.min(1f, Math.min(wDp / 1100f, hDp / 600f)));
        tsBase = 1 - (1 - s) * 0.6f;
        scaleText();
        arrowW = px(56);
    }

    private int px(float v) { return Math.round(v * dp * s); }

    private void scaleText() { ts = tsBase * AppDensity.textScale(a.prefs) / a.getResources().getConfiguration().fontScale; }

    private void sp(TextView v, float size) { v.setTextSize(TypedValue.COMPLEX_UNIT_SP, size * ts); }

    @Override
    protected void onCreate(Bundle state) {
        super.onCreate(state);
        Window w = getWindow();
        w.setBackgroundDrawable(new ColorDrawable(Color.TRANSPARENT));
        w.setWindowAnimations(0);
        w.setLayout(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.MATCH_PARENT);
        w.getAttributes().layoutInDisplayCutoutMode = android.view.WindowManager.LayoutParams.LAYOUT_IN_DISPLAY_CUTOUT_MODE_SHORT_EDGES;
        w.setDecorFitsSystemWindows(false);  // the page keeps clear of the camera hole itself

        root = new FrameLayout(getContext());
        root.setBackgroundColor(SLATE);
        root.addView(Fingers.rest(getContext()), new FrameLayout.LayoutParams(-1, -1));
        LinearLayout panel = new LinearLayout(getContext());
        panel.setOrientation(LinearLayout.VERTICAL);
        sheet = new View(getContext());
        sheet.setBackground(new GameUi.GameSheet(getContext()));
        FrameLayout.LayoutParams slp = new FrameLayout.LayoutParams(Math.round(paper.width()), Math.round(paper.height()));
        slp.leftMargin = Math.round(paper.left);
        slp.topMargin = Math.round(paper.top);
        root.addView(sheet, slp);
        root.addView(cast = new Cast(), new FrameLayout.LayoutParams(-1, -1));
        showArt();
        FrameLayout.LayoutParams plp = new FrameLayout.LayoutParams(Math.round(pageArea.width()), Math.round(pageArea.height()));
        plp.leftMargin = Math.round(pageArea.left);
        plp.topMargin = Math.round(pageArea.top);
        panel.setPadding(px(8), px(4), px(8), px(4));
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
        top.addView(musicRoom = new android.widget.Space(getContext()), new LinearLayout.LayoutParams(0, 0));
        top.addView(tabScroll, new LinearLayout.LayoutParams(0, -2, 1));
        ImageView info = new ImageView(getContext());
        info.setImageDrawable(new GameUi.InfoIcon(getContext()));
        info.setScaleType(ImageView.ScaleType.FIT_CENTER);
        info.setFocusable(true);
        info.setContentDescription(a.getString(R.string.menu_about));
        info.setImageTintMode(android.graphics.PorterDuff.Mode.MULTIPLY);
        info.setImageTintList(GameUi.pressTint());
        GameUi.corners(info);
        info.setOnClickListener(v -> { sound(MenuSounds.DECIDE); a.showLicenses(); });
        android.util.DisplayMetrics m = getContext().getResources().getDisplayMetrics();
        int size = BannerFit.cornerSize(AppDensity.side(a, m.widthPixels, m.heightPixels)), winW = a.getWindowManager().getCurrentWindowMetrics().getBounds().width();
        FrameLayout.LayoutParams ilp = new FrameLayout.LayoutParams(size, size, Gravity.TOP | Gravity.RIGHT);
        top.addView(infoRoom = new android.widget.Space(getContext()), new LinearLayout.LayoutParams(0, 0));
        infoAt(BannerFit.corner(winW, size, (int) (12 * dp), 0, 0, 0, false, new java.util.ArrayList<>())[0]);
        info.setOnApplyWindowInsetsListener((v, in) -> {
            infoAt(MainActivity.placeCorner(v, ilp, in, false, a.getWindowManager().getCurrentWindowMetrics().getBounds().width(), dp)[0]);
            return in;
        });
        FrameLayout.LayoutParams mlp = null;
        if (MenuMusic.track(a.gameDir()) != null) {
            music = new ImageView(getContext());
            music.setImageDrawable(new GameUi.MusicIcon(() -> MenuMusic.enabled(a)));
            music.setScaleType(ImageView.ScaleType.FIT_CENTER);
            music.setFocusable(true);
            music.setContentDescription(a.getString(R.string.opt_music_volume));
            music.setStateDescription(a.getString(MenuMusic.enabled(a) ? R.string.opt_on : R.string.opt_off));
            music.setImageTintMode(android.graphics.PorterDuff.Mode.MULTIPLY);
            music.setImageTintList(GameUi.pressTint());
            GameUi.corners(music);
            music.setOnClickListener(v -> {
                sound(MenuSounds.DECIDE);
                MenuMusic.tap(a);
                music.setStateDescription(a.getString(MenuMusic.enabled(a) ? R.string.opt_on : R.string.opt_off));
                music.invalidate();
            });
            mlp = new FrameLayout.LayoutParams(size, size, Gravity.TOP | Gravity.LEFT);
            musicAt(BannerFit.corner(winW, size, (int) (12 * dp), 0, 0, 0, true, new java.util.ArrayList<>())[0] + size);
            final FrameLayout.LayoutParams musicLp = mlp;
            music.setOnApplyWindowInsetsListener((v, in) -> {
                int x = MainActivity.placeCorner(v, musicLp, in, true, a.getWindowManager().getCurrentWindowMetrics().getBounds().width(), dp)[0];
                musicAt(v.getVisibility() == View.GONE ? 0 : x + size);
                return in;
            });
        }
        for (int i = 0; i < TABS; i++) {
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
            lp = new LinearLayout.LayoutParams(-2, tabH);
            lp.rightMargin = i < TABS - 1 ? Math.round(tabH * 0.12f) : 0;
            v.setPadding(0, 0, 0, 0);
            v.setMaxLines(1);
            strip.addView(v, lp);
        }
        strip.setGravity(Gravity.TOP);
        strip.setBaselineAligned(false);
        strip.setPadding(px(2), 0, px(2), px(2));
        LinearLayout.LayoutParams topLp = new LinearLayout.LayoutParams(-1, -2);
        topLp.topMargin = Math.round(tabTop - pageArea.top) - px(4);
        panel.setClipChildren(false);
        panel.setClipToPadding(false);
        root.setClipChildren(false);
        panel.addView(top, topLp);

        LinearLayout body = new LinearLayout(getContext());
        scroll = new ScrollView(getContext()) {
            @Override public boolean requestChildRectangleOnScreen(View child, android.graphics.Rect r, boolean immediate) {
                return !isLayoutRequested() && super.requestChildRectangleOnScreen(child, r, immediate);
            }

            @Override protected int computeScrollDeltaToGetChildRectOnScreen(android.graphics.Rect r) {
                return super.computeScrollDeltaToGetChildRectOnScreen(new android.graphics.Rect(r.left, r.top - getPaddingTop(), r.right, r.bottom + getPaddingBottom()));
            }
        };
        rows = new LinearLayout(getContext());
        rows.setOrientation(LinearLayout.VERTICAL);
        rows.setPadding(0, px(10), 0, px(10));
        rows.addOnLayoutChangeListener((v, l, t, r, b, ol, ot, or, ob) -> {
            if (anchor != null) scroll.scrollBy(0, anchor.getTop() - anchorTop);
            anchor = null;
        });
        scroll.addView(Fingers.over(rows), new FrameLayout.LayoutParams(-1, -2));
        scroll.setVerticalFadingEdgeEnabled(false);
        GameUi.themeScroll(scroll);
        body.addView(scroll, new LinearLayout.LayoutParams(0, -1, 1));
        panel.addView(body, new LinearLayout.LayoutParams(-1, 0, 1));

        LinearLayout bottom = new LinearLayout(getContext());
        bottom.setGravity(Gravity.CENTER_VERTICAL);
        bottom.setPadding(0, px(6), 0, 0);
        footTabs[0] = footPlate(a.getString(R.string.opt_quit), GameIcons.QUIT, GameIcons.QUIT_DOWN, GameUi.CORAL.dark, this::askQuit);
        LinearLayout.LayoutParams qlp = new LinearLayout.LayoutParams(-2, tabH);
        qlp.rightMargin = Math.round(tabH * 0.12f);
        bottom.addView(footTabs[0], qlp);
        bottom.addView(new android.widget.Space(getContext()), new LinearLayout.LayoutParams(0, 0, 1));
        footTabs[1] = footPlate(a.getString(R.string.opt_back), GameIcons.BACK, GameIcons.BACK_DOWN, 0xFF1E1E1E, this::onBackPressed);
        LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(-2, tabH);
        lp.leftMargin = Math.round(tabH * 0.12f);
        bottom.addView(footTabs[1], lp);
        panel.addView(bottom, new LinearLayout.LayoutParams(-1, -2));
        for (TextView f : footTabs) if (f != null && cast != null) f.addOnLayoutChangeListener((v, l, t, r, b, ol, ot, or, ob) -> cast.invalidate());

        if (music != null && mlp != null) {
            root.addView(music, mlp);
            if (artPending <= 0) checkMusicIcon();
        }
        root.addView(info, ilp);
        setContentView(root);
        fitToWindow(root);
        root.getViewTreeObserver().addOnPreDrawListener(() -> text.mayDraw(root));
        if (artPending > 0) {
            root.setVisibility(View.INVISIBLE);
            loading = new android.widget.ProgressBar(getContext());
            loading.setAlpha(0);
            if (before == null) loading.animate().alpha(1).setStartDelay(500);
            addContentView(loading, new FrameLayout.LayoutParams(-2, -2, Gravity.CENTER));
        }
        WindowInsetsController ic = w.getInsetsController();
        if (ic != null) {
            ic.hide(WindowInsets.Type.systemBars());
            ic.setSystemBarsBehavior(WindowInsetsController.BEHAVIOR_SHOW_TRANSIENT_BARS_BY_SWIPE);
        }
        selectTab(tab);
        if (artPending <= 0) checkMenu();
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
        if (hasFocus) fitShape();
    }

    private boolean lostFocus;
    private boolean padOpened;

    @Override
    public boolean onKeyDown(int code, KeyEvent e) {
        if (KeyEvent.isGamepadButton(code) && code == InputMapper.menuBack(e.getDevice())) {
            if (e.getRepeatCount() == 0) onBackPressed();
            return true;
        }
        switch (code) {
            case KeyEvent.KEYCODE_BUTTON_L1: changeTab((tab + TABS - 1) % TABS, -1); return true;
            case KeyEvent.KEYCODE_BUTTON_R1: changeTab((tab + 1) % TABS, 1); return true;
            case KeyEvent.KEYCODE_BUTTON_A: case KeyEvent.KEYCODE_BUTTON_B: {
                if (e.getRepeatCount() > 0 || code != InputMapper.menuSelect(e.getDevice())) return true;
                View f = getCurrentFocus();
                if (f != null) f.performClick();
                return true;
            }
            case KeyEvent.KEYCODE_BUTTON_MODE: return true;
            case KeyEvent.KEYCODE_BUTTON_SELECT:
                if (e.getRepeatCount() == 0 && !a.easyButtons()) rows.postDelayed(selectHeld, 600);
                return true;
            default:
                if ((InputMapper.of(e.getDevice()).bitFor(code) & Native.PLUS) == 0) return super.onKeyDown(code, e);
                if (e.getRepeatCount() == 0) closeToGame();
                return true;
        }
    }

    private void sound(int s) { MenuSounds.play(a, s); }

    private void changeTab(int t, int dir) {
        boolean move = t != tab;
        if (move) sound(MenuSounds.TAB);
        selectTab(t);
        if (move && tab == t) {
            rows.animate().cancel();
            rows.setTranslationX(dir * rows.getWidth());
            text.whenShown(() -> slide(rows, dir * rows.getWidth(), 0, MenuRules.TAB_FRAMES, null));
        }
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
        text.whenShown(() -> slide(root, root.getTranslationX(), 0, MenuRules.OPEN_FRAMES, () -> {
            if (cast != null) cast.invalidate();
        }));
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
        if (e.getAction() == KeyEvent.ACTION_DOWN && late(e.getEventTime(), e.getDownTime())) return true;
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
        else if (before != null && !r) before.post(() -> { if (!closing && getCurrentFocus() != before) sound(MenuSounds.CURSOR); });
        return r;
    }

    private long unanswered = -1;

    private boolean late(long pressed, long since) {
        unanswered = MenuRules.unanswered(pressed, android.os.SystemClock.uptimeMillis(), unanswered);
        return since <= unanswered;
    }

    private static int padDx(int code) { return code == KeyEvent.KEYCODE_DPAD_RIGHT ? 1 : code == KeyEvent.KEYCODE_DPAD_LEFT ? -1 : 0; }

    private Runnable page;
    private boolean onPacksPage;
    private final java.util.ArrayDeque<Runnable> pageStack = new java.util.ArrayDeque<>();
    private final java.util.ArrayDeque<Integer> openers = new java.util.ArrayDeque<>();
    private Runnable filledPage;
    private int filledTab = -1;
    private View anchor;
    private int anchorTop;

    private final java.util.Map<View, Runnable> opens = new java.util.HashMap<>();
    private final java.util.Map<GameUi.OutlinedText, String[]> values = new java.util.LinkedHashMap<>();

    private void pageRow(int label, int hint, String value, Runnable p) {
        LinearLayout r = row(label, hint);
        opens.put(r, p);
        submenu(r, value, () -> openPage(p));
    }

    private void checkMenu() {
        if (MainActivity.buttonCheck()) rows.post(this::walkMenu);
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

    private int rowLike(String label, int at) {
        for (int d = 0; d < rows.getChildCount() + at; d++)
            for (int i = at - d; i <= at + d; i += Math.max(1, 2 * d)) {
                View v = rows.getChildAt(i);
                if (v != null && v.getTag() != HEADING && label.equals(firstText(v))) return i;
            }
        return at;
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
        if (onPacksPage && a.askRestartForPacks(this::onBackPressed)) {
        } else if (page != null) {
            sound(MenuSounds.CANCEL);
            popPage();
        } else {
            closeToGame();
        }
    }

    void closeToGame() {
        if (closing || a.askRestartForPacks(this::closeToGame)) return;
        if (loading != null || !a.inFront()) {
            closing = true;
            dismiss();
            return;
        }
        closing = true;
        sound(MenuSounds.CLOSE);
        MenuMusic.fadeOut(MenuRules.frames(MenuRules.CLOSE_FRAMES));
        slideSide = MenuRules.side(SIDES);
        a.menuClosing();
        text.whenShown(() -> slide(root, root.getTranslationX(), slideSide * windowWidth(), MenuRules.CLOSE_FRAMES, () -> {
            if (isShowing() && !a.isDestroyed()) dismiss();
        }));
    }

    @Override
    public boolean dispatchTouchEvent(android.view.MotionEvent e) {
        if (e.getActionMasked() == android.view.MotionEvent.ACTION_DOWN) late(e.getEventTime(), e.getDownTime());
        return closing || e.getDownTime() <= unanswered || super.dispatchTouchEvent(e);
    }

    private boolean pausedGame;

    private boolean otherShape;
    private OptionsMenu before;

    OptionsMenu inPlaceOf(OptionsMenu m) {
        before = m;
        return this;
    }

    private void dropBefore() {
        if (before != null) before.dismiss();
        before = null;
    }

    private void shownInstead() {
        if (before == null) return;
        root.getViewTreeObserver().registerFrameCommitCallback(() -> root.post(this::dropBefore));
        root.invalidate();
    }

    private void fitShape() {
        if (otherShape && !closing && getWindow().getDecorView().hasWindowFocus()) a.menuAgain(this);
    }

    @Override
    protected void onStart() {
        super.onStart();
        MainActivity.dialogShown(this);
        boolean fx = a.inFront() && before == null;
        if (fx) slideSide = MenuRules.side(SIDES);
        pausedGame = true;
        a.menuShown(true, pausedGame);
        if (fx) {
            sound(MenuSounds.OPEN);
            root.setTranslationX(slideSide * windowWidth());
            if (root.getVisibility() == View.VISIBLE) slideIn();
        }
        if (root.getVisibility() == View.VISIBLE) shownInstead();
        ((android.hardware.input.InputManager) a.getSystemService(Context.INPUT_SERVICE)).registerInputDeviceListener(devices, null);
    }

    @Override
    protected void onStop() {
        dropBefore();
        if (rows != null) rows.removeCallbacks(reloadSounds);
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
            otherShape = Math.abs(fx - fy) > 0.01f && !win.equals(a.getWindowManager().getCurrentWindowMetrics().getBounds());
            if (otherShape) v.post(this::fitShape);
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
        pageTitle(R.string.fg_title);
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
        choice(R.string.opt_fg_network, R.string.opt_fg_network_hint, modes, modBool("fg_quality", false) ? 1 : 0, i -> a.setFrameGen("fg_quality", i == 1));
        if (!live) dimLast();
        String[] flows = new String[MainActivity.FG_FLOW_SCALES.length];
        for (int i = 0; i < flows.length; i++) flows[i] = Math.round(Float.parseFloat(MainActivity.FG_FLOW_SCALES[i]) * 100) + "%";
        usualNext = indexOf(MainActivity.FG_FLOW_SCALES, usual("fg_flow_scale", "0.5"), 1);
        choice(R.string.opt_fg_flow, R.string.opt_fg_flow_hint, flows, indexOf(MainActivity.FG_FLOW_SCALES, a.flowScale(), 1),
                i -> a.setFrameGenFlow(MainActivity.FG_FLOW_SCALES[i]));
        if (!live) dimLast();
        toggle(R.string.opt_fg_ui, R.string.opt_fg_ui_hint, modBool("fg_ui_detection", true), on -> a.setFrameGen("fg_ui_detection", on));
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

    // the default of the next option row, -1 without one; the key when the default is that nothing is stored
    private int usualNext = -1;
    private String unsetNext;
    private boolean resets;

    private Runnable toUsual(int now, IntSetter set) {
        int usual = usualNext;
        String unset = unsetNext;
        usualNext = -1;
        unsetNext = null;
        resets |= usual >= 0;
        return usual < 0 || usual == now ? null : () -> {
            set.set(usual);
            if (unset != null) a.prefs.edit().remove(unset).apply();
        };
    }

    private <T> T usual(String key, T plain) { return Profiles.usual(a.prefs, key, plain); }

    private void resetRow() {
        int n = rows.getChildCount(), at = n;
        for (int i = 0; i < n; i++) {
            View v = rows.getChildAt(i);
            if (v.getTag() == HEADING && a.getString(R.string.opt_group_delete).contentEquals(((TextView) v).getText())) at = i;
        }
        deleteRow(R.string.opt_reset_page, R.string.opt_reset_page_hint, R.string.reset_settings_go, this::askResetPage);
        View r = rows.getChildAt(n);
        rows.removeViewAt(n);
        rows.addView(r, at);
    }

    private void askResetPage() {
        StringBuilder names = new StringBuilder();
        for (int i = 0; i < rows.getChildCount(); i++)
            if (reset(i) != null) names.append('\n').append(firstText(rows.getChildAt(i)));
        if (names.length() == 0) {
            new GameDialog(getContext()).title(R.string.opt_reset_page).message(R.string.reset_page_none).button(R.string.opt_ok, null).show();
            return;
        }
        new GameDialog(getContext()).title(R.string.reset_page_title).message(a.getString(R.string.reset_page_text) + "\n" + names)
                .button(R.string.opt_cancel, null)
                .button(R.string.reset_settings_go, () -> a.oneRestart(this::resetPage)).show();
    }

    private Runnable reset(int row) {
        View v = rows.getChildAt(row);
        return v instanceof OptionRow ? ((OptionRow) v).reset() : null;
    }

    private void resetPage() {
        java.util.Map<String, Integer> done = new java.util.HashMap<>();
        for (int i = rows.getChildCount() - 1; i >= 0; i--) {  // the last one first: what belongs to an option stands below it and goes with it
            Runnable reset = reset(i);
            String name = reset == null ? null : firstText(rows.getChildAt(i));
            if (reset == null || done.merge(name, 1, Integer::sum) > 2) continue;
            reset.run();
            fill();
            int again = rowLike(name, i);
            if (again < rows.getChildCount() && reset(again) != null) done.put(name, 2);  // it asks something first
            i = rows.getChildCount();
        }
    }

    private int[] frameRates() { return FrameRate.values(a.hasFrameGenDll(), a.displayHz()); }

    private int frameRate(int[] rates) { return a.frameRate(rates); }

    private void addTrash(LinearLayout row, String desc, Runnable ask) { addIconButton(row, R.drawable.opt_trash, desc, ask); }

    private GameUi.OutlinedText addIconButton(LinearLayout row, int art, String desc, Runnable run) {
        LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(iconW(), valueH());
        lp.rightMargin = px(10);
        GameUi.OutlinedText b = iconButton(art, desc, run);
        row.addView(b, lp);
        ((OptionRow) row).reach(b);
        return b;
    }

    private void rumbleButton(LinearLayout row) {
        int state = MenuRules.rumbleTest(a.prefs.getBoolean("rumble", true), a.canRumble());
        if (state == MenuRules.RUMBLE_ABSENT) return;
        GameUi.OutlinedText b = GameUi.barButton(getContext(), a.getString(R.string.opt_rumble_test), v -> { sound(MenuSounds.DECIDE); a.testRumble(); });
        GameUi.sizeValue(b, valueH());
        b.setDefaultFocusHighlightEnabled(false);
        LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(-2, valueH());
        lp.rightMargin = px(10);
        row.addView(b, lp);
        if (state == MenuRules.RUMBLE_ACTIVE) {
            ((OptionRow) row).reach(b);
            return;
        }
        b.setEnabled(false);
        b.setFocusable(false);
        b.setAlpha(0.4f);
    }

    private void deleteRow(int label, int hint, int go, Runnable ask) { deleteRow(label, hint != 0 ? a.getString(hint) : null, go, ask); }

    private void deleteRow(int label, String hint, int go, Runnable ask) { deleteRow(a.getString(label), hint, go, ask); }

    private void deleteRow(String label, String hint, int go, Runnable ask) {
        LinearLayout r = rowText(label, hint);
        GameUi.OutlinedText b = new GameUi.OutlinedText(getContext());
        b.setText(a.getString(go));
        GameUi.stripButton(b);
        b.setContentDescription(label);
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
        if (remove != null) addTrash(r, a.getString(R.string.gpu_driver_remove_named, label), remove);
        GameUi.OutlinedText b = active ? checkButton() : valueButton("", false, true);
        values.put(b, new String[0]);
        r.addView(b, new LinearLayout.LayoutParams(iconW(), valueH()));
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
        toggle(R.string.perf_show, 0, modBool("perf_hud", false), a::setPerfHud);
        if (a.padWindowWanted()) {
            usualNext = 0;
            choice(R.string.opt_perf_screen, a.padOnBottom() ? R.string.opt_perf_screen_hint : R.string.opt_perf_screen_hint_pad,
                    a.padOnBottom() ? a.getResources().getStringArray(R.array.menu_screens) : new String[] {a.getString(R.string.res_group_tv), a.getString(R.string.res_group_pad)},
                    a.perfBottom() ? 1 : 0, a::setPerfScreen);
        }
        int bits = a.prefs.getInt("perf_items", PerfLine.USUAL);
        boolean battery = !a.tv && PerfStats.hasBattery(a);
        for (int i = 0; i < MainActivity.PERF_BITS.length; i++) {
            int bit = MainActivity.PERF_BITS[i];
            if (!battery && (bit & (PerfLine.TEMP_BAT | PerfLine.BATTERY | PerfLine.POWER)) != 0) continue;
            indentNext = true;
            usualNext = (PerfLine.USUAL & bit) != 0 ? 1 : 0;
            toggle(MainActivity.PERF_LABELS[i], 0, (bits & bit) != 0, on -> a.setPerfItem(bit, on));
            if (!a.prefs.getBoolean("perf_hud", false)) dimLast();
        }
        if (a.tv || !a.perfMovable()) return;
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
        if (code == KeyEvent.KEYCODE_BUTTON_MODE) return true;
        return super.onKeyUp(code, e);
    }

    @Override
    public void dismiss() {
        if (!a.isDestroyed() && !a.gameLanguage().equals(languageAtOpen)) {
            languageAtOpen = a.gameLanguage();
            a.askRestartForLanguage();
        }
        rows.removeCallbacks(selectHeld);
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
            GameUi.Palette pal = TAB_COLORS[i % TAB_COLORS.length];
            tabs[i].setBackground(new GameUi.TabPlate(getContext(), on, pal));
            tabs[i].setTextColor(on ? pal.dark : Color.WHITE);
            ((GameUi.OutlinedText) tabs[i]).outline = on ? Color.WHITE : pal.dark;
        }
        sizeGameTabs();
        for (int i = 0; i < TABS; i++) tabs[i].setFocusedByDefault(i == t);
        if (getCurrentFocus() != null) tabs[t].requestFocus();
        View sel = tabs[t];
        tabScroll.post(() -> tabScroll.smoothScrollTo(sel.getLeft() - (tabScroll.getWidth() - sel.getWidth()) / 2, 0));
        fill();
        scroll.scrollTo(0, 0);
    }

    private final TextAhead text = new TextAhead();

    private String displays;

    void displaysChanged() { if (isShowing() && !a.displaysNow().equals(displays)) fill(); }

    private void fill() {
        if (rows == null || loading != null) return;
        text.changed();
        displays = a.displaysNow();
        boolean same = page == filledPage && tab == filledTab;
        int[] focusAt = same ? focusPath(getCurrentFocus()) : null;
        View row = focusAt != null ? rows.getChildAt(focusAt[0]) : same ? anchor : null;
        int rowAt = rows.indexOfChild(row);
        if (row != null && row.getHeight() > 0) anchorTop = row.getTop();
        rows.removeAllViews();
        opens.clear();
        values.clear();
        onPacksPage = resets = false;
        if (page != null) page.run();
        else if (tab == 0) saves();
        else if (tab == 1) graphics();
        else if (tab == 2) soundTab();
        else if (tab == CONTROLS) controls();
        else if (tab == 4) game();
        else mods();
        if (resets) resetRow();
        if (!onPacksPage) orderHeld = null;
        frameRows();
        sizeValues();
        filledPage = page;
        filledTab = tab;
        if (row != null) rowAt = rowLike(firstText(row), rowAt);
        anchor = rows.getChildAt(rowAt);
        if (focusAt != null) focusAt[0] = rowAt;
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
        if (a.canGoToWorldMap()) {
            group(R.string.opt_group_level);
            submenu(a.getString(R.string.opt_world_map), a.getString(R.string.opt_world_map_hint, a.leaveMark()), "", a::goToWorldMap);
        }
        group(R.string.opt_group_saving);
        pageRow(R.string.opt_page_states, 0, "", this::statesPage);
        int minutes = a.prefs.getInt("auto_state", 0);
        int cur = 0;
        for (int i = 0; i < AUTO_STATE_MINUTES.length; i++) if (AUTO_STATE_MINUTES[i] == minutes) cur = i;
        usualNext = 0;
        choice(R.string.opt_auto_state, R.string.opt_auto_state_hint, a.getResources().getStringArray(R.array.auto_state_modes), cur,
                i -> a.setAutoState(AUTO_STATE_MINUTES[i]));
        toggle(R.string.opt_leave_state, R.string.opt_leave_state_hint, modBool("leave_state", false),
                on -> a.prefs.edit().putBoolean("leave_state", on).apply());
        pageRow(R.string.opt_kept_saves, R.string.opt_kept_saves_hint, "", this::keptPage);
        if (Backup.hasSave(a.baseDir())) submenu(R.string.opt_new_game, R.string.opt_new_game_hint, "", a::askNewGame);
        submenu(R.string.opt_export, R.string.opt_export_hint, "", a::backUp);
        pageRow(R.string.opt_import, R.string.opt_import_hint, "", this::restorePage);
        group(R.string.opt_group_delete);
        deleteRow(R.string.opt_delete_save, R.string.opt_delete_save_hint, R.string.delete_save_go, a::askDeleteSave);
    }

    private void restorePage() {
        pageTitle(R.string.opt_import);
        submenu(R.string.backup_choose_files, 0, "", a::restore);
        submenu(R.string.backup_cemu, R.string.backup_cemu_hint, "", a::pickCemuFolder);
    }

    private void keptPage() {
        pageTitle(R.string.opt_kept_saves);
        java.util.List<Backup.Kept> kept = Backup.kept(a.baseDir());
        if (!Native.roomForSaves(Folders.save(a.baseDir()).getPath(), a.baseDir().getPath())) note(a.getString(R.string.kept_saves_full));
        if (kept.isEmpty()) note(a.getString(R.string.kept_saves_none));
        for (Backup.Kept k : kept) {
            String when = a.savedOn(k.at);
            submenu(when, aboutSave(k), "", () -> new GameDialog(getContext()).title(R.string.kept_save_title)
                    .message(a.getString(R.string.kept_save_text, when))
                    .button(R.string.opt_cancel, null)
                    .button(R.string.kept_save_go, () -> a.bringBack(k.folder)).show());
        }
    }

    private String aboutSave(Backup.Kept k) {
        int[] about = Native.aboutSave(k.folder.getPath());
        String s = about[0] < 0 ? "" : a.getString(R.string.save_played, String.format(java.util.Locale.ROOT, "%d:%02d", about[0] / 60, about[0] % 60));
        if (about[0] >= 0 && about[1] >= 0) s += ", " + a.getString(R.string.opt_shuffle) + String.format(java.util.Locale.ROOT, " %04d", about[1]);
        if (k.imported) s += (s.isEmpty() ? "" : "\n") + a.getString(R.string.opt_import_aside);
        return s.isEmpty() ? null : s;
    }

    void chooseSave(CemuSave.Found found) {
        Runnable which = () -> {
            pageTitle(R.string.backup_cemu_choose);
            for (CemuSave s : found.saves) submenu(a.savedOn(s.saved), s.account == null ? s.folder : a.whose(s), "", () -> a.takeCemu(s, false));
            if (found.cutShort) note(a.getString(R.string.backup_cemu_limit));
        };
        if (loading == null) {
            openPage(which);
            return;
        }
        openers.push(-1);
        page = which;
    }

    private String date(long at, String parts) { return date(a, at, parts); }

    static String date(android.content.Context c, long at, String parts) {
        java.util.Locale loc = c.getResources().getConfiguration().getLocales().get(0);
        return new java.text.SimpleDateFormat(android.text.format.DateFormat.getBestDateTimePattern(loc, parts), loc).format(new java.util.Date(at));
    }

    private void statesPage() {
        pageTitle(R.string.opt_page_states);
        for (int slot = 1; slot <= 5; slot++) slotRow(slot, a.slotLabel(slot), true);
        boolean auto = a.prefs.getInt("auto_state", 0) != 0;
        for (int slot = 6; slot <= 7; slot++)
            if (auto || Native.saveSlotInfo(slot)[0].equals("1")) slotRow(slot, a.slotLabel(slot), false);
        for (int slot = MainActivity.LAST_SLOT; slot <= MainActivity.ALL_SLOTS; slot++)
            if (Native.saveSlotInfo(slot)[0].equals("1")) slotRow(slot, a.slotLabel(slot), false);
        if (anyState()) pageRow(R.string.opt_delete_state, 0, "", this::deleteStatesPage);
    }

    private static boolean anyState() {
        for (int slot = 1; slot <= MainActivity.ALL_SLOTS; slot++) if (Native.saveSlotInfo(slot)[0].equals("1")) return true;
        return false;
    }

    private void deleteStatesPage() {
        pageTitle(R.string.opt_delete_state);
        for (int slot = 1; slot <= MainActivity.ALL_SLOTS; slot++) {
            String[] info = Native.saveSlotInfo(slot);
            if (!info[0].equals("1")) continue;
            int n = slot;
            String name = a.slotLabel(n), what = slotText(info);
            deleteRow(name, what, R.string.delete_save_go, () -> new GameDialog(getContext()).title(R.string.delete_state_title)
                    .message(name + "\n" + what + "\n\n" + a.getString(R.string.delete_state_text))
                    .button(R.string.opt_cancel, null)
                    .button(R.string.delete_save_go, () -> {
                        if (!Native.deleteState(n))
                            new GameDialog(getContext()).title(R.string.opt_delete_state).message(R.string.delete_state_failed).button(R.string.opt_ok, null).show();
                        if (anyState()) fill();
                        else popPage();
                    }).destructive().show());
        }
    }

    private String slotText(String[] info) {
        long created = info.length > 5 ? Long.parseLong(info[5]) : 0;
        String when = created > 0 ? date(created * 1000, "MMMdHHmmss") : info[2];
        return info[3].isEmpty() ? when : when + " · " + info[3];
    }

    private void slotRow(int slot, String label, boolean canSave) {
        String[] info = Native.saveSlotInfo(slot);
        boolean used = info[0].equals("1"), compatible = info[1].equals("1");
        String desc = used ? slotText(info) : a.getString(R.string.opt_slot_empty);
        if (used && !compatible) desc = a.getString(info[1].equals("2") ? R.string.opt_slot_packs : R.string.opt_slot_incompatible, desc);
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
        LinearLayout.LayoutParams blp = new LinearLayout.LayoutParams(Math.max(px(112), Math.round(words) + px(24) + valueH()), valueH());
        blp.leftMargin = px(10);
        if (canSave) {
            TextView save = smallButton(a.getString(R.string.opt_slot_save), true, v -> {
                if (!used) saveTo(n);
                else new GameDialog(getContext()).title(label).message(a.getString(R.string.state_overwrite, n))
                        .button(R.string.opt_cancel, null)
                        .button(R.string.opt_slot_save, () -> saveTo(n)).show();
            });
            r.addView(save, blp);
        } else {
            r.addView(new android.widget.Space(getContext()), blp);
        }
        TextView load = smallButton(a.getString(R.string.opt_slot_load), used && compatible, v -> {
            if (pausedGame) {
                pausedGame = false;
                a.releaseMenuPause();
            }
            a.loadState(n);
            dismiss();
        });
        r.addView(load, new LinearLayout.LayoutParams(blp));
        r.setFocusable(false);
        r.setBackground(new ColorDrawable(0));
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

    static void forgetPictures() {
        synchronized (thumbs) {
            thumbs.clear();
        }
    }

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
        b.setEnabled(enabled);
        b.setFocusable(enabled);
        if (!enabled) b.setAlpha(0.4f);
        return b;
    }

    private void graphics() {
        group(R.string.opt_group_picture);
        String[] profiles = {a.getString(R.string.preset_custom), a.getString(R.string.profile_ayn_thor), a.getString(R.string.profile_shield_pro), a.getString(R.string.profile_pixel_pro), a.getString(R.string.profile_pixel), a.getString(R.string.profile_orange_pi)};
        choice(R.string.opt_profile, R.string.opt_profile_hint, profiles, Profiles.current(a.prefs), i -> Profiles.apply(a, i));
        submenu(R.string.opt_best, R.string.opt_best_hint, "", () -> BestSettings.ask(a, rateName(a), this::fill));
        indentNext = true;
        usualNext = 1;
        toggle(R.string.opt_slow_hint, R.string.opt_slow_hint_hint, modBool("slow_hint", true), on -> a.prefs.edit().putBoolean("slow_hint", on).apply());
        pageRow(R.string.opt_page_res, R.string.opt_page_res_hint,
                a.resolutionLabel(MainActivity.RES_SCALES[indexOf(MainActivity.RES_SCALES, a.prefs.getString("res_scale", "auto"), 0)], 720), this::resolutionPage);
        if (a.aspectMatters()) {
            usualNext = indexOf(MainActivity.TV_ASPECTS, usual("tv_aspect", 0));
            choice(a.onePicture() ? R.string.opt_aspect : a.padOnSecond() ? R.string.opt_aspect_top : R.string.opt_aspect_tv, R.string.opt_aspect_hint, a.getResources().getStringArray(R.array.aspect_modes),
                    indexOf(MainActivity.TV_ASPECTS, a.prefs.getInt("tv_aspect", 0)), i -> a.setTvAspect(MainActivity.TV_ASPECTS[i]));
        }
        int[] rates = frameRates();
        int rate = frameRate(rates);
        String[] rateNames = new String[rates.length];
        for (int i = 0; i < rates.length; i++)
            rateNames[i] = rateName(a, rates[i]);
        usualNext = indexOf(rates, FrameRate.current(usual("fps_generated", false), FrameRate.generated(false, usual(FrameRate.KEY_120, false)), false, 2, rates));
        choice(R.string.opt_interp, R.string.opt_interp_hint, rateNames, indexOf(rates, rate), i -> {
            a.setNativeFps(FrameRate.base(rates[i]));
            a.setBuiltinRate(FrameRate.builtin(rates[i]) ? rates[i] : FrameRate.OFF);
            if (!FrameRate.lossless(rates[i])) {
                if (a.frameGenSwitchedOn()) a.setFrameGen("fg_enabled", false);
                return;
            }
            a.setFrameGenMultiplier(FrameRate.times(rates[i]));
            if (!a.frameGenSwitchedOn()) a.enableFrameGen(this::fill);
        });
        indentNext = true;
        pageRow(R.string.fg_title, !a.hasFrameGenDll() ? R.string.fg_not_installed
                : a.frameGenDllTested() ? R.string.fg_dll_tested_hint : R.string.fg_dll_untested_hint, a.hasFrameGenDll() ? a.frameGenLabel() : "", this::frameGenPage);
        pageRow(R.string.opt_page_quality, R.string.opt_page_quality_hint, "", this::qualityPage);
        pageRow(R.string.opt_page_looks, R.string.opt_page_looks_hint, "", this::looksPage);
        pageRow(R.string.opt_perf, a.tv ? R.string.opt_perf_hint_tv : R.string.opt_perf_hint, onOff("perf_hud"), this::perfPage);
        screens();
        group(R.string.opt_group_more);
        pageRow(R.string.opt_page_advanced, GpuDrivers.supported() ? R.string.opt_page_advanced_hint_driver : R.string.opt_page_advanced_hint, "", this::advancedPage);
    }

    /** the frame rate the player chose, as the settings name it */
    static String rateName(MainActivity a) { return rateName(a, a.frameRate(FrameRate.values(a.hasFrameGenDll(), a.displayHz()))); }

    private static String rateName(MainActivity a, int rate) {
        return a.getString(FrameRate.lossless(rate) ? R.string.fps_lossless : FrameRate.builtin(rate) ? R.string.fps_builtin : R.string.fps_native,
                FrameRate.fps(rate), FrameRate.times(rate), FrameRate.base(rate));
    }

    private void resolutionPage() {
        pageTitle(R.string.opt_page_res);
        boolean two = a.padOnSecond(), one = a.onePicture();  // one picture is drawn at the TV picture's resolution
        if (!one) group(two ? R.string.res_group_top : R.string.res_group_tv);
        resolutionRow("res_scale", 720, a.pictureLines(false), a::setResolution);
        boolean canDyn = Native.getOption("gpu_timestamps") != 0;
        indentNext = true;
        usualNext = usual("dyn_res_min", 0) > 0 ? 1 : 0;
        toggle(R.string.opt_dyn_res, canDyn ? R.string.opt_dyn_res_hint : R.string.opt_dyn_res_none, canDyn && a.prefs.getInt("dyn_res_min", 0) > 0, a::setDynRes);
        if (!canDyn) dimLast();
        if (!one) {
            group(two ? R.string.res_group_bottom : R.string.res_group_pad);
            resolutionRow("res_scale_drc", 480, a.pictureLines(true), a::setDrcResolution);
            group(R.string.res_group_both);
        }
        usualNext = 0;
        choice(R.string.opt_enlarging, R.string.opt_enlarging_hint, new String[] {a.getString(R.string.opt_enlarging_usual), "FSR 1"}, a.prefs.getBoolean("fsr", false) ? 1 : 0,
               i -> a.setBool("fsr", i != 0));
    }

    private void resolutionRow(String key, int guestLines, int pictureLines, IntSetter set) {
        String saved = a.prefs.getString(key, "auto");
        int[] shown = MenuRules.resolutions(MainActivity.RES_SCALES, guestLines, pictureLines, saved);
        String[] names = new String[shown.length];
        int cur = 0;
        String usual = usual(key, "auto");
        for (int i = 0; i < shown.length; i++) {
            if (MainActivity.RES_SCALES[shown[i]].equals(usual)) usualNext = i;
            names[i] = a.resolutionLabel(MainActivity.RES_SCALES[shown[i]], guestLines);
            if (MainActivity.RES_SCALES[shown[i]].equals(saved)) cur = i;
        }
        choice(R.string.opt_resolution, R.string.opt_resolution_hint, names, cur, i -> set.set(shown[i]));
    }

    private void qualityPage() {
        pageTitle(R.string.opt_page_quality);
        usualNext = usual("edge_smoothing", true) ? 1 : 0;
        choice(R.string.opt_edge_smoothing, R.string.opt_edge_smoothing_hint, new String[] {a.getString(R.string.opt_off), a.getString(R.string.opt_edge_smoothing_game), "SMAA"},
               !a.prefs.getBoolean("edge_smoothing", true) ? 0 : a.prefs.getBoolean("smaa", false) ? 2 : 1, i -> {
                   a.setBool("smaa", i == 2);
                   a.setBool("edge_smoothing", i != 0);
               });
        toggle(R.string.opt_depth_of_field, R.string.opt_depth_of_field_hint, modBool("depth_of_field", true),
               on -> a.setBool("depth_of_field", on));
        {
            int[] pcts = {0, 25, 50, 75, 100};
            String[] labels = new String[pcts.length];
            int cur = 4, saved = a.prefs.getInt("bloom_strength", 100);
            for (int i = 0; i < pcts.length; i++) {
                labels[i] = pcts[i] == 0 ? a.getString(R.string.opt_off) : pcts[i] + "%";
                if (pcts[i] == saved) cur = i;
                if (pcts[i] == usual("bloom_strength", 100)) usualNext = i;
            }
            choice(R.string.opt_bloom, R.string.opt_bloom_hint, labels, cur, i -> a.setBloom(pcts[i]));
        }
        usualNext = usual("shadows", 2);
        choice(R.string.opt_shadows, R.string.opt_shadows_hint,
               new String[] {a.getString(R.string.opt_off), a.getString(R.string.opt_shadows_near), a.getString(R.string.opt_shadows_all)},
               a.shadows(), a::setShadows);
        toggle(R.string.opt_sharp_shadows, Native.getOption("sharp_shadows_left_out") != 0 ? R.string.opt_sharp_shadows_memory : R.string.opt_sharp_shadows_hint,
               modBool("sharp_shadows", false), on -> a.setBool("sharp_shadows", on));
        boolean hdr = a.prefs.getBoolean("hdr", false);
        int offer = Native.getOption("hdr_offer");
        usualNext = 0;
        toggle(R.string.opt_hdr, offer == 1 ? R.string.opt_hdr_no_display : offer == 2 ? R.string.opt_hdr_no_driver : R.string.opt_hdr_hint, hdr, a::setHdr);
        if (offer != 0 && !hdr) dimLast();
        if (hdr) {
            String[] whites = new String[MainActivity.HDR_WHITES.length];
            for (int i = 0; i < whites.length; i++) whites[i] = MainActivity.HDR_WHITES[i] == 0 ? a.getString(R.string.res_auto) : MainActivity.HDR_WHITES[i] + " cd/m²";
            usualNext = indexOf(MainActivity.HDR_WHITES, (int) SafeStart.STOCK.get("hdr_white"));
            choice(R.string.opt_hdr_white, R.string.opt_hdr_white_hint, whites, indexOf(MainActivity.HDR_WHITES, a.prefs.getInt("hdr_white", 0)),
                    i -> a.setHdrWhite(MainActivity.HDR_WHITES[i]));
        }
        usualNext = usual("aniso", !"existing".equals(a.prefs.getString(GraphicsPresets.STATE, ""))) ? 1 : 0;
        toggle(R.string.opt_aniso, R.string.opt_aniso_hint, a.prefs.getBoolean("aniso", Native.getOption("aniso") != 0), on -> a.setBool("aniso", on));
        usualNext = usual("fast_shaders", false) ? 1 : 0;
        toggle(R.string.opt_fast_shaders, R.string.opt_fast_shaders_hint, a.prefs.getBoolean("fast_shaders", Native.getOption("fast_shaders") != 0),
               on -> a.setBool("fast_shaders", on));
    }

    private void looksPage() {
        pageTitle(R.string.opt_page_looks);
        int[] around = {70, 75, 80, 85, 90, 95, 100, 105, 110, 115, 120, 125, 130};
        look(R.string.opt_sharpening, R.string.opt_sharpening_hint, "sharpening", new int[] {0, 25, 50, 75, 100});
        look(R.string.opt_saturation, R.string.opt_saturation_hint, "saturation", new int[] {0, 25, 50, 75, 90, 100, 110, 125, 150, 175, 200});
        look(R.string.opt_brightness, R.string.opt_brightness_hint, "brightness", around);
        look(R.string.opt_contrast, R.string.opt_contrast_hint, "contrast", around);
        look(R.string.opt_gamma, R.string.opt_gamma_hint, "gamma", around);
    }

    private void look(int label, int hint, String key, int[] pcts) {
        String[] names = new String[pcts.length];
        for (int i = 0; i < pcts.length; i++) names[i] = key.equals("sharpening") && pcts[i] == 0 ? a.getString(R.string.opt_off) : pcts[i] + "%";
        usualNext = indexOf(pcts, (int) SafeStart.STOCK.get(key));
        choice(label, hint, names, indexOf(pcts, a.look(key)), i -> a.setLook(key, pcts[i]));
    }

    private void screens() {
        group(R.string.opt_page_screen);
        if (a.singleOffered()) {
            usualNext = 0;
            toggle(R.string.opt_single, R.string.opt_single_hint, a.singleSetting(), on -> {
                a.setSingle(on);
                fill();
            });
        }
        if (a.bothOffered()) {
            usualNext = a.bothUsual() ? 1 : 0;
            unsetNext = "both_below";
            toggle(R.string.opt_both, R.string.opt_both_hint, a.bothSetting(), on -> {
                a.setBoth(on);
                fill();
            });
        }
        if (a.tvConnected()) {
            usualNext = Displays.IN_HAND;
            choice(R.string.opt_tv_role, R.string.opt_tv_role_hint, a.getResources().getStringArray(R.array.tv_roles), a.tvRole(), i -> {
                a.setTvRole(i);
                fill();
            });
        }
        if (a.padWindowWanted()) {
            String[] shapes = a.drcExtendApplies() ? new String[] {a.getString(R.string.drc_shape_fit), a.getString(R.string.drc_shape_stretch), a.getString(R.string.drc_shape_extend)}
                    : new String[] {a.getString(R.string.drc_shape_fit), a.getString(R.string.drc_shape_stretch)};
            usualNext = MenuRules.shape(usual("drc_shape", DrcShape.DEFAULT), a.drcExtendApplies());
            choice(a.padOnBottom() ? R.string.opt_drc_shape : R.string.opt_drc_shape_pad, a.drcExtendApplies() ? R.string.opt_drc_shape_hint : R.string.opt_drc_shape_hint_plain, shapes, a.drcShapeSetting(), i -> {
                a.setDrcShape(i);
                fill();
            });
        }
        if (a.levelMapApplies()) {
            boolean map = LevelHud.on(a.prefs);
            indentNext = true;
            usualNext = usual(LevelHud.MAP, true) ? 1 : 0;
            toggle(R.string.opt_level_map, a.padOnBottom() ? R.string.opt_level_map_hint : R.string.opt_level_map_hint_pad, map, on -> {
                a.setLevelMap(LevelHud.MAP, on);
                fill();
            });
            if (map) {
                indentNext = true;
                usualNext = 0;
                choice(R.string.opt_map_fps, R.string.opt_map_fps_hint, new String[] {"60", "30"}, a.mapRate(), a::setMapRate);
            }
        }
        if (!a.tv) {
            int usual = usual("screen_orientation", -1);
            usualNext = a.orientationOf(usual);
            if (usual < 0) unsetNext = "screen_orientation";
            choice(R.string.opt_orientation, R.string.opt_orientation_hint, a.getResources().getStringArray(R.array.orientation_modes),
                    a.screenOrientation(), a::setScreenOrientation);
        }
        int last = rows.getChildCount() - 1;
        if (rows.getChildAt(last).getTag() == HEADING) rows.removeViewAt(last);
    }

    private void advancedPage() {
        pageTitle(R.string.opt_page_advanced);
        if (GpuDrivers.supported())
            pageRow(R.string.opt_gpu_driver, R.string.opt_gpu_driver_hint, a.gpuDriverLabel(), this::gpuDriverPage);
        boolean vsync = MenuRules.vsyncLive(frameRate(frameRates()));
        usualNext = 0;
        toggle(R.string.opt_vsync, R.string.opt_vsync_hint, !vsync || Native.getOption("vsync") != 0, on -> a.setBool("vsync", on));
        if (!vsync) dimLast();
        usualNext = 1;
        toggle(R.string.opt_record_thread, R.string.opt_record_thread_hint, MenuRules.recordThread(a.prefs.getInt("record_thread", 0)),
                a::setRecordThread);
        toggle(R.string.opt_extra_thread, R.string.opt_extra_thread_hint, modBool("extra_thread", MenuRules.usualExtraThread()),
                a::setExtraThread);
        toggle(R.string.opt_cs_task_perf, R.string.opt_cs_task_perf_hint, modBool("cs_task_perf", true),
                on -> a.setTaskPerf(on, this::fill));
        toggle(R.string.opt_detailed_log, R.string.opt_detailed_log_hint, modBool("detailed_log", false), on -> a.setBool("detailed_log", on));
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

    private void soundTab() {
        group(R.string.opt_group_volume);
        volume(R.string.opt_music_volume, R.string.opt_music_volume_hint, "music_volume", MenuMusic::volume);
        volume(R.string.opt_effects_volume, R.string.opt_effects_volume_hint, "effects_volume", i -> {});
        volume(R.string.opt_background_volume, R.string.opt_background_volume_hint, "background_volume", i -> {});
        volume(R.string.opt_gamepad_volume, R.string.opt_gamepad_volume_hint, "gamepad_volume", i -> {});
        String[] boosts = new String[MenuRules.BOOST_MAX + 1];
        for (int i = 0; i < boosts.length; i++) boosts[i] = i == 0 ? a.getString(R.string.opt_off) : a.getString(R.string.opt_audio_boost_db, i);
        usualNext = 0;
        choice(row(R.string.opt_audio_boost, R.string.opt_audio_boost_hint), boosts, MenuRules.boost(a.prefs.getInt("audio_boost_db", 0)), false, i -> {
            a.prefs.edit().putInt("audio_boost_db", i).apply();
            Native.setOption("audio_boost_db", i);
            MenuMusic.boost(i);
            rows.removeCallbacks(reloadSounds);
            rows.postDelayed(reloadSounds, 400);
        });
        group(R.string.opt_group_speakers);
        toggle(R.string.opt_surround, R.string.opt_surround_hint, modBool("surround_sound", false), on -> a.setBool("surround_sound", on));
        submenu(R.string.opt_speaker_test, R.string.opt_speaker_test_hint, "", () -> SpeakerTest.start(a));
        toggle(R.string.opt_low_latency_audio, R.string.opt_low_latency_audio_hint, modBool("low_latency_audio", false),
                on -> a.prefs.edit().putBoolean("low_latency_audio", on).apply());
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
        usualNext = AppDensity.TEXT_DEFAULT;
        choice(R.string.opt_text_size, R.string.opt_text_size_hint, sizes, a.prefs.getInt("text_size", AppDensity.TEXT_DEFAULT), i -> {
            a.setTextSize(i);
            scaleText();
        });
        if (space) {
            usualNext = MenuArt.PAPER;
            choice(R.string.opt_menu_border, R.string.opt_menu_border_hint, a.getResources().getStringArray(R.array.menu_borders),
                    MenuArt.border(a.prefs), i -> MenuArt.setBorder(a.prefs, i));
        }
        if (!a.tv && a.faceDownOffered()) {
            group(R.string.opt_group_playing);
            toggle(R.string.opt_face_down, R.string.opt_face_down_hint, modBool("face_down", false), a::setFaceDown);
        }
        group(R.string.opt_group_files);
        submenu(R.string.opt_check_files, R.string.opt_check_files_hint, "", () -> GameCheck.ask(a, null));
        pageRow(R.string.folders_title, R.string.folders_hint, "", foldersPage);
        if (BuildConfig.UPDATES) {
            group(R.string.opt_group_updates);
            toggle(R.string.opt_auto_update, R.string.opt_auto_update_hint, modBool(Updater.AUTO, false),
                    on -> a.prefs.edit().putBoolean(Updater.AUTO, on).apply());
            submenu(a.getString(R.string.opt_check_updates), a.getString(R.string.opt_check_updates_hint, Updater.OWN), "", a.updater::ask);
            toggle(R.string.opt_update_pre, R.string.opt_update_pre_hint, modBool(Updater.PRE, false),
                    on -> a.prefs.edit().putBoolean(Updater.PRE, on).apply());
        }
        group(R.string.opt_group_trouble);
        if (MainActivity.safeStart) submenu(R.string.opt_normal_restart, R.string.opt_normal_restart_hint, "", a::askSwitchSafe);
        else {
            submenu(R.string.opt_restart, R.string.opt_restart_hint, "", a::askRestart);
            submenu(R.string.opt_safe_restart, R.string.opt_safe_restart_hint, "", a::askSwitchSafe);
        }
        deleteRow(R.string.opt_reset_settings, R.string.opt_reset_settings_hint, R.string.reset_settings_go, a::askResetSettings);
        group(R.string.opt_group_delete);
        String copy = a.gameCopy();
        deleteRow(R.string.opt_remove_game, (copy.isEmpty() ? "" : copy + "\n") + a.getString(R.string.opt_remove_game_hint), R.string.remove_game_go, a::askRemoveGame);
    }

    private final Runnable foldersPage = this::fillFolders;

    private void fillFolders() {
        pageTitle(R.string.folders_title);
        a.folderMenu = () -> {
            if (isShowing() && filledPage == foldersPage) fill();
        };
        for (int kind = 0; kind < FolderPage.LABELS.length; kind++) {
            final int k = kind;
            submenu(a.getString(FolderPage.LABELS[k]), a.folderPage.place(k), "", () -> a.folderPage.show(k));
        }
        java.util.List<Object[]> old = Folders.old(a);
        if (!old.isEmpty()) group(R.string.folder_old);
        for (Object[] o : old)
            if ((boolean) o[2]) submenu(a.getString(FolderPage.LABELS[(int) o[0]]), a.getString(R.string.folder_newer_files, a.folderPage.shown((java.io.File) o[1])), "", () -> a.folderPage.changeTo((int) o[0], (java.io.File) o[1]));
            else deleteRow(FolderPage.LABELS[(int) o[0]], a.folderPage.shown((java.io.File) o[1]), R.string.delete_save_go, () -> a.folderPage.deleteOld((int) o[0], (java.io.File) o[1]));
    }

    private static String[] conflicts(String key) {
        switch (key) {
            case "cheat_cards": return new String[]{"challenge_unpainted"};
            case "challenge_unpainted": return new String[]{"cheat_cards"};
            case "cheat_kamek": return new String[]{"challenge_kamek_hide", "challenge_kamek_purple"};
            case "challenge_kamek_hide":
            case "challenge_kamek_purple": return new String[]{"cheat_kamek"};
            case "cheat_hp": return new String[]{"challenge_enemy_dmg", "challenge_hp_drain"};
            case "challenge_hp_drain":
            case "challenge_enemy_dmg": return new String[]{"cheat_hp"};
            case "cheat_paint": return new String[]{"challenge_thing_paint"};
            case "challenge_thing_paint": return new String[]{"cheat_paint"};
            case "cheat_block": return new String[]{"challenge_unblockable"};
            case "challenge_unblockable": return new String[]{"cheat_block"};
            case "cheat_one_hit": return new String[]{"challenge_enemy_hp"};
            case "challenge_enemy_hp": return new String[]{"cheat_one_hit"};
            case "cheat_coins": return new String[]{"challenge_no_roshambo_coins", "challenge_defeat_coins"};
            case "challenge_defeat_coins":
            case "challenge_no_roshambo_coins": return new String[]{"cheat_coins"};
            default: return new String[0];
        }
    }

    private boolean modBool(String key, boolean def) {
        usualNext = usual(key, def) ? 1 : 0;
        return a.prefs.getBoolean(key, def);
    }

    private void setModBool(String key, boolean on) {
        a.setBool(key, on);
        if (on)
            for (String other : conflicts(key)) a.setBool(other, false);
    }

    private String onOff(String key) { return a.getString(a.prefs.getBoolean(key, false) ? R.string.opt_on : R.string.opt_off); }

    private void mods() {
        group(R.string.opt_group_modifiers);
        pageRow(R.string.opt_group_challenges, 0, onOff("challenges"), this::challengesPage);
        pageRow(R.string.opt_group_cheats, 0, onOff("cheats"), this::cheatsPage);

        group(R.string.opt_group_battles);
        usualNext = 0;
        choice(R.string.opt_battle_speed, R.string.opt_battle_speed_hint, new String[]{a.getString(R.string.opt_off), "×2", "×3"},
                Math.max(1, Math.min(3, a.prefs.getInt("battle_speed", 1))) - 1, i -> a.setCheatNumber("battle_speed", i + 1));
        toggle(R.string.opt_auto_flick, R.string.opt_auto_flick_hint, modBool("auto_flick", false), on -> a.setBool("auto_flick", on));
        toggle(R.string.opt_fast_cards, R.string.opt_fast_cards_hint, modBool("fast_cards", false), on -> a.setBool("fast_cards", on));
        toggle(R.string.opt_hp_bars, R.string.opt_hp_bars_hint, modBool("hp_bars", false), on -> a.setBool("hp_bars", on));
        toggle(R.string.opt_show_damage, R.string.opt_show_damage_hint, modBool("show_damage", false), on -> a.setBool("show_damage", on));
        toggle(R.string.opt_show_stats, R.string.opt_show_stats_hint, modBool("show_stats", false), on -> a.setBool("show_stats", on));
        toggle(R.string.opt_card_piles, R.string.opt_card_piles_hint, modBool("card_piles", true), on -> a.setBool("card_piles", on));
        toggle(R.string.opt_card_upgrades, R.string.opt_card_upgrades_hint, modBool("card_upgrades", true), on -> a.setBool("card_upgrades", on));

        group(R.string.opt_group_speech);
        toggle(R.string.opt_instant_text, R.string.opt_instant_text_hint, modBool("instant_text", false), on -> a.setBool("instant_text", on));
        toggle(rowText(a.getString(R.string.opt_talk_on, a.talkMark()), a.getString(R.string.opt_talk_on_hint, a.talkMark())), modBool("talk_on", false), on -> a.setBool("talk_on", on));

        group(R.string.opt_group_start);
        toggle(R.string.opt_skip_fade, R.string.opt_skip_fade_hint, modBool("skip_fade", true),
                on -> a.prefs.edit().putBoolean("skip_fade", on).apply());
        toggle(R.string.opt_intro_skip, R.string.opt_intro_skip_hint, modBool("intro_skip", false), on -> a.setBool("intro_skip", on));
        toggle(R.string.opt_skip_opening, R.string.opt_skip_opening_hint, modBool("skip_opening", false), on -> a.setBool("skip_opening", on));
        boolean shuffled = modBool("shuffle_cards", false);
        toggle(R.string.opt_shuffle, R.string.opt_shuffle_hint, shuffled, on -> {
            if (on && !a.prefs.contains("shuffle_number")) a.setCheatNumber("shuffle_number", new Random().nextInt(10000));
            a.setBool("shuffle_cards", on);
        });
        int game = a.started ? Native.getOption("shuffled_game") : -1;
        if (game > 0) note(a.getString(R.string.shuffle_this_game, String.format(java.util.Locale.ROOT, "%04d", game - 1)));
        else if (game == 0 && shuffled) note(a.getString(R.string.shuffle_not));
        for (int digit = 0, worth = 1000; shuffled && digit < 4; digit++, worth /= 10) {
            int number = a.prefs.getInt("shuffle_number", 0), at = number / worth % 10, size = worth;
            indentNext = true;
            choice(rowText(a.getString(R.string.opt_shuffle_digit, digit + 1), null), new String[]{"0", "1", "2", "3", "4", "5", "6", "7", "8", "9"}, at,
                    to -> a.setCheatNumber("shuffle_number", number + (to - at) * size));
        }

        boolean map = a.levelMapApplies() && LevelHud.on(a.prefs), cut = a.cutTopApplies();
        if (map || cut) group(R.string.opt_page_screen);
        if (map) {
            usualNext = 0;
            toggle(R.string.opt_level_map_all, R.string.opt_level_map_all_hint, LevelHud.all(a.prefs), on -> a.setLevelMap(LevelHud.ALL, on));
        }
        if (cut) {
            usualNext = usual("cut_top", true) ? 1 : 0;
            toggle(a.padOnBottom() ? R.string.opt_cut_top : R.string.opt_cut_top_pad, a.padOnBottom() ? R.string.opt_cut_top_hint : R.string.opt_cut_top_hint_pad, a.cutTopSetting(), a::setCutTop);
        }

        group(R.string.opt_group_third_party);
        note(a.getString(R.string.third_party_deprecated));
        int packsOn = ModPacks.countOn(a.baseDir(), a.prefs);
        pageRow(R.string.opt_packs, R.string.opt_packs_hint, packsOn > 0 ? a.getString(R.string.packs_on_count, packsOn) : "",
                this::packsPage);
    }

    private void challengesPage() {
        pageTitle(R.string.opt_group_challenges);
        boolean challenges = modBool("challenges", false);
        toggle(R.string.opt_challenges, 0, challenges, on -> a.setBool("challenges", on));
        if (!challenges) return;
        indentNext = true;
        toggle(R.string.opt_challenge_enemy_dmg, R.string.opt_challenge_enemy_dmg_hint, modBool("challenge_enemy_dmg", false), on -> setModBool("challenge_enemy_dmg", on));
        indentNext = true;
        toggle(R.string.opt_challenge_enemy_hp, R.string.opt_challenge_enemy_hp_hint, modBool("challenge_enemy_hp", false), on -> setModBool("challenge_enemy_hp", on));
        indentNext = true;
        toggle(R.string.opt_challenge_boss_paint, R.string.opt_challenge_boss_paint_hint, modBool("challenge_boss_paint", false), on -> setModBool("challenge_boss_paint", on));
        indentNext = true;
        toggle(R.string.opt_challenge_battle_sets, R.string.opt_challenge_battle_sets_hint, modBool("challenge_battle_sets", false), on -> setModBool("challenge_battle_sets", on));
        indentNext = true;
        toggle(R.string.opt_challenge_faster, R.string.opt_challenge_faster_hint, modBool("challenge_faster", false), on -> setModBool("challenge_faster", on));
        indentNext = true;
        toggle(R.string.opt_challenge_feints, R.string.opt_challenge_feints_hint, modBool("challenge_feints", false), on -> setModBool("challenge_feints", on));
        indentNext = true;
        toggle(R.string.opt_challenge_unblockable, R.string.opt_challenge_unblockable_hint, modBool("challenge_unblockable", false), on -> setModBool("challenge_unblockable", on));
        indentNext = true;
        toggle(R.string.opt_challenge_ambushes, R.string.opt_challenge_ambushes_hint, modBool("challenge_ambushes", false), on -> setModBool("challenge_ambushes", on));
        indentNext = true;
        toggle(R.string.opt_challenge_hp_drain, R.string.opt_challenge_hp_drain_hint, modBool("challenge_hp_drain", false), on -> setModBool("challenge_hp_drain", on));
        indentNext = true;
        toggle(R.string.opt_challenge_defeat_coins, R.string.opt_challenge_defeat_coins_hint, modBool("challenge_defeat_coins", false), on -> setModBool("challenge_defeat_coins", on));
        indentNext = true;
        toggle(R.string.opt_challenge_unpainted, R.string.opt_challenge_unpainted_hint, modBool("challenge_unpainted", false), on -> setModBool("challenge_unpainted", on));
        indentNext = true;
        toggle(R.string.opt_challenge_thing_paint, R.string.opt_challenge_thing_paint_hint, modBool("challenge_thing_paint", false), on -> setModBool("challenge_thing_paint", on));
        indentNext = true;
        toggle(R.string.opt_challenge_sleep_hammer, R.string.opt_challenge_sleep_hammer_hint, modBool("challenge_sleep_hammer", false), on -> setModBool("challenge_sleep_hammer", on));
        indentNext = true;
        toggle(R.string.opt_challenge_kamek_hide, R.string.opt_challenge_kamek_hide_hint, modBool("challenge_kamek_hide", false), on -> setModBool("challenge_kamek_hide", on));
        indentNext = true;
        toggle(R.string.opt_challenge_kamek_purple, R.string.opt_challenge_kamek_purple_hint, modBool("challenge_kamek_purple", false), on -> setModBool("challenge_kamek_purple", on));
        indentNext = true;
        toggle(R.string.opt_challenge_fewer_1up, R.string.opt_challenge_fewer_1up_hint, modBool("challenge_fewer_1up", false), on -> setModBool("challenge_fewer_1up", on));
        indentNext = true;
        toggle(R.string.opt_challenge_no_roshambo_coins, R.string.opt_challenge_no_roshambo_coins_hint, modBool("challenge_no_roshambo_coins", false), on -> setModBool("challenge_no_roshambo_coins", on));
    }

    private void cheatsPage() {
        pageTitle(R.string.opt_group_cheats);
        note(a.getString(R.string.cheats_backup));
        boolean cheats = modBool("cheats", false);
        toggle(R.string.opt_cheats, 0, cheats, on -> a.setBool("cheats", on));
        if (!cheats) return;
        indentNext = true;
        toggle(R.string.opt_cheat_strike, R.string.opt_cheat_strike_hint, modBool("cheat_strike", false), on -> setModBool("cheat_strike", on));
        indentNext = true;
        toggle(R.string.opt_cheat_one_hit, R.string.opt_cheat_one_hit_hint, modBool("cheat_one_hit", false), on -> setModBool("cheat_one_hit", on));
        indentNext = true;
        toggle(R.string.opt_cheat_attack, R.string.opt_cheat_attack_hint, modBool("cheat_attack", false), on -> setModBool("cheat_attack", on));
        indentNext = true;
        toggle(R.string.opt_cheat_level_damage, R.string.opt_cheat_level_damage_hint, modBool("cheat_level_damage", false), on -> setModBool("cheat_level_damage", on));
        indentNext = true;
        toggle(R.string.opt_cheat_block, R.string.opt_cheat_block_hint, modBool("cheat_block", false), on -> setModBool("cheat_block", on));
        indentNext = true;
        toggle(R.string.opt_cheat_no_oneshot, R.string.opt_cheat_no_oneshot_hint, modBool("cheat_no_oneshot", false), on -> setModBool("cheat_no_oneshot", on));
        indentNext = true;
        toggle(R.string.opt_cheat_boss_partners, R.string.opt_cheat_boss_partners_hint, modBool("cheat_boss_partners", false), on -> setModBool("cheat_boss_partners", on));
        indentNext = true;
        toggle(R.string.opt_cheat_partner_dmg, R.string.opt_cheat_partner_dmg_hint, modBool("cheat_partner_dmg", false), on -> setModBool("cheat_partner_dmg", on));
        indentNext = true;
        usualNext = 0;
        choice(R.string.opt_cheat_card_slots, R.string.opt_cheat_card_slots_hint, new String[]{a.getString(R.string.opt_off), "2", "3", "4"},
                Math.max(1, Math.min(4, a.prefs.getInt("cheat_card_slots", 1))) - 1, i -> a.setCheatNumber("cheat_card_slots", i + 1));
        indentNext = true;
        toggle(R.string.opt_cheat_kamek, R.string.opt_cheat_kamek_hint, modBool("cheat_kamek", false), on -> setModBool("cheat_kamek", on));
        indentNext = true;
        toggle(R.string.opt_cheat_flee, R.string.opt_cheat_flee_hint, modBool("cheat_flee", false), on -> setModBool("cheat_flee", on));
        indentNext = true;
        toggle(R.string.opt_cheat_spin, R.string.opt_cheat_spin_hint, modBool("cheat_spin", false), on -> setModBool("cheat_spin", on));
        indentNext = true;
        toggle(R.string.opt_cheat_hp, R.string.opt_cheat_hp_hint, modBool("cheat_hp", false), on -> setModBool("cheat_hp", on));
        indentNext = true;
        toggle(R.string.opt_cheat_hearts, R.string.opt_cheat_hearts_hint, modBool("cheat_hearts", false), on -> setModBool("cheat_hearts", on));
        indentNext = true;
        toggle(R.string.opt_cheat_mushrooms, R.string.opt_cheat_mushrooms_hint, modBool("cheat_mushrooms", false), on -> setModBool("cheat_mushrooms", on));
        indentNext = true;
        toggle(R.string.opt_unused_cards, R.string.opt_unused_cards_hint, modBool("unused_cards", UNUSED_CARDS), on -> setModBool("unused_cards", on));
        indentNext = true;
        toggle(R.string.opt_cheat_keep, R.string.opt_cheat_keep_hint, modBool("cheat_keep", false), on -> setModBool("cheat_keep", on));
        indentNext = true;
        toggle(R.string.opt_cheat_cards, R.string.opt_cheat_cards_hint, modBool("cheat_cards", false), on -> setModBool("cheat_cards", on));
        if (modBool("cheat_cards", false)) {
            indentNext = true;
            toggle(R.string.opt_cheat_things, R.string.opt_cheat_things_hint, modBool("cheat_things", false), on -> setModBool("cheat_things", on));
        }
        indentNext = true;
        toggle(R.string.opt_cheat_replicas, R.string.opt_cheat_replicas_hint, modBool("cheat_replicas", false), on -> setModBool("cheat_replicas", on));
        indentNext = true;
        toggle(R.string.opt_cheat_copies, R.string.opt_cheat_copies_hint, modBool("cheat_copies", false), on -> setModBool("cheat_copies", on));
        indentNext = true;
        toggle(R.string.opt_cheat_spin_things, R.string.opt_cheat_spin_things_hint, modBool("cheat_spin_things", false), on -> setModBool("cheat_spin_things", on));
        indentNext = true;
        toggle(R.string.opt_cheat_boss_spin, R.string.opt_cheat_boss_spin_hint, modBool("cheat_boss_spin", false), on -> setModBool("cheat_boss_spin", on));
        indentNext = true;
        toggle(R.string.opt_cheat_shop, R.string.opt_cheat_shop_hint, modBool("cheat_shop", false), on -> setModBool("cheat_shop", on));
        indentNext = true;
        toggle(R.string.opt_cheat_stock, R.string.opt_cheat_stock_hint, modBool("cheat_stock", false), on -> setModBool("cheat_stock", on));
        indentNext = true;
        toggle(R.string.opt_cheat_coins, R.string.opt_cheat_coins_hint, modBool("cheat_coins", false), on -> setModBool("cheat_coins", on));
        indentNext = true;
        toggle(R.string.opt_cheat_paint, R.string.opt_cheat_paint_hint, modBool("cheat_paint", false), on -> setModBool("cheat_paint", on));
        int[] times = {1, 2, 5, 10};
        indentNext = true;
        usualNext = 0;
        choice(R.string.opt_cheat_scraps, R.string.opt_cheat_scraps_hint, new String[]{a.getString(R.string.opt_off), "×2", "×5", "×10"},
                indexOf(times, a.prefs.getInt("cheat_scraps", 1)), i -> a.setCheatNumber("cheat_scraps", times[i]));
        indentNext = true;
        toggle(R.string.opt_cheat_level_paint, R.string.opt_cheat_level_paint_hint, modBool("cheat_level_paint", false), on -> setModBool("cheat_level_paint", on));
        indentNext = true;
        toggle(R.string.opt_cheat_fast_mario, R.string.opt_cheat_fast_mario_hint, modBool("cheat_fast_mario", false), on -> setModBool("cheat_fast_mario", on));
        indentNext = true;
        toggle(R.string.opt_cheat_leave_level, R.string.opt_cheat_leave_level_hint, modBool("cheat_leave_level", false), on -> setModBool("cheat_leave_level", on));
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
            ModPacks.Info info = ModPacks.describe(a, base, a.gameDir(), a.prefs, f);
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
        if (a.packsChanged()) {
            note(a.getString(R.string.packs_restart_note));
            if (a.statesWontLoad()) note(a.getString(R.string.packs_states_note));
            addAction(rows, R.string.packs_restart, a::restartForPacks);
        }
    }

    private void packsEdit(Runnable change, boolean refill) {
        change.run();
        if (refill) fill();
    }

    private String orderHeld;

    private void packOrder(java.util.List<String> order, java.util.Map<String, String> names) {
        heading(a.getString(R.string.packs_order), false);
        note(a.getString(R.string.packs_order_note, a.selectMark()));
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
        ModPacks.Info info = ModPacks.describe(a, base, a.gameDir(), a.prefs, folder);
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
        usualNext = 1;
        toggle(rowText(a.getString(R.string.opt_easy_buttons), a.getString(R.string.opt_easy_buttons_hint, GameFont.sign(InputMapper.word(a, a.inputMapper().mark(9))), GameFont.sign(InputMapper.word(a, a.inputMapper().mark(8))), directionName(13), directionName(12))),
                a.easyButtons(), on -> {
                    a.setEasyButtons(on);
                    fill();
                });
        usualNext = 0;
        choice(R.string.opt_button_pictures, R.string.opt_button_pictures_hint, a.getResources().getStringArray(R.array.button_pictures), a.buttonPictures(), a::setButtonPictures);
        InputDevice d = ControllerInfo.firstNotPassedOn();
        LinearLayout r = rowText(a.getString(R.string.opt_rumble),
                d == null ? a.tv ? null : a.getString(R.string.opt_rumble_hint) : a.getString(R.string.opt_rumble_hint_missing, d.getName()));
        rumbleButton(r);
        toggle(r, modBool("rumble", true), on -> {
            a.setRumble(on);
            fill();
        });
        if (a.prefs.getBoolean("rumble", true) && a.rumbler().adjustable()) {
            usualNext = Rumble.NORMAL;
            choice(row(R.string.opt_rumble_strength, 0), new String[] {a.getString(R.string.rumble_weak), a.getString(R.string.rumble_normal), a.getString(R.string.rumble_strong)}, a.rumbleStrength(), false,
                    a::setRumbleStrength);
        }
        if (!a.tv) touch();
        group(R.string.opt_group_keys);
        pageRow(R.string.opt_keys, R.string.opt_keys_hint, a.getString(a.inputMapper().usualKeys() ? R.string.opt_buttons_default : R.string.opt_buttons_custom), this::keysPage);
    }

    private void touch() {
        group(R.string.opt_group_touch);
        usualNext = OnscreenControls.UNTIL_TOUCHED;
        choice(rowText(a.getString(R.string.opt_onscreen), a.getString(a.easyButtons() ? R.string.opt_onscreen_hint_easy : R.string.opt_onscreen_hint, GameFont.sign(InputMapper.word(a, a.inputMapper().mark(9))))), a.getResources().getStringArray(R.array.onscreen_modes),
                OnscreenControls.mode(a.prefs, a.tv), a::setOnscreenMode);
        String[] styles = {a.getString(R.string.controls_classic), a.getString(R.string.controls_flexible)};
        usualNext = 0;
        choice(R.string.opt_controls_style, R.string.opt_controls_style_hint, styles, a.prefs.getInt("controls_style", 0), i -> {
            a.prefs.edit().putInt("controls_style", i).apply();
            a.applyControlsAppearance();
        });
        if (!touchLive()) dimLast();
        pageRow(R.string.opt_page_touch, R.string.opt_page_touch_hint, "", this::touchPage);
        if (!touchLive()) dimLast();
        if (a.menuButtonMoves()) {
            usualNext = DrcMenu.DEFAULT_PLACE;
            choice(R.string.opt_menu_place, a.padOnBottom() ? R.string.menu_button_bottom : R.string.menu_button_pad, a.getResources().getStringArray(R.array.menu_places),
                    a.menuPlace(), a::setMenuPlace);
        }
    }

    private String directionName(int i) {
        int code = a.inputMapper().map[i];
        return code >= KeyEvent.KEYCODE_DPAD_UP && code <= KeyEvent.KEYCODE_DPAD_RIGHT ? a.getResources().getStringArray(R.array.wiiu_buttons)[12 + code - KeyEvent.KEYCODE_DPAD_UP]
                : GameFont.sign(InputMapper.word(a, a.inputMapper().mark(i)));
    }

    private boolean touchLive() { return OnscreenControls.mode(a.prefs, a.tv) != OnscreenControls.NEVER; }

    private void touchPage() {
        pageTitle(R.string.opt_page_touch);
        boolean live = touchLive();
        submenu(R.string.opt_controls_edit, R.string.opt_controls_edit_hint, "", () -> {
            a.editControls();
            dismiss();
        });
        if (!live) dimLast();
        String[] sizes = new String[MainActivity.CONTROL_SIZES.length];
        int cur = 2;
        for (int i = 0; i < sizes.length; i++) {
            sizes[i] = Math.round(MainActivity.CONTROL_SIZES[i] * 100) + "%";
            if (Math.abs(MainActivity.CONTROL_SIZES[i] - a.prefs.getFloat("controls_scale", 1f)) < 0.01f) cur = i;
        }
        usualNext = 2;
        choice(R.string.opt_onscreen_size, R.string.opt_onscreen_size_hint, sizes, cur, i -> {
            a.prefs.edit().putFloat("controls_scale", MainActivity.CONTROL_SIZES[i]).apply();
            a.applyControlsAppearance();
        });
        if (!live) dimLast();
        if (Rumble.deviceVibrator(a) != null) {
            usualNext = 0;
            toggle(R.string.opt_touch_buzz, R.string.opt_touch_buzz_hint, a.prefs.getBoolean("touch_buzz", false), on -> a.prefs.edit().putBoolean("touch_buzz", on).apply());
            if (!live) dimLast();
        }
        toggle(R.string.opt_stick_follows, R.string.opt_stick_follows_hint, modBool("stick_follows", true), on -> {
            a.prefs.edit().putBoolean("stick_follows", on).apply();
            a.applyControlsAppearance();
        });
        if (!live) dimLast();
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
        pageRow(R.string.opt_sticks, R.string.opt_sticks_hint,
                a.getString(a.inputMapper().usualSticks() ? R.string.opt_buttons_default : R.string.opt_buttons_custom),
                this::sticksPage);
    }

    private StickPicture sticks;  // while its page shows
    private boolean hatHeld;

    private void sticksPage() {
        pageTitle(R.string.opt_sticks);
        String pad = a.padName();
        StickPicture picture = new StickPicture(getContext(), a.inputMapper());
        if (sticks != null) picture.show(sticks.pushed());
        sticks = picture;
        rows.addView(sticks, new LinearLayout.LayoutParams(-1, px(StickPicture.TALL)));
        note((pad != null ? a.getString(R.string.cs_buttons_for, pad) + "\n\n" : "") + a.getString(R.string.sticks_note));
        for (int side : new int[] {InputMapper.LEFT, InputMapper.RIGHT}) {
            group(side == InputMapper.LEFT ? R.string.stick_left : R.string.stick_right);
            stickRow(R.string.stick_dead, R.string.stick_dead_hint, side, 0, InputMapper.DEAD_MOST, 15);
            stickRow(R.string.stick_full, R.string.stick_full_hint, side + 1, InputMapper.FULL_LEAST, 100, 100);
        }
    }

    private void stickRow(int label, int hint, int which, int least, int most, int usual) {
        String[] steps = new String[(most - least) / InputMapper.STICK_STEP + 1];
        for (int i = 0; i < steps.length; i++) steps[i] = a.getString(R.string.opt_volume_percent, least + i * InputMapper.STICK_STEP);
        usualNext = (usual - least) / InputMapper.STICK_STEP;
        choice(row(label, hint), steps, (a.inputMapper().sticks[which] - least) / InputMapper.STICK_STEP, false, i -> a.setStick(which, least + i * InputMapper.STICK_STEP));
    }

    @Override
    public boolean dispatchGenericMotionEvent(android.view.MotionEvent e) {
        if (!InputMapper.isController(e.getDevice()) || e.getAction() != android.view.MotionEvent.ACTION_MOVE) return super.dispatchGenericMotionEvent(e);
        boolean used = a.inputMapper().stickUsed(e);
        if (sticks == null || !sticks.isAttachedToWindow()) return super.dispatchGenericMotionEvent(e);
        if (used) turnTo(e.getDevice());
        if (a.inputMapper().mapUser == e.getDeviceId()) sticks.show(InputMapper.pushed(e));
        boolean hat = e.getAxisValue(android.view.MotionEvent.AXIS_HAT_X) != 0 || e.getAxisValue(android.view.MotionEvent.AXIS_HAT_Y) != 0, was = hatHeld;
        hatHeld = hat;
        return !hat && !was || super.dispatchGenericMotionEvent(e);  // the sticks only: Android makes D-pad presses of what is left
    }

    /** the open page is about this controller from now on */
    private void turnTo(android.view.InputDevice d) {
        if (!InputMapper.isController(d) || a.inputMapper().mapUser == d.getId()) return;
        a.usePadMap(d);
        fill();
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
            if (page != null || tab == CONTROLS) fill();
        }
    };

    private void buttonValue(LinearLayout r, int code) { value(r, a.inputMapper().listName(a, code)); }

    private void value(LinearLayout r, String name) {
        GameUi.OutlinedText b = valueButton(name, false, true);
        values.put(b, new String[] {name});
        r.addView(b, new LinearLayout.LayoutParams(-2, valueH()));
    }

    private void pickButton(int i, String name) {
        InputMapper m = a.inputMapper();
        new GameDialog(getContext()).title(name)
                .message(a.getString(R.string.opt_buttons_press, name, m.placeName(a, m.map[i])))
                .button(R.string.opt_cancel, null)
                .captureButton((code, from) -> {
                    turnTo(from);
                    int loser = m.loses(i, code);
                    String[] names = PadRules.names(a);
                    if (loser == InputMapper.SETTINGS)
                        new GameDialog(getContext()).title(name).message(a.getString(R.string.button_settings_stay, m.listName(a, code), names[loser])).button(R.string.opt_ok, null).show();
                    else take(names, i, loser, loser < 0 ? null : m.waits(loser, i, code), c -> m.listName(a, c), code, () -> a.assignButton(i, code));
                })
                .show();
    }

    private void take(String[] names, int slot, int loser, int[] waits, java.util.function.IntFunction<String> mark, int code, Runnable assign) {
        Runnable go = () -> {
            assign.run();
            fill();
        };
        if (loser < 0) {
            go.run();
            return;
        }
        String words = a.getString(R.string.button_taken, mark.apply(code), names[loser], names[slot]);
        if (waits != null) words += "\n" + a.getString(R.string.button_back, names[loser], mark.apply(waits[0]), names[waits[1]]);
        new GameDialog(getContext()).title(names[slot]).message(words).button(R.string.opt_cancel, null).button(R.string.button_take, go).destructive().show();
    }

    private void buttonsPage() {
        pageTitle(R.string.opt_buttons);
        String pad = a.padName();
        InputMapper m = a.inputMapper();
        note((pad != null ? a.getString(R.string.cs_buttons_for, pad) + "\n\n" : "") + (a.easyButtons() ? a.getString(R.string.opt_buttons_note_easy) : a.getString(R.string.opt_buttons_note, GameFont.sign(m.listName(a, m.map[InputMapper.SETTINGS])))));
        String[] names = PadRules.names(a);
        for (int i = 0; i < InputMapper.SLOTS; i++) {
            final int n = i;
            slotHead(i);
            LinearLayout r = rowText(names[i], null);
            buttonValue(r, m.map[i]);
            r.setOnClickListener(x -> pickButton(n, names[n]));
        }
        submenu(R.string.opt_buttons_reset, 0, "", () -> { a.resetButtons(); fill(); });
    }

    private void keysPage() {
        pageTitle(R.string.opt_keys);
        note(a.getString(R.string.keys_note) + "\n\n" + a.getString(R.string.mouse_note));
        InputMapper m = a.inputMapper();
        String[] names = PadRules.names(a, false);
        for (int i = 0; i < InputMapper.SLOTS; i++) {
            final int n = i;
            slotHead(i);
            LinearLayout r = rowText(names[i], null);
            String name = InputMapper.keyName(a, m.keys[i]) + (i == 0 && m.spaceToo() ? ", " + InputMapper.keyName(a, KeyEvent.KEYCODE_SPACE) : "");
            value(r, name);
            r.setOnClickListener(x -> new GameDialog(getContext()).title(names[n])
                    .message(a.getString(R.string.opt_keys_press, names[n], InputMapper.keyName(a, m.keys[n])))
                    .button(R.string.opt_cancel, null)
                    .captureKey((code, from) -> {
                        int loser = m.losesKey(n, code);
                        take(names, n, loser, loser < 0 ? null : m.waitsKey(loser, n, code), c -> InputMapper.keyName(a, c), code, () -> a.assignKey(n, code));
                    })
                    .show());
        }
        submenu(R.string.opt_buttons_reset, 0, "", () -> { a.resetKeys(); fill(); });
    }

    private void slotHead(int slot) {
        if (slot == InputMapper.LEFT_UP) group(R.string.opt_sticks);
        if (slot != InputMapper.SAVE_STATE) return;
        group(R.string.opt_group_shortcuts);
        note(a.getString(R.string.shortcuts_note));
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
        LinearLayout r = new OptionRow(getContext(), px(ROW_GAP));
        r.setGravity(Gravity.CENTER_VERTICAL);
        r.setPadding(px(16), px(10), px(16), px(10));
        r.setMinimumHeight(px(58));
        r.setFocusable(true);
        r.setDefaultFocusHighlightEnabled(false);
        r.setBackground(states(new ColorDrawable(0), new GameUi.CursorCorners()));
        LinearLayout text = new LinearLayout(getContext());
        text.setOrientation(LinearLayout.VERTICAL);
        TextView t = menuText(true);
        t.setText(label);
        t.setTextColor(ink(GameUi.OPTION_TEXT));
        sp(t, ROW_TITLE);
        t.setTypeface(Typeface.create("sans-serif-medium", Typeface.NORMAL));
        text.addView(t, new LinearLayout.LayoutParams(-2, -2));
        if (hint != null) {
            TextView h = menuText(false);
            h.setText(hint);
            h.setTextColor(faint(GameUi.OPTION_HINT));
            sp(h, ROW_HINT);
            text.addView(h, new LinearLayout.LayoutParams(-2, -2));
        }
        text.setPadding(px(TEXT_INSET), 0, 0, 0);
        strip(text);
        for (LinearLayout l : new LinearLayout[] {r, text}) {
            l.setClipChildren(false);
            l.setClipToPadding(false);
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
        ((OptionRow) r).changed(toUsual(on ? 1 : 0, i -> set.set(i == 1)));
        GameUi.OutlinedText pill = GameUi.pill(getContext(), on);
        GameUi.sizeValue(pill, valueH());
        values.put(pill, new String[] {a.getString(R.string.opt_on), a.getString(R.string.opt_off)});
        r.addView(pill, new LinearLayout.LayoutParams(px(112), valueH()));
        r.setOnClickListener(v -> {
            if (!text.shown()) return;
            sound(MenuSounds.DECIDE); anchor = r; set.set(!on); fill();
        });
    }

    private void choice(int label, int hint, String[] values, int cur, IntSetter set) {
        choice(row(label, hint), values, cur, true, set);
    }

    private void choice(LinearLayout r, String[] values, int cur, IntSetter set) {
        choice(r, values, cur, true, set);
    }

    private void choice(LinearLayout r, String[] values, int cur, boolean wrap, IntSetter set) {
        int idx = Math.max(0, Math.min(values.length - 1, cur));
        ((OptionRow) r).changed(toUsual(idx, set));
        java.util.function.IntConsumer go = to -> {
            if (to == idx || !text.shown()) return;
            sound(MenuSounds.DECIDE); anchor = r; set.set(to); fill();
        };
        int h = valueH();
        GameUi.OutlinedText value = valueButton(values[idx], true, true);
        this.values.put(value, values);
        float[] at = {-1};
        r.setOnTouchListener((v, e) -> { at[0] = e.getX() - value.getLeft(); return false; });
        r.addView(value, new LinearLayout.LayoutParams(-2, h));
        r.setOnClickListener(v -> {
            boolean back = at[0] >= 0 && at[0] < value.getWidth() / 2f;
            at[0] = -1;
            go.accept(MenuRules.step(idx, values.length, back ? -1 : 1, wrap));
        });
        r.setOnKeyListener((v, code, e) -> {
            if (e.getAction() != KeyEvent.ACTION_DOWN) return false;
            int act = MenuRules.padKey(MenuRules.ROW_VALUE, padDx(code));
            if (act == MenuRules.PAD_DEC || act == MenuRules.PAD_INC) go.accept(MenuRules.step(idx, values.length, act == MenuRules.PAD_DEC ? -1 : 1, false));
            return act != MenuRules.PAD_NONE;
        });
    }

    private void volume(int label, int hint, String key, IntSetter live) {
        LinearLayout r = row(label, hint);
        GameUi.OutlinedText value = valueButton(a.getString(R.string.opt_volume_percent, 100), false, false);
        GameUi.SliderPill pill = new GameUi.SliderPill();
        value.setTextColor(MenuArt.FILL);
        value.outlines = null;
        value.outline = MenuArt.LABEL;
        value.setBackground(pill);
        values.put(value, new String[] {value.getText().toString()});
        int[] now = {MenuRules.volume(a.prefs.getInt(key, 100))};
        java.util.function.IntConsumer[] go = {null};
        resets = true;
        Runnable show = () -> {
            ((OptionRow) r).changed(now[0] == 100 ? null : () -> go[0].accept(100));
            value.setText(a.getString(R.string.opt_volume_percent, now[0]));
            pill.level(now[0]);
        };
        show.run();
        go[0] = to -> {
            if (to == now[0]) return;
            now[0] = to;
            a.prefs.edit().putInt(key, to).apply();
            Native.setOption(key, to);
            live.set(to);
            show.run();
            sound(MenuSounds.CURSOR);
        };
        r.addView(value, new LinearLayout.LayoutParams(-2, valueH()));
        value.setOnTouchListener(new View.OnTouchListener() {
            private final int slop = android.view.ViewConfiguration.get(getContext()).getScaledTouchSlop();
            private float from;
            private boolean held;

            @Override
            public boolean onTouch(View v, android.view.MotionEvent e) {
                int what = e.getActionMasked();
                if (what == android.view.MotionEvent.ACTION_DOWN) {
                    from = e.getX();
                    held = false;
                } else if (what == android.view.MotionEvent.ACTION_MOVE && !held && Math.abs(e.getX() - from) > slop) {
                    held = true;
                    v.getParent().requestDisallowInterceptTouchEvent(true);
                }
                if (held && what == android.view.MotionEvent.ACTION_MOVE || what == android.view.MotionEvent.ACTION_UP) go[0].accept(MenuRules.volumeAt(e.getX() / v.getWidth()));
                return true;
            }
        });
        r.setOnKeyListener((v, code, e) -> {
            int dx = padDx(code);
            if (dx == 0) return false;
            if (e.getAction() == KeyEvent.ACTION_DOWN) go[0].accept(MenuRules.volume(now[0] + dx * MenuRules.VOLUME_STEP));
            return true;
        });
    }

    private int valueH() { return px(48); }

    private int iconW() { return Math.round(valueH() * 1.3f); }

    private void sizeValues() {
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
        subRows.add(r);
        GameUi.OutlinedText b = valueButton(value, false, true);
        values.put(b, value.isEmpty() ? new String[0] : new String[] {value});
        r.addView(b, new LinearLayout.LayoutParams(value.isEmpty() ? iconW() : -2, valueH()));
        r.setOnClickListener(x -> {
            sound(MenuSounds.DECIDE);
            b.animate().translationX(px(10)).setDuration(70).withEndAction(() ->
                    b.animate().translationX(0).setDuration(90).withEndAction(open).start()).start();
        });
    }

    private void addAction(LinearLayout col, int label, Runnable run) {
        TextView b = barButton(a.getString(label), v -> run.run());
        LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(-1, valueH());
        lp.bottomMargin = px(12);
        col.addView(b, lp);
    }

    private TextView barButton(String text, View.OnClickListener click) {
        GameUi.OutlinedText b = GameUi.barButton(getContext(), text, click);
        GameUi.sizeValue(b, valueH());
        return b;
    }

    private Drawable slot(int fill, int stroke) { return GameUi.slot(getContext(), fill, stroke); }

    private static StateListDrawable states(Drawable normal, Drawable lit) { return GameUi.states(normal, lit); }
}
