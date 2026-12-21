package io.github.somecomputerguy.paintsplash;

import android.content.Context;
import android.graphics.Bitmap;
import android.graphics.Canvas;
import android.graphics.Paint;
import android.graphics.RectF;
import android.os.Handler;
import android.os.Looper;
import android.os.SystemClock;
import android.view.MotionEvent;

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
    static final float MOVE = 1.2f, MORPH = 1.5f, FADE = 0.3f, LIGHT_BLUE = 0.3f, LIGHT_RAINBOW = 0.4f, FPS = 60f, TILE = 160f;
    static final float LOOP = 40f, PEEK_EVERY = 14f, PEEK_FIRST = 6f, PEEK_IN = 0.7f, PEEK_LOOK = 1.9f, PEEK_OUT = 0.7f, PEEK_SCALE = 0.9f;
    static final float[] STRAIGHTEN = {3f, 13f, 22f, 33f};
    static final float LOGO_BOB = 10f, LOGO_SWAY = 1.5f, HUEY_BOB = 12f, HUEY_SWAY = 4f, KAMEK_EVERY = 20f;
    static final int PAPERS = 8, CONFETTI = 24;

    static final int MENU_PLACE = 1;

    static boolean applies(int shape, boolean tv, boolean remote) { return shape == DrcShape.EXTEND && !tv && !remote; }

    static boolean cover(float screen) { return screen >= 0; }

    static boolean withButton(float screen) { return screen > 0.5f; }

    static float lerp(float a, float b, float t) { return a + (b - a) * t; }

    static float ease(float t) {
        t = Math.max(0f, Math.min(1f, t));
        return t * t * (3 - 2 * t);
    }

    static final class Layout {
        float w, h, t, r, logoW, logoY, toadsWith, toadsWithout, spacing;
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
        o.toadsWithout = lerp(0.735f, 0.66f, o.t) * h;
        o.spacing = TOAD_SPACING * o.r;
        float u = UNIT * o.r, bw = Math.min(BUTTON_W * u, 0.9f * w), bh = bw * BUTTON_H / BUTTON_W, cy = h - (BUTTON_LIFT + lerp(52f, 40f, o.t)) * u;
        o.button.set(w / 2 - bw / 2, cy - bh / 2, w / 2 + bw / 2, cy + bh / 2);
        return o;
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

    static boolean spaceCached(float[] key, float[] last, int tintW, int tintH, int maskW, int maskH) {
        return tintW == maskW && tintH == maskH && java.util.Arrays.equals(key, last);
    }

    static float spaceShift(float scrollTex, float scale, float period) { return (scrollTex / scale) % period; }

    static float openTarget(float screen) { return cover(screen) && withButton(screen) ? 1 : 0; }

    static float pillAlpha(boolean settings, float open) { return settings ? 1 : open; }

    static float topAlpha(boolean settings, float open) { return settings ? open : 0; }

    static final class Motion {
        float shown, button = 1, rainbow, open;
        boolean wasRainbow;
        float rainbowFrom;

        void step(float screen, float dt, float now) {
            boolean on = cover(screen), with = withButton(screen);
            open = toward(open, openTarget(screen), dt / LABEL_FADE);
            shown = toward(shown, on ? 1 : 0, dt / FADE);
            if (!on) return;
            button = toward(button, with ? 1 : 0, dt / MOVE);
            rainbow = toward(rainbow, with ? 0 : 1, dt / MORPH);
            if (!with && !wasRainbow) rainbowFrom = now;
            wasRainbow = !with;
        }

        private static float toward(float v, float target, float by) { return v < target ? Math.min(target, v + by) : Math.max(target, v - by); }
    }

    static void colour(MenuArt.Space s, float rainbow, float since, float[] out) {
        java.util.Arrays.fill(out, 0, 6, 0f);
        float w = ease(rainbow);
        MenuArt.sample(s, 0, 0, 1 - w, out);
        MenuArt.sample(s, 1, since * FPS, w, out);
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

    static Art load(File dir) throws java.io.IOException {
        File txt = new File(dir, "drc.txt"), twist = new File(dir, "twist.txt");
        if (!txt.isFile() || !twist.isFile()) return null;
        Art a = parse(Files.readAllLines(txt.toPath()));
        MenuArt.Space s = MenuArt.parse(Files.readAllLines(twist.toPath()), COLOURS);
        if (a == null || s == null) return null;
        int[] box = new int[4];
        s.tint = MenuArt.read(new File(dir, "tint.img"), box);
        s.mask = MenuArt.read(new File(dir, "mask.img"), box);
        a.space = s;
        a.logo = MenuArt.read(new File(dir, "logo.img"), box);
        a.glow = MenuArt.read(new File(dir, "glow.img"), box);
        for (int i = 0; i < a.stars.length; i++) a.stars[i] = MenuArt.read(new File(dir, "star" + i + ".img"), box);
        for (int i = 0; i < a.papers.length; i++) a.papers[i] = MenuArt.read(new File(dir, "paper" + i + ".img"), box);
        if (s.tint == null || s.mask == null || a.logo == null || a.glow == null || !MenuLineup.images(dir, a.cast)) return null;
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
        return MenuArt.fresh(dir(filesDir), sourceKey(gameDir), "GamePad art", d -> Native.buildDrcArt(gameDir, d));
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
                if (ready(files, game)) got = load(dir(files));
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
    }

    static final class View extends android.view.View {
        private Art a;
        private MenuArt.Art look;
        private final float[] pic = new float[4], uv = new float[2], colours = new float[6];
        private final Motion motion = new Motion();
        private final MenuArt.Pacer pacer = new MenuArt.Pacer(this::invalidate);
        private final Touch touch;
        private final Settings settings;
        private boolean settingsHere, settingsDown, topDown;
        private final RectF top = new RectF(), pressed = new RectF();
        private final Paint paint = new Paint(Paint.FILTER_BITMAP_FLAG), label = new Paint(Paint.ANTI_ALIAS_FLAG), fill = new Paint();
        private final RectF at = new RectF();
        private android.graphics.RuntimeShader shader, cacheShader;
        private final Paint cacheFill = new Paint();
        private final android.graphics.RenderNode space = new android.graphics.RenderNode("extend-space");
        private final float[] spaceKey = new float[SPACE_KEY], lastKey = new float[SPACE_KEY], recorded = new float[SPACE_KEY];
        private float scrollX, scrollY;
        private Layout o;
        private long start, last;
        private int pointer = -1;
        private boolean down;

        View(Context c, Touch touch, Settings settings) {
            super(c);
            this.touch = touch;
            this.settings = settings;
            setVisibility(GONE);
        }

        void show(Art art, MenuArt.Art button, float[] picture) {
            if (art == null || picture == null) {
                a = null;
                shader = cacheShader = null;
                space.discardDisplayList();
                java.util.Arrays.fill(recorded, Float.NaN);
                end();
                setVisibility(GONE);
                return;
            }
            if (art != a) {
                a = art;
                shader = new android.graphics.RuntimeShader(MenuArt.SHADER);
                shader.setInputShader("tint", MenuArt.SpaceDrawable.tiled(art.space.tint));
                shader.setInputShader("mask", MenuArt.SpaceDrawable.tiled(art.space.mask));
                fill.setShader(shader);
                cacheShader = new android.graphics.RuntimeShader(MenuArt.SHADER);
                cacheShader.setInputShader("tint", MenuArt.SpaceDrawable.tiled(art.space.tint));
                cacheShader.setInputShader("mask", MenuArt.SpaceDrawable.tiled(art.space.mask));
                cacheFill.setShader(cacheShader);
                java.util.Arrays.fill(recorded, Float.NaN);
                start = last = SystemClock.uptimeMillis();
            }
            look = button;
            System.arraycopy(picture, 0, pic, 0, 4);
            setVisibility(VISIBLE);
            invalidate();
        }

        @Override
        protected void onSizeChanged(int w, int h, int ow, int oh) { o = null; }

        boolean covered() { return a != null && motion.shown > 0.5f; }

        private float topShown(float open) { return topAlpha(settingsHere, open); }

        void settingsHere(boolean on, float[] topSpot) {
            if (topSpot != null) top.set(topSpot[0], topSpot[1], topSpot[2], topSpot[3]);
            if (settingsHere == on) return;
            settingsHere = on;
            settingsDown = false;
            invalidate();
        }

        boolean pill(float[] out) {
            if (a == null || o == null || !MenuArt.hasButton(look)) return false;
            out[0] = o.button.left;
            out[1] = o.button.top;
            out[2] = o.button.right;
            out[3] = o.button.bottom;
            return true;
        }

        private boolean buttonLive() { return a != null && motion.shown > 0.5f && motion.open > 0.5f && MenuArt.hasButton(look); }

        private void end() {
            if (pointer != -1) touch.send(false, uv[0], uv[1]);
            pointer = -1;
            down = false;
        }

        @Override
        public boolean onTouchEvent(MotionEvent e) {
            int act = e.getActionMasked();
            if (settingsDown || topDown) {
                boolean in = pressed.contains(e.getX(), e.getY());
                if (act == MotionEvent.ACTION_UP && in) settings.open();
                if (act == MotionEvent.ACTION_UP || act == MotionEvent.ACTION_CANCEL) settingsDown = topDown = false;
                invalidate();
                return true;
            }
            if (act == MotionEvent.ACTION_DOWN) {
                boolean bottomHit = o != null && !buttonLive() && o.button.contains(e.getX(), e.getY());
                boolean topHit = o != null && topShown(motion.open * motion.shown) > 0.5f && top.contains(e.getX(), e.getY());
                if (a != null && settingsHere && MenuArt.hasButton(look) && (bottomHit || topHit)) {
                    settingsDown = bottomHit;
                    topDown = !bottomHit;
                    pressed.set(bottomHit ? o.button : top);
                    settings.down();
                    invalidate();
                    return true;
                }
                if (a == null || !cover(Native.drcScreen())) return false;
                if (o != null && buttonLive() && o.button.contains(e.getX(), e.getY())) {
                    pointer = e.getPointerId(0);
                    down = true;
                    toGame(o.button, e.getX(), e.getY(), uv);
                    touch.send(true, uv[0], uv[1]);
                    invalidate();
                }
                return true;
            }
            if (pointer == -1) return true;
            int i = e.findPointerIndex(pointer);
            boolean up = act == MotionEvent.ACTION_UP || act == MotionEvent.ACTION_CANCEL || i < 0
                    || (act == MotionEvent.ACTION_POINTER_UP && e.getPointerId(e.getActionIndex()) == pointer);
            if (up) {
                end();
                invalidate();
                return true;
            }
            if (act == MotionEvent.ACTION_MOVE) {
                down = o.button.contains(e.getX(i), e.getY(i));
                toGame(o.button, e.getX(i), e.getY(i), uv);
                touch.send(true, uv[0], uv[1]);
            }
            return true;
        }

        @Override
        protected void onDraw(Canvas c) {
            if (a == null) return;
            int w = getWidth(), h = getHeight();
            if (w == 0 || h == 0) return;
            if (o == null) o = DrcExtend.layout(w, h);
            long now = SystemClock.uptimeMillis();
            float t = (now - start) / 1000f, screen = Native.drcScreen();
            motion.step(screen, Math.min(0.1f, (now - last) / 1000f), t);
            last = now;
            if (motion.shown <= 0 && pointer != -1) end();
            colour(a.space, motion.rainbow, t - motion.rainbowFrom, colours);
            float scale = a.space.tint.getWidth() / (TILE * o.r), light = lerp(LIGHT_BLUE, LIGHT_RAINBOW, ease(motion.rainbow));
            System.arraycopy(spaceKey, 0, lastKey, 0, SPACE_KEY);
            System.arraycopy(colours, 0, spaceKey, 0, 6);
            spaceKey[6] = light;
            spaceKey[7] = scale;
            spaceKey[8] = w;
            spaceKey[9] = h;
            shader.setFloatUniform("a1", colours[0], colours[1], colours[2]);
            shader.setFloatUniform("a2", colours[3], colours[4], colours[5]);
            float frame = t * FPS, u = -a.space.dx * frame, v = -a.space.dy * frame;
            scrollX = (u - (float) Math.floor(u)) * a.space.tint.getWidth();
            scrollY = (v - (float) Math.floor(v)) * a.space.tint.getHeight();
            shader.setFloatUniform("scroll", scrollX, scrollY);
            shader.setFloatUniform("scale", scale);
            shader.setFloatUniform("light", light);
            if (motion.shown < 1) {
                c.save();
                c.clipOutRect(pic[0], pic[1], pic[0] + pic[2], pic[1] + pic[3]);
                drawSpace(c);
                c.restore();
            }
            if (motion.shown > 0) {
                int layer = motion.shown < 1 ? c.saveLayerAlpha(0, 0, w, h, Math.round(255 * motion.shown)) : -1;
                drawCover(c, t);
                if (layer >= 0) c.restoreToCount(layer);
            }
            drawPill(c);
            pacer.next();
        }

        private void drawSpace(Canvas c) {
            float scale = spaceKey[7], pw = a.space.tint.getWidth() / scale, ph = a.space.tint.getHeight() / scale;
            if (!c.isHardwareAccelerated() || !spaceCached(spaceKey, lastKey, a.space.tint.getWidth(), a.space.tint.getHeight(), a.space.mask.getWidth(), a.space.mask.getHeight())) {
                c.drawRect(0, 0, getWidth(), getHeight(), fill);
                return;
            }
            int cw = (int) Math.ceil(getWidth() + pw), ch = (int) Math.ceil(getHeight() + ph);
            if (!java.util.Arrays.equals(recorded, spaceKey)) {
                cacheShader.setFloatUniform("a1", spaceKey[0], spaceKey[1], spaceKey[2]);
                cacheShader.setFloatUniform("a2", spaceKey[3], spaceKey[4], spaceKey[5]);
                cacheShader.setFloatUniform("scroll", 0, 0);
                cacheShader.setFloatUniform("scale", scale);
                cacheShader.setFloatUniform("light", spaceKey[6]);
                space.setPosition(0, 0, cw, ch);
                space.setUseCompositingLayer(true, null);
                android.graphics.RecordingCanvas rc = space.beginRecording();
                rc.drawRect(0, 0, cw, ch, cacheFill);
                space.endRecording();
                System.arraycopy(spaceKey, 0, recorded, 0, SPACE_KEY);
            }
            c.save();
            c.translate(-spaceShift(scrollX, scale, pw), -spaceShift(scrollY, scale, ph));
            c.drawRenderNode(space);
            c.restore();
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
            float ty = lerp(o.toadsWithout, o.toadsWith, b);
            for (int i = 0; i < a.toads.size(); i++) {
                MenuLineup.Figure f = a.toads.get(i);
                float x = w / 2 + (i - (a.toads.size() - 1) / 2f) * o.spacing, bob = 3 * r * (float) Math.sin(t * 2 * Math.PI / 2.4 + i * 1.3);
                figure(c, f, f.walk.image(t * FPS), x, ty + f.tall * r / 2 + bob, false);
            }
            MenuLineup.Figure luigi = a.role[LUIGI], peach = a.role[PEACH];
            figure(c, luigi, luigi.walk.image(t * FPS), 30 * r + luigi.wide * r / 2, h - 24 * r, true);
            figure(c, peach, peach.walk.image(t * FPS), w - 30 * r - peach.wide * r / 2, h - 24 * r, false);
        }

        private void drawPill(Canvas c) {
            float alpha = pillAlpha(settingsHere, motion.open * motion.shown);
            if (alpha <= 0 || o == null || !MenuArt.hasButton(look)) return;
            float open = motion.open * motion.shown;
            float[] idle = MenuArt.idle(MenuArt.seconds(SystemClock.uptimeMillis()));
            paint.setAlpha(Math.round(255 * alpha));
            MenuArt.drawButton(c, o.button, look, open > 0.5f ? down : settingsDown, getContext().getString(R.string.menu_button_settings),
                    getContext().getString(R.string.drc_open_menu), open, paint, label, idle);
            float up = topShown(open);
            if (up > 0 && !top.isEmpty()) {
                paint.setAlpha(Math.round(255 * up));
                MenuArt.drawButton(c, top, look, topDown, getContext().getString(R.string.menu_button_settings), paint, label, idle);
            }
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
