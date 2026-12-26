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
import java.util.Arrays;
import java.util.Collections;
import java.util.HashSet;
import java.util.List;
import java.util.Set;
import java.util.concurrent.ExecutorService;
import java.util.concurrent.Executors;
import java.util.function.BooleanSupplier;

final class MenuLineup {
    private MenuLineup() {}

    private static final int VERSION = 2, ROW = 22;
    static final float GAP = 40f, TOP_GAP = 28f, BACK_H = 110f, BACK_ROOM = 0.8f, BACK_LIFT = 70f, SPACING = 42f, LOGO_WIDE = 0.72f, LOGO_FILL = 0.62f, BOB = 4f, KAMEK = 1.15f, FPS = 60f;
    static final float LOOP = 30f, STOP = 1.6f, EVERY = 7.5f, FIRST_STOP = 3f, ROW_DELAY = 3.75f;
    static final int TOGETHER = 4;
    static final float PASS = 6f, ACROSS = 4.2f, FLY_LOW = 0.30f, FLY_HIGH = 0.65f, SLOPE = 0.12f, FLY_BOB = 10f;

    static final class Clip {
        final int frames;
        final boolean loop;
        final int[] at, img;

        Clip(int frames, boolean loop, int[] at, int[] img) {
            this.frames = frames;
            this.loop = loop;
            this.at = at;
            this.img = img;
        }

        int image(float frame) {
            float f = loop ? frame % frames : Math.min(frame, frames);
            int i = 0;
            while (i + 1 < at.length && f >= at[i + 1]) i++;
            return img[i];
        }
    }

    static final class Figure {
        final int index, row, stand, lift, mostWide, mostTall;
        final String who;
        final Bitmap[] img;
        final Clip walk;
        Clip[] poses;
        float wide, tall;

        Figure(int index, int row, int stand, String who, int lift, int mostWide, int mostTall, int frames, Clip walk, Clip[] poses) {
            this.index = index;
            this.row = row;
            this.stand = stand;
            this.who = who;
            this.lift = lift;
            this.mostWide = mostWide;
            this.mostTall = mostTall;
            img = new Bitmap[frames];
            this.walk = walk;
            this.poses = poses;
        }
    }

    static final class Lineup {
        Bitmap logo, glow;
        float glowPad;
        final List<Figure> top = new ArrayList<>(), bottom = new ArrayList<>();
        Figure kamek;
        final List<Figure> all = new ArrayList<>();
        boolean trimmed;
    }

    static Lineup parse(List<String> lines) {
        Lineup l = new Lineup();
        float pad = glow(lines);
        List<Figure> all = pad < 0 ? null : figures(lines, 1, 2);
        if (all == null) return null;
        l.glowPad = pad;
        for (Figure f : all) if (f.row == 2) l.kamek = f;
        choose(all, l);
        l.all.addAll(l.top);
        l.all.addAll(l.bottom);
        if (l.kamek != null) l.all.add(l.kamek);
        return l.top.isEmpty() || l.bottom.isEmpty() ? null : l;
    }

    private static void choose(List<Figure> all, Lineup l) {
        List<Figure> some = new ArrayList<>(all);
        Collections.shuffle(some);
        some.sort((a, b) -> b.row - a.row);
        Set<String> who = new HashSet<>();
        some.removeIf(f -> f.row == 2 || !who.add(f.who));
        int low = Math.min(ROW, (some.size() + 1) / 2);
        l.bottom.addAll(some.subList(0, low));
        l.top.addAll(some.subList(low, Math.min(low + ROW, some.size())));
        Collections.shuffle(l.bottom);
    }

    static float glow(List<String> lines) {
        if (lines.isEmpty()) return -1;
        String[] g = lines.get(0).trim().split(" ");
        try {
            return g.length == 2 && g[0].equals("glow") ? Math.max(-1, Integer.parseInt(g[1])) : -1;
        } catch (NumberFormatException e) {
            return -1;
        }
    }

    static List<Figure> figures(List<String> lines, int at, int lastRow) {
        try {
            List<Figure> all = new ArrayList<>();
            while (at < lines.size()) {
                String[] f = lines.get(at++).trim().split(" ");
                if ((f.length != 4 && f.length != 8) || !f[0].equals("figure")) return null;
                int row = Integer.parseInt(f[1]), stand = Integer.parseInt(f[2]), frames = Integer.parseInt(f[3]);
                if (row < 0 || row > lastRow || stand < 1 || frames < 1 || frames > 256) return null;
                List<Clip> clips = new ArrayList<>();
                while (at < lines.size() && lines.get(at).startsWith("clip ")) {
                    String[] c = lines.get(at++).trim().split(" ");
                    if (c.length < 5) return null;
                    int len = Integer.parseInt(c[2]), keys = Integer.parseInt(c[4]);
                    if (len < 1 || keys < 1 || c.length != 5 + 2 * keys) return null;
                    int[] t = new int[keys], img = new int[keys];
                    for (int k = 0; k < keys; k++) {
                        t[k] = Integer.parseInt(c[5 + 2 * k]);
                        img[k] = Integer.parseInt(c[6 + 2 * k]);
                        if (img[k] < 0 || img[k] >= frames || (k > 0 && t[k] < t[k - 1])) return null;
                    }
                    clips.add(new Clip(len, c[3].equals("1"), t, img));
                }
                if (clips.isEmpty()) return null;
                boolean named = f.length == 8;
                all.add(new Figure(all.size(), row, stand, named ? f[4] : null, named ? Integer.parseInt(f[5]) : 0,
                        named ? Integer.parseInt(f[6]) : 0, named ? Integer.parseInt(f[7]) : 0, frames, clips.get(0), clips.subList(1, clips.size()).toArray(new Clip[0])));
            }
            return all;
        } catch (NumberFormatException e) {
            return null;
        }
    }

    static Lineup load(File dir) throws java.io.IOException {
        File txt = new File(dir, "lineup.txt");
        if (!txt.isFile()) return null;
        Lineup l = parse(Files.readAllLines(txt.toPath()));
        if (l == null) return null;
        int[] box = new int[4];
        l.logo = MenuArt.read(new File(dir, "logo.img"), box);
        l.glow = MenuArt.read(new File(dir, "glow.img"), box);
        return l.logo == null || l.glow == null || !images(dir, l.all) ? null : l;
    }

    static boolean images(File dir, List<Figure> all) {
        for (Figure f : all) if (!images(dir, f, true)) return false;
        return true;
    }

    static boolean images(File dir, Figure f, boolean poses) {
        int[] box = new int[4];
        List<Clip> clips = new ArrayList<>();
        clips.add(f.walk);
        if (poses) clips.addAll(Arrays.asList(f.poses));
        for (Clip c : clips)
            for (int j : c.img) {
                if (f.img[j] != null) continue;
                Bitmap b = f.img[j] = MenuArt.read(new File(dir, "f" + f.index + "_" + j + ".img"), box);
                if (b == null) return false;
                f.wide = Math.max(f.wide, b.getWidth());
                f.tall = Math.max(f.tall, b.getHeight() - box[1]);
            }
        return true;
    }

    static float tallest(List<Figure> row) {
        float t = 0;
        for (Figure f : row) t = Math.max(t, f.tall + f.lift);
        return t;
    }

    static int standing(List<Figure> row) {
        int t = 0;
        for (Figure f : row) t = Math.max(t, f.stand);
        return t;
    }

    static final class Layout {
        float k, gap, backY, backH, topFeet, bottomFeet, bandTop, bandBottom, logoW, logoH, logoX, logoY, kamek, spacing;
    }

    static Layout layout(float w, float h, float topTall, float bottomTall, float stand, float logoAspect) {
        return layout(w, h, topTall, bottomTall, stand, logoAspect, false);
    }

    static Layout layout(float w, float h, float topTall, float bottomTall, float stand, float logoAspect, boolean back) {
        Layout o = new Layout();
        o.k = Math.min(h, 1.5f * w) / 1080f;
        o.gap = GAP * o.k;
        o.spacing = SPACING * o.k;
        o.topFeet = TOP_GAP * o.k + topTall * o.k;
        o.bottomFeet = h - o.gap;
        o.bandTop = o.topFeet;
        o.bandBottom = o.bottomFeet - bottomTall * o.k;
        float space = Math.max(0, o.bandBottom - o.bandTop);
        o.logoW = Math.min(LOGO_WIDE * w, LOGO_FILL * space * logoAspect);
        o.logoH = o.logoW / logoAspect;
        o.logoX = w / 2;
        o.logoY = (o.bandTop + o.bandBottom) / 2;
        if (back) o.logoY = Math.max(o.bandTop + o.logoH / 2, o.logoY - BACK_LIFT * o.k);
        o.kamek = KAMEK * stand * o.k;
        float below = o.logoY + o.logoH / 2;
        o.backY = (below + o.bandBottom) / 2;
        o.backH = Math.min(BACK_H * o.k, BACK_ROOM * (o.bandBottom - below));
        return o;
    }

    static float stopAt(int n, float first, float shift) { return first + n * EVERY + (n % TOGETHER == TOGETHER - 1 ? 0 : shift); }

    private static int last(float t, float first, float shift) {
        int n = (int) Math.floor((t - first - shift) / EVERY);
        if (stopAt(n + 1, first, shift) <= t) n++;
        while (n >= 0 && stopAt(n, first, shift) > t) n--;
        return n;
    }

    static float walked(float t, float first, float shift) {
        int n = last(t, first, shift);
        return n < 0 ? t : t - n * STOP - Math.min(STOP, t - stopAt(n, first, shift));
    }

    static int stop(float t, float first, float shift) {
        int n = last(t, first, shift);
        return n >= 0 && t - stopAt(n, first, shift) < STOP ? n : -1;
    }

    static float speed(float length) { return length / (LOOP - LOOP / EVERY * STOP); }

    static float[] slots(float[] widths, float spacing) {
        float[] at = new float[widths.length + 1];
        float x = 0;
        for (int i = 0; i < widths.length; i++) {
            at[i] = x + widths[i] / 2;
            x += widths[i] + spacing;
        }
        at[widths.length] = x;
        return at;
    }

    static float[] flight(int pass, Layout o) { return flight(pass, o.bandTop, o.bandBottom); }

    static float[] flight(int pass, float bandTop, float bandBottom) {
        java.util.Random r = new java.util.Random(0x6B4D4B + pass * 7919L);
        float band = bandBottom - bandTop;
        return new float[] {bandTop + band * (FLY_LOW + (FLY_HIGH - FLY_LOW) * r.nextFloat()), SLOPE * (2 * r.nextFloat() - 1), pass % 2 == 0 ? 1 : -1};
    }

    static void kamek(Canvas c, Figure f, float t, float every, float w, float bandTop, float bandBottom, float size, float k, Paint paint) {
        int pass = (int) (t / every);
        float into = t - pass * every;
        if (f == null || into >= ACROSS) return;
        float[] p = flight(pass, bandTop, bandBottom);
        float s = size / f.stand, half = f.wide * s / 2, q = into / ACROSS;
        float x = p[2] > 0 ? -half + (w + 2 * half) * q : w + half - (w + 2 * half) * q;
        float y = p[0] + p[1] * (x - w / 2) + FLY_BOB * k * (float) Math.sin(into * 2 * Math.PI / 1.2f);
        Bitmap b = f.img[f.walk.image(into * FPS)];
        figure(c, b, x, y + b.getHeight() * s / 2, s, p[2] > 0, paint);
    }

    private static final ExecutorService WORK = Executors.newSingleThreadExecutor(r -> {
        Thread t = new Thread(r, "menu-lineup");
        t.setPriority(Thread.MIN_PRIORITY);
        return t;
    });
    private static Lineup lineup;
    private static int generation, reading = -1;
    private static boolean changing;

    static File dir(File filesDir) { return new File(filesDir, "menu_lineup/v" + VERSION); }

    static String sourceKey(String gameDir) {
        String c = gameDir + "/content/Graphics/";
        return GameIcons.sourceKey(c + "UI/Title", c + "Character/Enemy", c + "Character/Npc", c + "Character/Boss", c + "Character/Player");
    }

    static boolean ready(File filesDir, String gameDir) {
        return MenuArt.fresh(dir(filesDir), sourceKey(gameDir), "menu lineup", d -> Native.buildMenuLineup(gameDir, d), false);
    }

    static void build(MainActivity a) {
        File files = a.getFilesDir();
        String game = a.gameDir();
        WORK.execute(() -> {
            try {
                ready(files, game);
            } catch (Throwable e) {
                android.util.Log.w("paintsplash", "menu lineup: cannot build", e);
            }
        });
    }

    static synchronized Lineup get() { return lineup; }

    static synchronized void release() {
        generation++;
        lineup = null;
    }

    static synchronized void trim() {
        generation++;
        if (lineup == null || lineup.trimmed) return;
        lineup.trimmed = true;
        for (Figure f : lineup.all) {
            Bitmap[] walk = new Bitmap[f.img.length];
            for (int j : f.walk.img) walk[j] = f.img[j];
            System.arraycopy(walk, 0, f.img, 0, walk.length);
        }
    }

    private static synchronized void poses(File dir, Lineup l, int gen) {
        if (reading == gen) return;
        reading = gen;
        WORK.execute(() -> {
            List<Bitmap[]> got = new ArrayList<>();
            try {
                int[] box = new int[4];
                for (int i = 0; i < l.all.size(); i++) {
                    Bitmap[] img = l.all.get(i).img.clone();
                    for (int j = 0; j < img.length; j++) {
                        synchronized (MenuLineup.class) {
                            if (gen != generation) return;
                        }
                        if (img[j] == null && (img[j] = MenuArt.read(new File(dir, "f" + l.all.get(i).index + "_" + j + ".img"), box)) == null) return;
                    }
                    got.add(img);
                }
            } catch (RuntimeException | OutOfMemoryError e) {
                android.util.Log.w("paintsplash", "menu lineup: cannot load", e);
                return;
            }
            new Handler(Looper.getMainLooper()).post(() -> {
                synchronized (MenuLineup.class) {
                    if (gen != generation) return;
                    for (int i = 0; i < got.size(); i++) System.arraycopy(got.get(i), 0, l.all.get(i).img, 0, got.get(i).length);
                    l.trimmed = false;
                }
            });
        });
    }

    static void another(MainActivity a, BooleanSupplier hidden) {
        File dir = dir(a.getFilesDir());
        Lineup old;
        synchronized (MenuLineup.class) {
            if (lineup == null || changing) return;
            changing = true;
            old = lineup;
        }
        WORK.execute(() -> {
            Lineup got = null;
            try {
                got = walking(dir, old);
            } catch (java.io.IOException | RuntimeException | OutOfMemoryError e) {
                android.util.Log.w("paintsplash", "menu lineup: no other figures", e);
            }
            Lineup l = got;
            new Handler(Looper.getMainLooper()).post(() -> {
                synchronized (MenuLineup.class) {
                    changing = false;
                    if (l == null || lineup != old || !hidden.getAsBoolean()) return;
                    generation++;
                    lineup = l;
                }
            });
        });
    }

    private static Lineup walking(File dir, Lineup old) throws java.io.IOException {
        Lineup l = parse(Files.readAllLines(new File(dir, "lineup.txt").toPath()));
        if (l == null || get() != old) return null;
        l.logo = old.logo;
        l.glow = old.glow;
        l.trimmed = true;
        for (Figure f : l.all) {
            f.wide = f.mostWide;
            f.tall = f.mostTall;
            if (!images(dir, f, false)) return null;
        }
        return l;
    }

    static void prepare(MainActivity a, Runnable whenDone) {
        File files = a.getFilesDir();
        String game = a.gameDir();
        int gen;
        synchronized (MenuLineup.class) {
            if (lineup != null) {
                if (lineup.trimmed) poses(dir(files), lineup, generation);
                whenDone.run();
                return;
            }
            gen = generation;
        }
        WORK.execute(() -> {
            Lineup got = null;
            try {
                synchronized (MenuLineup.class) {
                    if (gen != generation) return;
                    got = lineup;
                }
                if (got == null && ready(files, game)) got = load(dir(files));
            } catch (Throwable e) {
                android.util.Log.w("paintsplash", "menu lineup: cannot load", e);
            }
            synchronized (MenuLineup.class) {
                if (gen != generation || got == null) return;
                lineup = got;
            }
            new Handler(Looper.getMainLooper()).post(whenDone);
        });
    }

    static void figure(Canvas c, Bitmap b, float x, float feet, float s, boolean mirror, Paint paint) {
        c.save();
        c.translate(x, feet);
        c.scale(mirror ? -s : s, s);
        c.drawBitmap(b, -b.getWidth() / 2f, -b.getHeight(), paint);
        c.restore();
    }

    static float[] slots(List<Figure> figs, float k) {
        float[] w = new float[figs.size()];
        for (int i = 0; i < w.length; i++) w[i] = figs.get(i).wide * k;
        return slots(w, SPACING * k);
    }

    static void logo(Canvas c, Lineup l, float x, float mid, float wide, float k, float t, Paint paint) {
        float s = 1 + 0.01f * (float) Math.sin(t * 2 * Math.PI / 11), lw = wide * s, lh = lw * l.logo.getHeight() / l.logo.getWidth();
        float y = mid + BOB * k * (float) Math.sin(t * 2 * Math.PI / 7), pad = l.glowPad * lw / l.logo.getWidth();
        c.drawBitmap(l.glow, null, new RectF(x - lw / 2 - pad, y - lh / 2 - pad, x + lw / 2 + pad, y + lh / 2 + pad), paint);
        c.drawBitmap(l.logo, null, new RectF(x - lw / 2, y - lh / 2, x + lw / 2, y + lh / 2), paint);
    }

    static void drawRow(Canvas c, List<Figure> figs, float[] slot, float feet, float k, float w, float t, float shift, int way, Paint paint) {
        float len = slot[figs.size()], moved = speed(len) * walked(t, FIRST_STOP, shift);
        int n = stop(t, FIRST_STOP, shift);
        float since = n < 0 ? 0 : t - stopAt(n, FIRST_STOP, shift);
        for (int i = 0; i < figs.size(); i++) {
            Figure f = figs.get(i);
            float half = f.wide * k / 2, x = slot[i] + way * moved, base = w / 2 - len / 2;
            x = base + (((x % len) + len) % len);
            x -= len * (float) Math.ceil((x + half) / len);
            for (; x - half < w; x += len) {
                if (x + half <= 0) continue;
                Bitmap b = n >= 0 && f.poses.length > 0 ? f.img[f.poses[n % f.poses.length].image(since * FPS)] : null;
                if (b == null) b = f.img[f.walk.image(walked(t, FIRST_STOP, shift) * FPS + i * 13)];
                figure(c, b, x, feet - f.lift * k, k, way > 0, paint);
            }
        }
    }

    static final class View extends android.view.View {
        private Lineup l;
        private MenuArt.SpaceDrawable space;
        private Layout o;
        private float[] top, bottom;
        private long start;
        private boolean withBack;
        private final MenuArt.Pacer pacer = new MenuArt.Pacer(this::invalidate);
        private final Paint paint = new Paint(Paint.FILTER_BITMAP_FLAG);

        View(Context c) {
            super(c);
            setVisibility(GONE);
        }

        void backShown(boolean on) {
            if (on == withBack) return;
            withBack = on;
            o = null;
            invalidate();
        }

        void show(Lineup lineup, MenuArt.Space s) { show(lineup, s, SystemClock.uptimeMillis()); }

        void show(Lineup lineup, MenuArt.Space s, long since) {
            if (lineup == null || s == null) {
                l = null;
                space = null;
                setVisibility(GONE);
                return;
            }
            if (lineup != l) {
                l = lineup;
                space = new MenuArt.SpaceDrawable(s);
                o = null;
                start = since;
            }
            setVisibility(VISIBLE);
            invalidate();
        }

        @Override
        protected void onSizeChanged(int w, int h, int ow, int oh) {
            o = null;
        }

        @Override
        public boolean onTouchEvent(MotionEvent e) { return l != null; }

        private boolean laidOut() {
            int w = getWidth(), h = getHeight();
            if (l == null || w == 0 || h == 0) return false;
            if (o == null) {
                o = MenuLineup.layout(w, h, tallest(l.top), tallest(l.bottom), Math.max(standing(l.top), standing(l.bottom)), (float) l.logo.getWidth() / l.logo.getHeight(), withBack);
                top = row(l.top);
                bottom = row(l.bottom);
            }
            return true;
        }

        boolean back(float wide, float[] out) {
            if (getVisibility() != VISIBLE || !laidOut() || o.backH <= 0) return false;
            float x = getWidth() / 2f + getTranslationX(), hw = o.backH * wide / 2;
            out[0] = x - hw;
            out[1] = o.backY - o.backH / 2;
            out[2] = x + hw;
            out[3] = o.backY + o.backH / 2;
            return true;
        }

        boolean shows(Lineup lineup, Figure f, float from, float secs) {
            if (l != lineup || getVisibility() != VISIBLE || !laidOut()) return false;
            int i = l.top.indexOf(f), w = getWidth();
            float len = top[l.top.size()], half = f.wide * o.k / 2;
            for (float t = from; t < from + secs + 0.25f; t += 0.25f) {
                float x = (w / 2f - len / 2 + top[i] - speed(len) * walked(t, FIRST_STOP, 0) + half) % len;
                if ((x + len) % len < w + 2 * half) return true;
            }
            return false;
        }

        private float[] row(List<Figure> figs) {
            return slots(figs, o.k);
        }

        @Override
        protected void onDraw(Canvas c) {
            if (!laidOut()) return;
            int w = getWidth(), h = getHeight();
            float t = (SystemClock.uptimeMillis() - start) / 1000f;
            space.setBounds(0, 0, w, h);
            space.draw(c);
            if (o.logoW > 0) logo(c, l, o.logoX, o.logoY, o.logoW, o.k, t, paint);
            drawRow(c, l.top, top, o.topFeet, o.k, w, t, 0, -1, paint);
            drawRow(c, l.bottom, bottom, o.bottomFeet, o.k, w, t, ROW_DELAY, 1, paint);
            drawKamek(c, t);
            pacer.next();
        }

        private void drawKamek(Canvas c, float t) {
            if (o.logoW > 0) kamek(c, l.kamek, t, PASS, getWidth(), o.bandTop, o.bandBottom, o.kamek, o.k, paint);
        }
    }
}
