package io.github.somecomputerguy.paintsplash;

import android.content.Context;
import android.graphics.Bitmap;
import android.graphics.Canvas;
import android.graphics.Paint;
import android.graphics.Rect;
import android.graphics.RectF;
import android.os.Handler;
import android.os.Looper;
import android.os.SystemClock;
import android.view.MotionEvent;
import android.view.accessibility.AccessibilityNodeInfo;
import android.view.accessibility.AccessibilityNodeProvider;

import java.io.File;
import java.nio.file.Files;
import java.util.ArrayList;
import java.util.List;
import java.util.concurrent.ExecutorService;
import java.util.concurrent.Executors;

final class DrcExtend {
    private DrcExtend() {}

    private static final int VERSION = 1;
    static final String[] COLOURS = {"ColorBefore", "ColorAfter"};
    static final int HUEY = 0, MARIO = 1, TOAD = 2, LUIGI = 3, PEACH = 4, PEEKER = 5;
    static final float GAME_X = 0.5f, GAME_Y = 0.487f, GAME_W = 518f / 1280f, GAME_H = 112f / 720f;
    static final float TALL_ASPECT = 1240f / 1080f, WIDE_ASPECT = 16f / 9f, TALL_REF = 1080f, WIDE_REF = 698f;
    static final float UNIT = 0.97f, BUTTON_W = 528f, BUTTON_H = 112f, BUTTON_LIFT = 56f, TOAD_SPACING = 167f, STAR_GAP = 130f;
    static final float MOVE = 1.2f, MORPH = 1.5f, FADE = 0.3f, TURN = 0.2f, LIGHT_BLUE = 0.3f, LIGHT_RAINBOW = 0.4f, FPS = 60f, TILE = 160f;
    static final float LOOP = 40f, PEEK_EVERY = 14f, PEEK_FIRST = 6f, PEEK_IN = 0.7f, PEEK_LOOK = 1.9f, PEEK_OUT = 0.7f, PEEK_SCALE = 0.9f;
    static final float[] STRAIGHTEN = {3f, 13f, 22f, 33f};
    static final float LOGO_BOB = 10f, LOGO_SWAY = 1.5f, HUEY_BOB = 12f, HUEY_SWAY = 4f, KAMEK_EVERY = 20f;
    static final int PAPERS = 8, CONFETTI = 24;

    static final int MENU_PLACE = 1;

    static boolean gameAtTop(boolean menuButtonBelow) { return menuButtonBelow; }

    static boolean applies(int shape, boolean tv) { return shape == DrcShape.EXTEND && !tv; }

    static boolean cover(float screen) { return screen >= 0; }

    static boolean held(float screen) { return screen < -2.5f; }

    static boolean cards(float screen) { return screen < -1.5f && !held(screen); }

    static final int BLACK = 0xFF;

    static int dark(int veil) { return veil >>> 24; }

    static boolean withButton(float screen) { return screen > 0.5f; }

    static float lerp(float a, float b, float t) { return a + (b - a) * t; }

    private static final float MAP_FADE = 0.4f, AT_ONCE = 100f;
    private static final int NONE = 0, FADING = 1, WHOLE = 2;
    private static final int CUT_BEFORE = 1, CUT_SHEET = 2;

    static float ease(float t) {
        t = Math.max(0f, Math.min(1f, t));
        return t * t * (3 - 2 * t);
    }

    static final class Layout {
        float w, h, t, r, logoW, logoY, toadsWith, spacing;
        final RectF button = new RectF();
    }

    static Layout layout(float w, float h) {
        Layout o = new Layout();
        o.w = w;
        o.h = h;
        o.t = Math.max(0f, Math.min(1f, (w / h - TALL_ASPECT) / (WIDE_ASPECT - TALL_ASPECT)));
        o.r = h / lerp(TALL_REF, WIDE_REF, o.t);
        o.logoW = Math.min(lerp(719f, 575f, o.t) * o.r, 0.8f * w);
        o.logoY = lerp(0.40f, 0.36f, o.t) * h;
        o.toadsWith = lerp(0.700f, 0.60f, o.t) * h;
        o.spacing = TOAD_SPACING * o.r;
        float[] p = pills(w, h);
        o.button.set(p[0], p[3], p[2], p[5]);
        return o;
    }

    static final float PILL_TALL = 1.1f;

    static float[] pills(float w, float h) {
        float t = Math.max(0f, Math.min(1f, (w / h - TALL_ASPECT) / (WIDE_ASPECT - TALL_ASPECT))), r = h / lerp(TALL_REF, WIDE_REF, t);
        float u = UNIT * r, bw = Math.min(BUTTON_W * u * lerp(PILL_TALL, 1f, t), 0.9f * w), bh = bw * BUTTON_H / BUTTON_W;
        float cy = h - (BUTTON_LIFT + lerp(52f, 40f, t)) * u;
        return new float[] {w / 2 - bw / 2, h - cy - bh / 2, w / 2 + bw / 2, cy - bh / 2, h - cy + bh / 2, cy + bh / 2};
    }

    static void topPill(float w, float h, float[] out) {
        float[] p = pills(w, h);
        out[0] = p[0];
        out[1] = p[1];
        out[2] = p[2];
        out[3] = p[4];
    }

    static void toGame(RectF button, float x, float y, float[] uv) {
        uv[0] = Math.max(0f, Math.min(1f, GAME_X + (x - button.centerX()) / button.width() * GAME_W));
        uv[1] = Math.max(0f, Math.min(1f, GAME_Y + (y - button.centerY()) / button.height() * GAME_H));
    }

    static final float LABEL_FADE = 0.25f;
    static final int SPACE_KEY = 10;
    static final float[][] CONFETTI_DRAWS = confetti();

    static float[][] confetti() {
        float[][] d = new float[CONFETTI][5];
        for (int i = 0; i < CONFETTI; i++) {
            java.util.Random q = new java.util.Random(0xC0F + i * 31L);
            for (int k = 0; k < 5; k++) d[i][k] = q.nextFloat();
        }
        return d;
    }

    static float spaceShift(float scrollTex, float scale, float period) { return (scrollTex / scale) % period; }

    static float openTarget(float screen) { return cover(screen) && withButton(screen) ? 1 : 0; }


    static final class Entry {
        static final int PATIENCE = 1500, REVEAL = 250;
        private long black, until;
        private boolean held;
        private int rgb;

        int veil(int game, boolean loading, long now) {
            if (dark(game) == BLACK) {
                black = now;
                rgb = game & 0xFFFFFF;
                held = false;
                until = 0;
                return game;
            }
            if (loading && now - black < PATIENCE && (held || now - black < REVEAL)) {
                held = true;
                until = now + REVEAL;
                return BLACK << 24 | rgb;
            }
            if (now >= until) return game;
            held = false;
            int left = Math.round(BLACK * (until - now) / (float) REVEAL);
            return left > dark(game) ? left << 24 | rgb : game;
        }
    }

    static final class Motion {
        float shown, button = 1, bands = 1, rainbow, open;
        boolean wasRainbow, plain;
        float rainbowFrom;

        void reset() {
            shown = rainbow = open = rainbowFrom = 0;
            button = bands = 1;
            wasRainbow = false;
        }

        void step(float screen, float dt, float now) {
            boolean on = cover(screen), with = withButton(screen);
            open = toward(open, openTarget(screen), dt / LABEL_FADE);
            shown = toward(shown, on ? 1 : 0, dt / TURN);
            if (!on) return;
            button = toward(button, with ? 1 : 0, dt / MOVE);
            rainbow = toward(rainbow, with || plain ? 0 : 1, dt / MORPH);
            if (!with && !wasRainbow) rainbowFrom = now;
            wasRainbow = !with;
        }

        void title(boolean open, float dt) { bands = toward(bands, open ? 0 : 1, dt / FADE); }

        static float toward(float v, float target, float by) { return v < target ? Math.min(target, v + by) : Math.max(target, v - by); }
    }

    static void colour(MenuArt.Space s, float[] level, float rainbow, float since, float[] out) {
        float w = ease(rainbow);
        for (int i = 0; i < 6; i++) out[i] = (1 - w) * level[i];
        MenuArt.sample(s, 1, Math.max(0, since) * FPS, w, out);
    }

    static int[] order(int n) {
        int[] o = new int[n];
        for (int i = 0; i < n; i++) o[i] = i;
        java.util.Random r = new java.util.Random(0x110A);
        for (int i = n - 1; i > 0; i--) {
            int j = r.nextInt(i + 1), k = o[i];
            o[i] = o[j];
            o[j] = k;
        }
        return o;
    }

    static float[] peek(int k, float into, float w, float h) {
        if (into < 0 || into >= PEEK_IN + PEEK_LOOK + PEEK_OUT) return null;
        java.util.Random r = new java.util.Random(0x9EE4L + k * 7919L);
        float p = into < PEEK_IN ? ease(into / PEEK_IN) : into < PEEK_IN + PEEK_LOOK ? 1 : 1 - ease((into - PEEK_IN - PEEK_LOOK) / PEEK_OUT);
        int edge = k % 4;
        float pos = r.nextFloat(), x, y;
        if (edge == 0 || edge == 2) {
            x = edge == 0 ? 0 : w;
            y = lerp(0.22f, 0.55f, pos) * h;
        } else if (edge == 1) {
            x = lerp(0.36f, 0.64f, pos) * w;
            y = 0;
        } else {
            boolean left = r.nextBoolean();
            x = (left ? lerp(0.22f, 0.30f, pos) : lerp(0.70f, 0.78f, pos)) * w;
            y = h;
        }
        return new float[] {edge, x, y, p};
    }

    static final class Art {
        MenuArt.Space space;
        Bitmap logo, glow;
        float glowPad;
        final Bitmap[] stars = new Bitmap[6], papers = new Bitmap[PAPERS];
        final List<MenuLineup.Figure> cast = new ArrayList<>(), peekers = new ArrayList<>();
        final MenuLineup.Figure[] role = new MenuLineup.Figure[PEEKER];
        final List<MenuLineup.Figure> toads = new ArrayList<>();
        int[] order;
    }

    static Art parse(List<String> lines) {
        float pad = MenuLineup.glow(lines);
        List<MenuLineup.Figure> all = pad < 0 ? null : MenuLineup.figures(lines, 1, PEEKER);
        if (all == null) return null;
        Art a = new Art();
        a.glowPad = pad;
        a.cast.addAll(all);
        for (MenuLineup.Figure f : all) {
            if (f.row == PEEKER) a.peekers.add(f);
            else if (f.row == TOAD) a.toads.add(f);
            else a.role[f.row] = f;
        }
        for (int i = 0; i < PEEKER; i++)
            if (i != TOAD && a.role[i] == null) return null;
        a.order = order(a.peekers.size());
        return a.toads.isEmpty() || a.peekers.isEmpty() ? null : a;
    }

    private static MenuArt.Space space(File dir) throws java.io.IOException {
        File twist = new File(dir, "twist.txt");
        MenuArt.Space s = twist.isFile() ? MenuArt.parse(Files.readAllLines(twist.toPath()), COLOURS) : null;
        if (s == null) return null;
        int[] box = new int[4];
        s.tint = MenuArt.read(new File(dir, "tint.img"), box);
        s.mask = MenuArt.read(new File(dir, "mask.img"), box);
        return s.tint == null || s.mask == null ? null : s;
    }

    static MenuArt.Space space(File filesDir, String gameDir) {
        Art now = get();
        if (now != null) return now.space;
        try {
            return WORK.submit(() -> ready(filesDir, gameDir) ? space(dir(filesDir)) : null).get();
        } catch (InterruptedException | java.util.concurrent.ExecutionException e) {
            android.util.Log.w("paintsplash", "GamePad art: cannot load the pattern", e);
            return null;
        }
    }

    static Art load(File dir) throws java.io.IOException {
        File txt = new File(dir, "drc.txt");
        if (!txt.isFile()) return null;
        Art a = parse(Files.readAllLines(txt.toPath()));
        MenuArt.Space s = space(dir);
        if (a == null || s == null) return null;
        int[] box = new int[4];
        a.space = s;
        a.logo = MenuArt.read(new File(dir, "logo.img"), box);
        a.glow = MenuArt.read(new File(dir, "glow.img"), box);
        for (int i = 0; i < a.stars.length; i++) a.stars[i] = MenuArt.read(new File(dir, "star" + i + ".img"), box);
        for (int i = 0; i < a.papers.length; i++) a.papers[i] = MenuArt.read(new File(dir, "paper" + i + ".img"), box);
        if (a.logo == null || a.glow == null || !MenuLineup.images(dir, a.cast)) return null;
        for (Bitmap b : a.stars) if (b == null) return null;
        for (Bitmap b : a.papers) if (b == null) return null;
        return a;
    }

    private static final ExecutorService WORK = Executors.newSingleThreadExecutor(r -> {
        Thread t = new Thread(r, "drc-extend");
        t.setPriority(Thread.MIN_PRIORITY);
        return t;
    });
    private static Art art;
    private static int generation;

    static File dir(File filesDir) { return new File(filesDir, "drc_art/v" + VERSION); }

    static String sourceKey(String gameDir) {
        String c = gameDir + "/content/Graphics/";
        return GameIcons.sourceKey(c + "UI/Bg", c + "UI/Title", c + "UI/Fld", c + "UI/Eyecatch", c + "Character/Enemy", c + "Character/Npc", c + "Character/Player");
    }

    private static boolean ready(File filesDir, String gameDir) {
        return MenuArt.fresh(dir(filesDir), sourceKey(gameDir), "GamePad art", d -> Native.buildDrcArt(gameDir, d), false);
    }

    static void build(MainActivity a) {
        File files = a.getFilesDir();
        String game = a.gameDir();
        WORK.execute(() -> {
            try {
                ready(files, game);
            } catch (Throwable e) {
                android.util.Log.w("paintsplash", "GamePad art: cannot build", e);
            }
        });
    }

    static synchronized Art get() { return art; }

    private static MenuLineup.Figure[] pair(List<MenuLineup.Figure> all) {
        int n = all.size(), one = (int) (Math.random() * n), other = n > 1 ? (one + 1 + (int) (Math.random() * (n - 1))) % n : one;
        return new MenuLineup.Figure[] {all.get(one), all.get(other)};
    }

    static MenuLineup.Figure[] peekers(File dir) throws java.io.IOException {
        File txt = new File(dir, "drc.txt");
        if (!txt.isFile()) return null;
        List<String> lines = Files.readAllLines(txt.toPath());
        List<MenuLineup.Figure> all = MenuLineup.glow(lines) < 0 ? null : MenuLineup.figures(lines, 1, PEEKER);
        if (all == null) return null;
        List<MenuLineup.Figure> some = new ArrayList<>(all);
        some.removeIf(f -> f.row != PEEKER);
        if (some.isEmpty()) return null;
        MenuLineup.Figure[] two = pair(some);
        for (MenuLineup.Figure f : two) if (!MenuLineup.images(dir, f)) return null;
        return two;
    }

    static void peekers(MainActivity a, java.util.function.Consumer<MenuLineup.Figure[]> got) {
        Art now = get();
        if (now != null) {
            got.accept(pair(now.peekers));
            return;
        }
        File files = a.getFilesDir();
        String game = a.gameDir();
        WORK.execute(() -> {
            MenuLineup.Figure[] two = null;
            try {
                if (ready(files, game)) two = peekers(dir(files));
            } catch (Throwable e) {
                android.util.Log.w("paintsplash", "GamePad art: cannot load the peekers", e);
            }
            if (two == null) return;
            MenuLineup.Figure[] done = two;
            new Handler(Looper.getMainLooper()).post(() -> got.accept(done));
        });
    }

    static final class Hang {
        static final float LEAN = 6f, MOST = 1.2f, LEAST = 0.6f;
        static final int CAST = 35, ASLEEP = 21;
        static final List<Integer> LOW_EYES = java.util.Arrays.asList(5, 6, 14, 20);
        MenuLineup.Figure who;
        final RectF at = new RectF();
        private float wait = PEEK_FIRST, into, lean, scale, x, turn, up;
        private int next = (int) (Math.random() * CAST);
        private List<MenuLineup.Figure> seen;
        private RectF[] outlines;

        void rest() {
            who = null;
            wait = Math.max(wait, PEEK_FIRST);
        }

        static float turn(int i, int of) { return of == CAST && LOW_EYES.contains(i) ? 20f : 30f; }

        static float up(MenuLineup.Figure f, float turn) { return Math.max(turn < 30 ? 0.18f * f.tall : 0.32f * f.tall, f.wide / 2 * (float) Math.tan(Math.toRadians(turn))); }

        static RectF outline(MenuLineup.Figure f, float turn) {
            RectF o = new RectF();
            float up = up(f, turn);
            for (Bitmap b : f.img) {
                int w = b.getWidth(), h = b.getHeight();
                int[] row = new int[w];
                for (int y = 0; y < h; y++) {
                    b.getPixels(row, 0, w, 0, y, w, 1);
                    int first = 0, last = w - 1;
                    while (first < w && row[first] >>> 24 < 8) first++;
                    while (last > first && row[last] >>> 24 < 8) last--;
                    if (first == w) continue;
                    float down = h - y - up;
                    for (int k = 0; k <= 2; k++) {
                        double a = Math.toRadians(turn + LEAN * k / 2);
                        float cos = (float) Math.cos(a), sin = (float) Math.sin(a), left = first - w / 2f, right = Math.min(last + 1 - w / 2f, (down * cos + 1) / sin);
                        if (left > right) continue;
                        o.set(Math.min(o.left, left * cos + (down - 1) * sin - 1), 0, Math.max(o.right, right * cos + down * sin + 1), Math.max(o.bottom, down * cos - left * sin + 1));
                    }
                }
            }
            return o;
        }

        static float scale(RectF outline, RectF free, float unit) {
            float s = Math.min(MOST * unit, Math.min(free.width() / outline.width(), free.height() / outline.bottom));
            return s < LEAST * unit ? 0 : s;
        }

        void step(float dt, boolean calm, RectF free, float unit, List<MenuLineup.Figure> all, int[] order) {
            if (who != null) {
                into += dt;
                if (!free.contains(at) && into < PEEK_IN + PEEK_LOOK) into = PEEK_IN + PEEK_LOOK + PEEK_OUT * (1 - Math.min(1, into / PEEK_IN));
                lean = Motion.toward(lean, into > PEEK_IN && into < PEEK_IN + PEEK_LOOK ? 1 : 0, dt / PEEK_OUT);
                if (into >= PEEK_IN + PEEK_LOOK + PEEK_OUT) who = null;
                return;
            }
            wait = Math.max(0, wait - dt);
            if (wait > 0 || !calm) return;
            if (seen != all) {
                seen = all;
                outlines = new RectF[all.size()];
            }
            int k = order[next++ % order.length];
            if (free.isEmpty() || k == ASLEEP && order.length == CAST) return;
            turn = turn(k, order.length);
            RectF o = outlines[k] == null ? outlines[k] = outline(all.get(k), turn) : outlines[k];
            scale = scale(o, free, unit);
            if (scale == 0) return;
            who = all.get(k);
            up = up(who, turn);
            x = free.centerX() - scale * o.centerX();
            at.set(x + scale * o.left, 0, x + scale * o.right, scale * o.bottom);
            into = lean = 0;
            wait = PEEK_EVERY - PEEK_IN - PEEK_LOOK - PEEK_OUT;
        }

        void draw(Canvas c, Paint paint) {
            if (who == null) return;
            float in = into < PEEK_IN ? ease(into / PEEK_IN) : into < PEEK_IN + PEEK_LOOK ? 1 : 1 - ease((into - PEEK_IN - PEEK_LOOK) / PEEK_OUT);
            c.save();
            c.translate(x, (in - 1) * at.bottom);
            c.rotate(180 - turn - LEAN * ease(lean));
            MenuLineup.figure(c, who.img[who.walk.image(Math.max(0, into - PEEK_IN) * FPS)], 0, up * scale, scale, true, paint);
            c.restore();
        }
    }

    static float[] menuPeek(float into, float h0, float h1, float pos) {
        float in = into < 0 ? 0 : into < PEEK_IN ? ease(into / PEEK_IN) : 1;
        return new float[] {lerp(h0, h1, pos), in};
    }

    static synchronized void release() {
        generation++;
        art = null;
    }

    static void prepare(MainActivity a, Runnable whenDone) {
        File files = a.getFilesDir();
        String game = a.gameDir();
        int gen;
        synchronized (DrcExtend.class) {
            if (art != null) {
                whenDone.run();
                return;
            }
            gen = generation;
        }
        WORK.execute(() -> {
            Art got = null;
            try {
                synchronized (DrcExtend.class) {
                    if (gen != generation) return;
                    got = art;
                }
                if (got == null && ready(files, game)) got = load(dir(files));
            } catch (Throwable e) {
                android.util.Log.w("paintsplash", "GamePad art: cannot load", e);
            }
            synchronized (DrcExtend.class) {
                if (gen != generation || got == null) return;
                art = got;
            }
            new Handler(Looper.getMainLooper()).post(whenDone);
        });
    }

    interface Touch {
        void send(boolean down, float u, float v);
    }

    interface Settings {
        void down();

        void open();

        float seen();

        default void covered(int rgb) {}

        default boolean drawn() { return true; }

        default int passed() { return 0; }

        default void alone(boolean on) {}
    }

    static final class Curtain {
        static final int LIFT_MS = 50;
        private long lifted = -LIFT_MS;
        private boolean down, seen;

        void drop() {
            down = true;
            seen = false;
        }

        boolean down() { return down; }

        float step(boolean ready, long now) {
            if (down && ready) {
                down = false;
                lifted = seen ? now : now - LIFT_MS;
            }
            if (down) seen = true;
            return down ? 1 : Math.max(0, 1 - (now - lifted) / (float) LIFT_MS);
        }
    }

    static final float EDGE = 0.7f;
    private static final int CARD_BLUE = 0xFF1B66B7;

    static float edgeHeight(float w, float h, float oldW, float oldH) { return EDGE * oldH * Math.min(w / 16, h / 9) / Math.min(oldW / 16, oldH / 9); }

    static int darker(int then, int now) {
        int by = dark(now) - dark(then);
        return by <= 0 ? 0 : Math.round(BLACK * by / (float) (BLACK - dark(then))) << 24 | now & 0xFFFFFF;
    }

    private static final int MAP_PAPER = 0xE6D9B4;

    static int backing(float[] page, float light, boolean map, int veil) {
        int rgb = 0;
        for (int i = 0; i < 3; i++) {
            int shift = 16 - 8 * i;
            float own = map ? MAP_PAPER >> shift & 0xFF : 255 * lerp((float) Math.pow(Math.max(0, Math.min(1, (page[i] + page[i + 3]) / 2)), 1 / 2.2), 1, light);
            rgb |= Math.round(lerp(own, veil >> shift & 0xFF, dark(veil) / (float) BLACK)) << shift;
        }
        return rgb;
    }

    static final class View extends android.view.View {
        private Art a;
        private MenuArt.Art look;
        private float lastAspect = 16f / 9f;
        private final float[] pic = new float[4], uv = new float[2], colours = new float[6];
        private final Motion motion = new Motion();
        private final LevelColour.Ease level = new LevelColour.Ease();
        private final MenuArt.Pacer pacer = new MenuArt.Pacer(this::pace, true);
        private final CanvasLook looks = new CanvasLook();
        private long drawn;
        private boolean compared, asked;
        private int unlooked, unshown;
        private final Touch touch;
        private final Settings settings;
        private boolean settingsHere, settingsSlide, settingsDown, buttonBelow;
        private final RectF top = new RectF();
        private final Paint paint = new Paint(Paint.FILTER_BITMAP_FLAG), label = new Paint(Paint.ANTI_ALIAS_FLAG), fill = new Paint(), cacheFill = new Paint();
        private final android.graphics.RenderNode space = new android.graphics.RenderNode("extend-space");
        private final float[] spaceKey = new float[SPACE_KEY], lastKey = new float[SPACE_KEY], recorded = new float[SPACE_KEY];
        private float scrollX, scrollY;
        private final RectF at = new RectF();
        private android.graphics.RuntimeShader shader, cacheShader;
        private Layout o;
        private long start, last;
        private int pointer = -1;
        private boolean down;
        private LevelHud hud;
        private float map, screen = -1, behindCover = -1;
        private int reported, lastDark;
        private boolean leaving, arriving, opening, fresh = true, newMap, mapSeen;
        private final Entry entry = new Entry();
        private final LevelEntry levelEntry = new LevelEntry();
        private final Hang hang = new Hang();

        View(Context c, Touch touch, Settings settings) {
            super(c);
            this.touch = touch;
            this.settings = settings;
            setVisibility(GONE);
        }

        void hud(LevelHud h) {
            if (hud != null) hud.close();
            hud = h;
            map = 0;
            newMap = h != null;
            mapChanged();
        }

        private static final int WAIT_MS = 1000, SETUP_MS = 5000, PASSED_MS = 200;
        private boolean waiting = true, linePending;
        private long waitUntil;
        private Runnable there;

        void whenThere(Runnable r) { there = r; }

        void await(boolean line) {
            linePending = line;
            if (!waiting) return;
            if (waitUntil == 0) waitUntil = SystemClock.uptimeMillis() + (there == null ? WAIT_MS : SETUP_MS);
            if (a == null && !behind) setVisibility(VISIBLE);
            invalidate();
        }

        boolean waits() {
            if (!waiting || waitUntil == 0) return false;
            if ((a == null || linePending) && SystemClock.uptimeMillis() < waitUntil) return true;
            waiting = false;
            fresh = a != null;
            if (there != null) post(there);
            there = null;
            return false;
        }

        void mapChanged() {
            removeCallbacks(goOn);
            if (!behind || a == null || hud == null || getWidth() == 0) {
                invalidate();
                return;
            }
            if (!cover(Native.drcScreen())) return;
            if (hud.ready(getWidth(), getHeight())) map = 1;
            if (hud.working()) postDelayed(goOn, GO_ON_MS);
        }

        private static final int GO_ON_MS = 100;
        private final Runnable goOn = this::mapChanged;  // the map is made ready behind the settings too

        void spare() {
            if (hud != null) hud.spare();
        }

        @Override
        protected void onDetachedFromWindow() {
            super.onDetachedFromWindow();
            if (hud != null) hud.close();
            hud = null;
            map = 0;
            report(NONE);
        }

        private static final int ALONE_MS = 500;
        private long wholeSince;
        private boolean alone;

        void newSurface() {
            wholeSince = 0;
            alone = false;
        }

        private void alone(boolean whole) {
            long now = SystemClock.uptimeMillis();
            if (!whole) wholeSince = 0;
            else if (wholeSince == 0) wholeSince = now;
            boolean on = whole && now - wholeSince >= ALONE_MS;
            if (on == alone) return;
            alone = on;
            settings.alone(on);
        }

        private void report(int state) {
            alone(state == WHOLE && !curtain.down() && !levelEntry.active());
            if (state == reported) return;
            reported = state;
            Native.drcCover(state);
        }

        private boolean onMap() { return map > 0.5f && over(); }

        private boolean over() { return a != null && cover(screen); }

        void show(Art art, MenuArt.Art button, float[] picture) {
            if (art == null || picture == null) {
                a = null;
                shader = cacheShader = null;
                cacheFill.setShader(null);
                space.discardDisplayList();
                motion.reset();
                level.reset();
                screen = behindCover = -1;
                lastDark = 0;
                leaving = false;
                end();
                report(NONE);
                setVisibility(GONE);
                return;
            }
            if (art != a) {
                fresh |= behind;
                a = art;
                motion.reset();
                level.reset();
                fill.setShader(shader = shader(art.space));
                cacheFill.setShader(cacheShader = shader(art.space));
                space.discardDisplayList();
                start = last = SystemClock.uptimeMillis();
            }
            look = button;
            System.arraycopy(picture, 0, pic, 0, 4);
            setVisibility(behind ? INVISIBLE : VISIBLE);
            mapChanged();
        }

        private static android.graphics.RuntimeShader shader(MenuArt.Space s) {
            android.graphics.RuntimeShader r = new android.graphics.RuntimeShader(MenuArt.SHADER);
            r.setInputShader("tint", MenuArt.SpaceDrawable.tiled(s.tint));
            r.setInputShader("mask", MenuArt.SpaceDrawable.tiled(s.mask));
            return r;
        }

        @Override
        protected void onSizeChanged(int w, int h, int ow, int oh) {
            o = null;
            lastAspect = 0;
            hang.rest();
            mapChanged();
        }

        private final Curtain curtain = new Curtain();
        private Bitmap edge;
        private float edgeW, edgeH;
        private int edgeVeil;

        boolean wantsEdge() { return a != null && !behind && !curtain.down() && cards(Native.drcScreen()) && dark(Native.drcFade()) < BLACK; }

        void turned(Bitmap from, int oldW, int oldH) {
            alone(false);
            if (a == null) return;
            if (!curtain.down()) {
                edge = from;
                edgeW = oldW;
                edgeH = oldH;
                edgeVeil = from == null ? 0 : Native.drcFade();
            }
            curtain.drop();
            invalidate();
        }

        private void drawCurtain(Canvas c, float alpha, float top, int veil) {
            int w = getWidth(), h = getHeight(), layer = alpha < 1 ? c.saveLayerAlpha(0, 0, w, h, Math.round(255 * alpha)) : c.save();
            if (cards(behindCover)) {
                c.drawColor(edge == null ? CARD_BLUE : edge.getPixel(0, 0) | 0xFF000000);
                if (edge != null) {
                    at.set(0, h - edgeHeight(w, h, edgeW, edgeH), w, h);
                    c.drawBitmap(edge, null, at, paint);
                    veil = darker(edgeVeil, veil);
                }
            } else {
                if (motion.bands > 0) c.clipRect(pic[0], top, pic[0] + pic[2], top + pic[3]);
                drawSpace(c);
            }
            c.drawColor(veil);
            c.restoreToCount(layer);
        }

        private boolean behind, cutSheet;

        @Override
        public void onVisibilityAggregated(boolean visible) {
            super.onVisibilityAggregated(visible);
            hang.rest();
        }

        void behind(boolean on) {
            behind = on;
            if (on) report(NONE);
            if (a != null) setVisibility(on ? INVISIBLE : VISIBLE);
            mapChanged();
        }

        boolean covered() { return a != null && motion.shown > 0.5f; }

        boolean settled() { return a != null && !waiting && (over() ? motion.shown >= 1 && (hud == null || map >= 1 && !hud.loading(getWidth(), getHeight())) : cards(screen) || Native.drcTitle() != 0); }

        void settingsHere(boolean on, boolean slide, float[] topSpot, boolean below) {
            if (topSpot != null) top.set(topSpot[0], topSpot[1], topSpot[2], topSpot[3]);
            if (settingsHere == (on || slide) && settingsSlide == slide && buttonBelow == below) return;
            settingsHere = on || slide;
            settingsSlide = slide;
            buttonBelow = below;
            settingsDown = false;
            invalidate();
        }

        private RectF gameSpot() { return onMap() ? hud.game : gameAtTop(buttonBelow) ? top : o.button; }

        private RectF settingsSpot() { return onMap() ? hud.settings : o.button; }

        private boolean settingsLive() { return a != null && o != null && settingsHere && !settingsSlide && settings.seen() > 0.5f && (over() || !cards(behindCover)) && MenuArt.hasButton(look); }

        private static final int SETTINGS_NODE = 1, GAME_NODE = 2;

        private boolean gameNode() { return onMap() && buttonLive(); }

        private boolean live(int id) { return id == SETTINGS_NODE ? settingsLive() : id == GAME_NODE && gameNode(); }

        private final AccessibilityNodeProvider nodes = new AccessibilityNodeProvider() {
            @Override
            public AccessibilityNodeInfo createAccessibilityNodeInfo(int id) {
                if (id == HOST_VIEW_ID) {
                    AccessibilityNodeInfo all = new AccessibilityNodeInfo(View.this);
                    onInitializeAccessibilityNodeInfo(all);
                    if (settingsLive()) all.addChild(View.this, SETTINGS_NODE);
                    if (gameNode()) all.addChild(View.this, GAME_NODE);
                    return all;
                }
                if (!live(id)) return null;
                AccessibilityNodeInfo n = new AccessibilityNodeInfo(View.this, id);
                Rect r = new Rect();
                (id == GAME_NODE ? hud.game : settingsSpot()).roundOut(r);
                int[] on = new int[2];
                getLocationOnScreen(on);
                r.offset(on[0], on[1]);
                n.setBoundsInScreen(r);
                n.setParent(View.this);
                n.setPackageName(getContext().getPackageName());
                n.setClassName(android.widget.Button.class.getName());
                n.setContentDescription(getContext().getString(id == GAME_NODE ? R.string.drc_open_menu : R.string.menu_button_settings));
                n.setEnabled(true);
                n.setVisibleToUser(true);
                n.addAction(AccessibilityNodeInfo.AccessibilityAction.ACTION_CLICK);
                return n;
            }

            @Override
            public boolean performAction(int id, int action, android.os.Bundle with) {
                if (id == HOST_VIEW_ID) return performAccessibilityAction(action, with);
                if (action != AccessibilityNodeInfo.ACTION_CLICK || !live(id)) return false;
                if (id == GAME_NODE) Native.gameMenu();
                else settings.open();
                return true;
            }
        };

        @Override
        public AccessibilityNodeProvider getAccessibilityNodeProvider() { return nodes; }

        private boolean laidOut() {
            if (o == null && getWidth() > 0 && getHeight() > 0) o = DrcExtend.layout(getWidth(), getHeight());
            return o != null;
        }

        boolean pill(float[] out) {
            if (a == null || !laidOut() || !MenuArt.hasButton(look)) return false;
            out[0] = o.button.left;
            out[1] = o.button.top;
            out[2] = o.button.right;
            out[3] = o.button.bottom;
            return true;
        }

        private boolean buttonLive() { return over() && motion.shown > 0.5f && motion.open > 0.5f && MenuArt.hasButton(look); }

        private void end() {
            if (pointer != -1) touch.send(false, uv[0], uv[1]);
            pointer = -1;
            down = false;
        }

        @Override
        public boolean onTouchEvent(MotionEvent e) {
            laidOut();
            int act = e.getActionMasked();
            if (hud != null && hud.held()) {
                if (act == MotionEvent.ACTION_UP) hud.up(e.getX(), e.getY());
                else if (act == MotionEvent.ACTION_CANCEL) hud.drop();
                else hud.fingers(e);
                return true;
            }
            if (settingsDown) {
                boolean in = o != null && settings.seen() > 0.5f && settingsSpot().contains(e.getX(), e.getY());
                if (act == MotionEvent.ACTION_UP && in) settings.open();
                if (act == MotionEvent.ACTION_UP || act == MotionEvent.ACTION_CANCEL || o == null) settingsDown = false;
                invalidate();
                return true;
            }
            if (act == MotionEvent.ACTION_DOWN) {
                if (onMap() && motion.shown > 0.5f && hud.down(e.getX(), e.getY())) {
                    settings.down();
                    return true;
                }
                if (settingsLive() && settingsSpot().contains(e.getX(), e.getY())) {
                    settingsDown = true;
                    settings.down();
                    invalidate();
                    return true;
                }
                if (!over()) return false;
                if (o != null && buttonLive() && gameSpot().contains(e.getX(), e.getY())) {
                    pointer = e.getPointerId(0);
                    down = true;
                    toGame(gameSpot(), e.getX(), e.getY(), uv);
                    touch.send(true, uv[0], uv[1]);
                    Native.gameMenu();
                    invalidate();
                }
                return true;
            }
            if (pointer == -1) return true;
            int i = e.findPointerIndex(pointer);
            boolean up = act == MotionEvent.ACTION_UP || act == MotionEvent.ACTION_CANCEL || i < 0 || o == null
                    || (act == MotionEvent.ACTION_POINTER_UP && e.getPointerId(e.getActionIndex()) == pointer);
            if (up) {
                end();
                invalidate();
                return true;
            }
            if (act == MotionEvent.ACTION_MOVE) {
                down = gameSpot().contains(e.getX(i), e.getY(i));
                toGame(gameSpot(), e.getX(i), e.getY(i), uv);
                touch.send(true, uv[0], uv[1]);
            }
            return true;
        }

        private static final int CHANGING = 3, MOVING = 14;
        private static final float EDGELESS = 0.05f;

        private boolean shows() {
            android.view.Display on = getDisplay();
            return isShown() && getWindowVisibility() == VISIBLE && getWidth() > 0 && getHeight() > 0 && on != null && on.getState() != android.view.Display.STATE_OFF;
        }

        private void pace() {
            if (!shows() || changed()) invalidate();
        }

        boolean changed() {
            if (unlooked > 0) {
                unlooked--;
                return true;
            }
            looks.begin(getWidth(), getHeight());
            onDraw(looks);
            if (looks.known() && compared && looks.seen() == drawn) return false;
            unlooked = !looks.known() ? MOVING : compared ? CHANGING : 0;
            compared = false;
            asked = looks.known();
            drawn = looks.seen();
            return true;
        }

        @Override
        protected void onDraw(Canvas c) {
            if (c != looks) {
                compared = asked;
                asked = false;
            }
            if (waits()) {
                c.drawColor(0xFF000000);
                pacer.next();
                return;
            }
            if (a == null) return;
            int w = getWidth(), h = getHeight();
            if (w == 0 || h == 0) return;
            if (o == null) o = DrcExtend.layout(w, h);
            long now = SystemClock.uptimeMillis();
            float t = (now - start) / 1000f, dt = Math.min(0.1f, (now - last) / 1000f), read = Native.drcScreen();
            int cut = Native.drcCut();
            boolean sheet = (cut & CUT_SHEET) != 0, cutTurns = sheet != cutSheet;
            cutSheet = sheet;
            if (sheet) read = -1;
            else if ((cut & CUT_BEFORE) != 0) read = cover(screen) ? 0 : screen;
            int passed = settings.passed();
            if (c != looks && passed == 0) passed = unshown;
            unshown = c == looks ? passed : 0;
            int fade = passed != 0 && now - last < PASSED_MS ? passed : Native.drcFade();
            boolean entered = levelEntry.active();
            levelEntry.step();
            boolean entering = levelEntry.active();
            arriving = entering || arriving && !withButton(read);
            int veil = entry.veil(entering ? 0 : fade, !entering && hud != null && cover(read) && hud.loading(w, h), now);
            boolean hidden = entering && levelEntry.covers(), black = entering ? hidden : dark(veil) == BLACK;
            opening = entering && (opening || hidden);
            if (entering) leaving = !black;
            else if (entered || dark(veil) != lastDark) leaving = dark(veil) > lastDark && !black;
            lastDark = dark(entering ? fade : veil);
            if (!held(read) && !leaving) {
                screen = read;
                if (!cover(read)) behindCover = read;
                motion.plain = arriving || (Native.gameState & Native.STATE_WORLD_MAP) != 0;
                motion.step(read, black || fresh || cutTurns ? AT_ONCE : dt, t);
                fresh = false;
            }
            int title = Native.drcTitle();
            motion.title(title == 2, black ? AT_ONCE : dt);
            last = now;
            if (!over() && pointer != -1) end();
            level.step(title == 0 ? Native.levelCourse() : 0, black ? AT_ONCE : dt, a.space.colours[0]);
            colour(a.space, level.now, motion.rainbow, t - motion.rainbowFrom, colours);
            float scale = a.space.tint.getWidth() / (TILE * o.r), light = lerp(LIGHT_BLUE, LIGHT_RAINBOW, ease(motion.rainbow));
            System.arraycopy(spaceKey, 0, lastKey, 0, SPACE_KEY);
            System.arraycopy(colours, 0, spaceKey, 0, 6);
            spaceKey[6] = light;
            spaceKey[7] = scale;
            spaceKey[8] = w;
            spaceKey[9] = h;
            float frame = t * FPS, u = -a.space.dx * frame, v = -a.space.dy * frame;
            scrollX = (u - (float) Math.floor(u)) * a.space.tint.getWidth();
            scrollY = (v - (float) Math.floor(v)) * a.space.tint.getHeight();
            uniforms(shader, scrollX, scrollY);
            float curtained = curtain.step(curtain.down() && settings.drawn(), now);
            if (motion.shown < 1 && motion.bands == 0 && curtained > 0 && !sheet && !levelEntry.shown()) drawCurtain(c, curtained, 0, veil);
            if (motion.shown < 1 && motion.bands > 0 && !sheet && !levelEntry.shown()) {
                float aspect = Native.drcPictureAspect(), wide = 16f / 9f;
                DrcShape.pictureRect(DrcShape.FIT, lastAspect == 0 || Math.abs(aspect - wide) < Math.abs(lastAspect - wide) ? aspect : lastAspect, w, h, pic);
                lastAspect = aspect;
                float top = pic[1] - Native.drcTitleLift() * pic[3];
                if (pic[0] > EDGELESS || top > EDGELESS || pic[0] + pic[2] < w - EDGELESS || top + pic[3] < h - EDGELESS) {
                    int layer = motion.bands < 1 ? c.saveLayerAlpha(0, 0, w, h, Math.round(255 * motion.bands)) : c.save();
                    c.clipOutRect(pic[0], top, pic[0] + pic[2], top + pic[3]);
                    drawSpace(c);
                    c.drawColor(veil);
                    c.restoreToCount(layer);
                }
                if (curtained > 0) drawCurtain(c, curtained, top, veil);
            }
            if (motion.shown < 1 && !cards(behindCover)) drawSettings(c, o.button, 1 - dark(veil) / (float) BLACK);
            if (hud != null) hud.step(dt, true);
            float game = levelEntry.game(w, h);
            c.save();
            if (game > 0) c.clipRect(game, 0, w, h);
            if (motion.shown > 0) {
                int layer = motion.shown < 1 ? c.saveLayerAlpha(0, 0, w, h, Math.round(255 * motion.shown)) : -1;
                if (newMap && hud.loading(w, h)) map = 1;
                else if (newMap && !hud.away()) newMap = false;
                boolean ready = hud != null && (leaving && !opening ? map > 0 && hud.drawable() : hud.ready(w, h) || (opening || map > 0) && hud.loading(w, h));
                map = ready ? Math.min(1, map + (black || opening ? AT_ONCE : dt) / MAP_FADE) : 0;
                if (map < 1 && !hidden) {
                    drawCover(c, t);
                    drawSettings(c, o.button, 1);
                    drawGame(c, gameAtTop(buttonBelow) ? top : o.button);
                }
                if (map > 0 && !hidden) {
                    int over = map < 1 ? c.saveLayerAlpha(0, 0, w, h, Math.round(255 * map)) : -1;
                    hud.draw(c, dt);
                    if (hud.whole() && !black) {
                        hang.step(dt, map == 1 && motion.shown == 1 && dark(veil) == 0 && !entering && settingsHere && settings.seen() > 0.99f, hud.free, hud.unit(), a.peekers, a.order);
                        hang.draw(c, paint);
                    }
                    drawSettings(c, hud.settings, 1);
                    drawGame(c, hud.game);
                    if (over >= 0) c.restoreToCount(over);
                }
                c.drawColor(veil);
                if (layer >= 0) c.restoreToCount(layer);
            }
            if (motion.shown <= 0 || map <= 0 || hidden || black || !hud.whole()) hang.rest();
            boolean seen = motion.shown > 0 && map > 0;
            if (hud != null && mapSeen && !seen) hud.hide();
            mapSeen = seen;
            c.restore();
            if (entering) levelEntry.draw(c, w, h);
            if (motion.shown >= 1 && over()) settings.covered(backing(colours, light, map > 0.5f, entering ? BLACK << 24 : veil));
            report(motion.shown >= 1 && over() ? WHOLE : FADING);
            pacer.next();
        }

        private void drawSpace(Canvas c) {
            int tw = a.space.tint.getWidth(), th = a.space.tint.getHeight();
            boolean still = java.util.Arrays.equals(spaceKey, lastKey) && tw == a.space.mask.getWidth() && th == a.space.mask.getHeight();
            if (!still || !c.isHardwareAccelerated()) {
                c.drawRect(0, 0, getWidth(), getHeight(), fill);
                return;
            }
            float scale = spaceKey[7], pw = tw / scale, ph = th / scale;
            if (!space.hasDisplayList() || !java.util.Arrays.equals(recorded, spaceKey)) {
                int cw = (int) Math.ceil(getWidth() + pw), ch = (int) Math.ceil(getHeight() + ph);
                uniforms(cacheShader, 0, 0);
                space.setPosition(0, 0, cw, ch);
                space.setUseCompositingLayer(true, null);
                space.beginRecording().drawRect(0, 0, cw, ch, cacheFill);
                space.endRecording();
                System.arraycopy(spaceKey, 0, recorded, 0, SPACE_KEY);
            }
            c.save();
            c.translate(-spaceShift(scrollX, scale, pw), -spaceShift(scrollY, scale, ph));
            c.drawRenderNode(space);
            c.restore();
        }

        private void uniforms(android.graphics.RuntimeShader s, float x, float y) {
            s.setFloatUniform("a1", spaceKey[0], spaceKey[1], spaceKey[2]);
            s.setFloatUniform("a2", spaceKey[3], spaceKey[4], spaceKey[5]);
            s.setFloatUniform("scroll", x, y);
            s.setFloatUniform("scale", spaceKey[7]);
            s.setFloatUniform("light", spaceKey[6]);
        }

        private void drawCover(Canvas c, float t) {
            float w = o.w, h = o.h, r = o.r, b = ease(motion.button);
            drawSpace(c);
            paint.setAlpha(200);
            for (int i = 0; i < CONFETTI; i++) {
                float[] q = CONFETTI_DRAWS[i];
                Bitmap p = a.papers[i % PAPERS];
                float speed = (40 + 40 * q[0]) * r, fall = h + 200 * r, y = (q[1] * fall + speed * t) % fall - 100 * r;
                float x = q[2] * w + 30 * r * (float) Math.sin(t * 0.8f + i), s = 0.16f * r;
                c.save();
                c.translate(x, y);
                c.rotate(q[3] * 360 + t * (20 + 30 * q[4]));
                c.scale(s, s);
                c.drawBitmap(p, -p.getWidth() / 2f, -p.getHeight() / 2f, paint);
                c.restore();
            }
            paint.setAlpha(255);
            float ring = STAR_GAP * r / (2 * (float) Math.sin(Math.PI / 12));
            for (int i = 0; i < a.stars.length; i++) {
                Bitmap s = a.stars[i];
                double ang = Math.toRadians(15 + 30 * (i % 3));
                float x = ring * (float) Math.cos(ang), y = ring * (float) Math.sin(ang) + 6 * r * (float) Math.sin(t * 2 * Math.PI / 3 + i);
                if (i >= 3) x = w - x;
                float size = 100 * r;
                c.save();
                c.translate(x, y);
                c.rotate(8 * (float) Math.sin(t * 2 * Math.PI / 4 + i * 0.7));
                at.set(-size / 2, -size / 2, size / 2, size / 2);
                c.drawBitmap(s, null, at, paint);
                c.restore();
            }
            if (b > 0) drawPeek(c, t, b);
            float lw = o.logoW * (1 + 0.01f * (float) Math.sin(t * 2 * Math.PI / 11)), lh = lw * a.logo.getHeight() / a.logo.getWidth();
            float ly = o.logoY + LOGO_BOB * r * (float) Math.sin(t * 2 * Math.PI / 3.5f), pad = a.glowPad * lw / a.logo.getWidth();
            c.save();
            c.rotate(LOGO_SWAY * (float) Math.sin(t * 2 * Math.PI / 5), w / 2, ly);
            at.set(w / 2 - lw / 2 - pad, ly - lh / 2 - pad, w / 2 + lw / 2 + pad, ly + lh / 2 + pad);
            c.drawBitmap(a.glow, null, at, paint);
            at.set(w / 2 - lw / 2, ly - lh / 2, w / 2 + lw / 2, ly + lh / 2);
            c.drawBitmap(a.logo, null, at, paint);
            c.restore();
            float gap = 20 * r;
            MenuLineup.Figure huey = a.role[HUEY], mario = a.role[MARIO];
            float hx = Math.max(huey.wide * r / 2 + gap, w / 2 - lw / 2 - gap - huey.wide * r / 2);
            float hy = o.logoY - 20 * r + huey.tall * r / 2 + HUEY_BOB * r * (float) Math.sin(t * 2 * Math.PI / 2.4f);
            c.save();
            c.rotate(HUEY_SWAY * (float) Math.sin(t * 2 * Math.PI / 3.1f), hx, hy - huey.tall * r / 2);
            figure(c, huey, huey.walk.image(t * FPS), hx, hy, true);
            c.restore();
            float mx = Math.min(w - mario.wide * r / 2 - gap, w / 2 + lw / 2 + gap + mario.wide * r / 2), loop = t % LOOP;
            int img = mario.walk.image(t * FPS);
            for (float s : STRAIGHTEN)
                if (mario.poses.length > 0 && loop >= s && loop < s + (float) mario.poses[0].frames / FPS) img = mario.poses[0].image((loop - s) * FPS);
            figure(c, mario, img, mx, o.logoY - 20 * r + mario.tall * r / 2, false);
            MenuLineup.Lineup lineup = MenuLineup.get();
            if (lineup != null && lineup.kamek != null)
                MenuLineup.kamek(c, lineup.kamek, t, KAMEK_EVERY, w, 0, o.toadsWith, MenuLineup.KAMEK * mario.tall * r, r, paint);
            float ty = o.toadsWith;
            for (int i = 0; i < a.toads.size(); i++) {
                MenuLineup.Figure f = a.toads.get(i);
                float x = w / 2 + (i - (a.toads.size() - 1) / 2f) * o.spacing, bob = 3 * r * (float) Math.sin(t * 2 * Math.PI / 2.4 + i * 1.3);
                figure(c, f, f.walk.image(t * FPS), x, ty + f.tall * r / 2 + bob, false);
            }
            MenuLineup.Figure luigi = a.role[LUIGI], peach = a.role[PEACH];
            figure(c, luigi, luigi.walk.image(t * FPS), 30 * r + luigi.wide * r / 2, h - 24 * r, true);
            figure(c, peach, peach.walk.image(t * FPS), w - 30 * r - peach.wide * r / 2, h - 24 * r, false);
        }

        private void drawSettings(Canvas c, RectF spot, float light) {
            float seen = settings.seen() * light;
            if (!settingsHere || seen <= 0 || spot.isEmpty() || !MenuArt.hasButton(look)) return;
            paint.setAlpha(Math.round(255 * seen));
            if (hud == null || !hud.drawButton(c, spot, settingsDown, paint))
                MenuArt.drawButton(c, spot, look, settingsDown, getContext().getString(R.string.menu_button_settings), paint, label, MenuArt.idle(MenuArt.seconds(SystemClock.uptimeMillis())));
            paint.setAlpha(255);
        }

        private void drawGame(Canvas c, RectF spot) {
            if (motion.open <= 0 || spot.isEmpty() || !MenuArt.hasButton(look)) return;
            paint.setAlpha(Math.round(255 * motion.open));
            if (hud == null || !hud.drawButton(c, spot, down, paint))
                MenuArt.drawButton(c, spot, look, down, (Native.menuSign() + " " + getContext().getString(R.string.drc_open_menu)).trim(), paint, label, MenuArt.idle(MenuArt.seconds(SystemClock.uptimeMillis())));
            paint.setAlpha(255);
        }

        private void drawPeek(Canvas c, float t, float alpha) {
            if (t < PEEK_FIRST) return;
            int k = (int) ((t - PEEK_FIRST) / PEEK_EVERY);
            float[] p = peek(k, t - PEEK_FIRST - k * PEEK_EVERY, o.w, o.h);
            if (p == null) return;
            MenuLineup.Figure f = a.peekers.get(a.order[k % a.order.length]);
            float look = t - PEEK_FIRST - k * PEEK_EVERY - PEEK_IN, s = PEEK_SCALE * o.r;
            Bitmap img = f.img[f.walk.image(Math.max(0, look) * FPS)];
            float fw = f.wide * s, fh = f.tall * s, in = p[3];
            int edge = (int) p[0];
            c.save();
            paint.setAlpha(Math.round(255 * alpha));
            if (edge == 0 || edge == 2) {
                boolean left = edge == 0;
                c.translate(left ? -fw / 2 + 0.68f * fw * in : o.w + fw / 2 - 0.68f * fw * in, p[2]);
                c.rotate(left ? 10 : -10);
                MenuLineup.figure(c, img, 0, fh / 2, s, left, paint);
            } else if (edge == 1) {
                c.translate(p[1], -fh / 2 + 0.6f * fh * in);
                c.rotate(180);
                MenuLineup.figure(c, img, 0, fh / 2, s, p[1] > o.w / 2, paint);
            } else {
                MenuLineup.figure(c, img, p[1], o.h + fh - 0.6f * fh * in, s, p[1] < o.w / 2, paint);
            }
            paint.setAlpha(255);
            c.restore();
        }

        private void figure(Canvas c, MenuLineup.Figure f, int img, float x, float feet, boolean mirror) {
            MenuLineup.figure(c, f.img[img], x, feet, o.r, mirror, paint);
        }
    }
}
