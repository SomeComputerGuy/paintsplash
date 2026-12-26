package io.github.somecomputerguy.paintsplash;

import android.content.SharedPreferences;
import android.graphics.Bitmap;
import android.graphics.BitmapShader;
import android.graphics.BlendMode;
import android.graphics.Canvas;
import android.graphics.ColorFilter;
import android.graphics.ColorMatrix;
import android.graphics.ColorMatrixColorFilter;
import android.graphics.Matrix;
import android.graphics.Paint;
import android.graphics.PixelFormat;
import android.graphics.Rect;
import android.graphics.RectF;
import android.graphics.Shader;
import android.graphics.drawable.Drawable;
import android.os.Build;
import android.os.Handler;
import android.os.Looper;
import android.os.SystemClock;

import java.io.File;
import java.io.IOException;
import java.nio.ByteBuffer;
import java.nio.ByteOrder;
import java.nio.channels.FileChannel;
import java.nio.file.Files;
import java.nio.file.StandardOpenOption;
import java.util.ArrayList;
import java.util.List;

final class MenuArt {
    private MenuArt() {}

    private static final int VERSION = 1;
    static final int OUTLINE = 0, STRIPS = 1, PAPER = 2;
    static final int FILL = 0xFFFFFFFF, INK = 0xFF1E1923, PAPER_INK = 0xFF2B2E24, LABEL = 0xFF3D3D3D;
    static final float HOLD = 1.5f, FADE = 0.5f, FPS = 60f;
    static final String[] STARS = {"Red", "Orange", "Yellow", "Green", "Blue", "Violet"};

    static int border(SharedPreferences p) {
        int v = p.getInt("menu_border", PAPER);
        return v >= OUTLINE && v <= PAPER ? v : PAPER;
    }

    static boolean outlined(int border) { return border != PAPER; }

    static void setBorder(SharedPreferences p, int v) { p.edit().putInt("menu_border", v).apply(); }

    static String textFont(int border, boolean title) { return outlined(border) ? GameFont.POP_O : title ? GameFont.POP_L : GameFont.POP; }

    private static final long LOOP_MS = 450_000;

    static float seconds(long now) { return (now % LOOP_MS) / 1000f; }

    static final float IDLE_FRAMES = 200, HOP_FRAMES = 20, HOP = 4f / 112f, WIGGLE_FRAMES = 26, WIGGLE = 0.021f;

    static float[] idle(float seconds) {
        float f = (seconds * FPS) % IDLE_FRAMES;
        float hop = f < HOP_FRAMES ? HOP * (float) Math.sin(Math.PI * f / HOP_FRAMES) : 0;
        float turn = f < WIGGLE_FRAMES ? WIGGLE * (float) Math.sin(2 * Math.PI * f / (WIGGLE_FRAMES / 2)) : 0;
        return new float[] {hop, turn};
    }

    static boolean idleMoving(float seconds) { return (seconds * FPS) % IDLE_FRAMES < WIGGLE_FRAMES; }

    static long idleWait(float seconds) { return Math.max(1, Math.round((IDLE_FRAMES - (seconds * FPS) % IDLE_FRAMES) * 1000 / FPS)); }

    static GameFont.Font usable(GameFont.Font f, String text) { return GameFont.pick(f, text.replace("\n", "")); }

    static final class Space {
        Bitmap tint, mask;
        Bitmap[] layers;
        float dx, dy;
        int step;
        final int[] frames;
        final float[][] colours;

        Space(int n) {
            frames = new int[n];
            colours = new float[n][];
        }
    }

    static final class Art {
        Space space;
        Bitmap paper, paperEnd, button, buttonDown, buttonShadow;
    }

    private static Art art;
    private static boolean started;
    private static final Object BUILD = new Object();
    private static final List<Runnable> waiting = new ArrayList<>();

    static File dir(File filesDir) { return new File(filesDir, "menu_art/v" + VERSION); }

    static String sourceKey(String gameDir) {
        String ui = gameDir + "/content/Graphics/UI/";
        return GameIcons.sourceKey(ui + "Bg/BigStarSpace.bfres.lz", ui + "WorldTran/TN_Bg.bfres.lz", ui + "Cmn/BtnMenuDrc.bfres.lz");
    }

    static synchronized Art get() { return art; }

    static synchronized void forget() {
        art = null;
        started = false;
    }

    static synchronized void prepare(MainActivity a, Runnable whenDone) {
        if (art != null) {
            whenDone.run();
            return;
        }
        waiting.add(whenDone);
        start(a.getFilesDir(), SetupArt.source(a.gameDir()));
    }

    private static void start(File filesDir, String gameDir) {
        if (started) return;
        started = true;
        new Thread(() -> {
            Art got = null;
            try {
                File dir = dir(filesDir);
                if (fresh(dir, sourceKey(gameDir), "menu art", d -> Native.buildMenuArt(gameDir, d))) got = load(dir);
            } catch (Throwable e) {
                android.util.Log.w("paintsplash", "menu art: cannot load", e);
            }
            List<Runnable> run;
            synchronized (MenuArt.class) {
                art = got;
                started = got != null;
                run = new ArrayList<>(waiting);
                waiting.clear();
            }
            Handler h = new Handler(Looper.getMainLooper());
            for (Runnable r : run) h.post(r);
        }, "menu-art").start();
    }

    static boolean fresh(File dir, String key, String what, java.util.function.Predicate<String> build) {
        return fresh(dir, key, what, build, true);
    }

    static boolean fresh(File dir, String key, String what, java.util.function.Predicate<String> build, boolean allowPartial) {
        synchronized (BUILD) {
            if (!key.equals(GameIcons.marker(dir))) {
                File[] old = dir.getParentFile().listFiles();
                if (old != null) for (File f : old) Backup.deleteTree(f);
                if (dir.mkdirs()) {
                    boolean ok = build.test(dir.getAbsolutePath());
                    if (!ok) android.util.Log.w("paintsplash", what + ": not all of it could be built");
                    File[] made = dir.listFiles();
                    if (ok || (allowPartial && made != null && made.length > 0)) GameIcons.mark(dir, key);
                    else Backup.deleteTree(dir);
                }
            }
            return key.equals(GameIcons.marker(dir));
        }
    }

    static Art load(File dir) throws IOException {
        Art a = new Art();
        File txt = new File(dir, "space.txt");
        if (txt.isFile()) {
            Space s = parse(Files.readAllLines(txt.toPath()));
            if (s != null && (s.tint = read(new File(dir, "tint.img"))) != null && (s.mask = read(new File(dir, "mask.img"))) != null) {
                if (!SHADERS) s.layers = layers(s.tint, s.mask);
                a.space = s;
            }
        }
        a.paper = read(new File(dir, "paper.img"));
        a.paperEnd = read(new File(dir, "paper_end.img"));
        a.button = read(new File(dir, "button.img"));
        a.buttonDown = read(new File(dir, "button_down.img"));
        a.buttonShadow = read(new File(dir, "button_shadow.img"));
        return a;
    }

    private static Bitmap read(File f) { return read(f, new int[4]); }

    static Bitmap read(File f, int[] box) {
        if (!f.isFile()) return null;
        try (FileChannel in = FileChannel.open(f.toPath(), StandardOpenOption.READ)) {
            ByteBuffer h = ByteBuffer.allocate(8).order(ByteOrder.LITTLE_ENDIAN);
            if (in.read(h, 0) != 8) return null;
            int w = h.getInt(0), ht = h.getInt(4);
            if (w <= 0 || ht <= 0 || w > 4096 || ht > 4096) return null;
            Bitmap b = Bitmap.createBitmap(w, ht, Bitmap.Config.ARGB_8888);
            if (Native.readMenuImage(f.getPath(), b, box)) return b;
            b.recycle();
            return null;
        } catch (IOException e) {
            return null;
        }
    }

    static Space parse(List<String> lines) { return parse(lines, STARS); }

    static Space parse(List<String> lines, String[] names) {
        try {
            if (lines.size() != names.length + 1) return null;
            String[] head = lines.get(0).trim().split(" ");
            if (head.length != 3 || !head[0].equals("scroll")) return null;
            Space s = new Space(names.length);
            s.dx = Float.parseFloat(head[1]);
            s.dy = Float.parseFloat(head[2]);
            if (!(Math.abs(s.dx) < 1) || !(Math.abs(s.dy) < 1)) return null;
            for (int i = 0; i < names.length; i++) {
                String[] v = lines.get(i + 1).trim().split(" ");
                if (v.length < 3 || !v[0].equals(names[i])) return null;
                int frames = Integer.parseInt(v[1]), step = Integer.parseInt(v[2]), n = (frames + step - 1) / Math.max(1, step);
                if (frames < 1 || step < 1 || (i > 0 && step != s.step) || v.length != 3 + 6 * n) return null;
                s.step = step;
                s.frames[i] = frames;
                s.colours[i] = new float[6 * n];
                for (int k = 0; k < 6 * n; k++) {
                    float c = Float.parseFloat(v[3 + k]);
                    if (!(c >= 0 && c <= 8)) return null;
                    s.colours[i][k] = c;
                }
            }
            return s;
        } catch (NumberFormatException e) {
            return null;
        }
    }

    static void sample(Space s, int star, float frame, float w, float[] out) {
        float[] c = s.colours[star];
        int n = c.length / 6;
        float at = (((frame % s.frames[star]) + s.frames[star]) % s.frames[star]) / s.step;
        int i = (int) at % n, j = (i + 1) % n;
        float f = at - (int) at;
        for (int k = 0; k < 6; k++) out[k] += w * (c[i * 6 + k] + (c[j * 6 + k] - c[i * 6 + k]) * f);
    }

    static void colour(Space s, float seconds, float hold, float[] out) {
        java.util.Arrays.fill(out, 0, 6, 0f);
        long step = (long) Math.floor(seconds / hold);
        int star = (int) (step % STARS.length), next = (star + 1) % STARS.length;
        float into = seconds - step * hold, w = Math.max(0f, Math.min(1f, (into - (hold - FADE)) / FADE));
        w = w * w * (3 - 2 * w);
        float frame = seconds * FPS;
        sample(s, star, frame, 1 - w, out);
        sample(s, next, frame, w, out);
    }

    static float[] scroll(Space s, float seconds) {
        float frame = seconds * FPS, u = -s.dx * frame, v = -s.dy * frame;
        return new float[] {(u - (float) Math.floor(u)) * s.tint.getWidth(), (v - (float) Math.floor(v)) * s.tint.getHeight()};
    }

    static final boolean SHADERS = Build.VERSION.SDK_INT >= Build.VERSION_CODES.TIRAMISU;

    static boolean canDraw(Art a) { return a != null && a.space != null && (SHADERS || a.space.layers != null); }

    static Bitmap[] layers(Bitmap tint, Bitmap mask) {
        if (mask.getWidth() != tint.getWidth() || mask.getHeight() != tint.getHeight()) return null;
        return new Bitmap[] {times(tint, mask, -1, 255), times(tint, mask, 1, 0)};
    }

    private static Bitmap times(Bitmap tint, Bitmap mask, float red, float add) {
        Bitmap b = tint.copy(Bitmap.Config.ARGB_8888, true);
        Paint p = new Paint();
        p.setBlendMode(BlendMode.MULTIPLY);
        p.setColorFilter(new ColorMatrixColorFilter(new float[] {red, 0, 0, 0, add, red, 0, 0, 0, add, red, 0, 0, 0, add, 0, 0, 0, 0, 255}));
        new Canvas(b).drawBitmap(mask, 0, 0, p);
        return b;
    }

    static final String SHADER = "uniform shader tint;\n"
            + "uniform shader mask;\n"
            + "uniform float2 scroll;\n"
            + "uniform float scale;\n"
            + "uniform half3 a1;\n"
            + "uniform half3 a2;\n"
            + "uniform half light;\n"
            + "half4 main(float2 p) {\n"
            + "    float2 q = p * scale + scroll;\n"
            + "    half3 t = pow(tint.eval(q).rgb, half3(2.2));\n"
            + "    half3 c = mix(a1, a2, mask.eval(q).r) * t;\n"
            + "    c = pow(clamp(c, 0.0, 1.0), half3(1.0 / 2.2));\n"
            + "    return half4(mix(c, half3(1.0), light), 1.0);\n"
            + "}\n";

    interface Fill {
        void draw(Canvas canvas, Rect b, float[] c, float[] scroll, float scale);
    }

    static final class ShaderFill implements Fill {
        private final android.graphics.RuntimeShader shader = new android.graphics.RuntimeShader(SHADER);
        private final Paint paint = new Paint();

        ShaderFill(Space s) {
            shader.setInputShader("tint", SpaceDrawable.tiled(s.tint));
            shader.setInputShader("mask", SpaceDrawable.tiled(s.mask));
            paint.setShader(shader);
        }

        @Override
        public void draw(Canvas canvas, Rect b, float[] c, float[] scroll, float scale) {
            shader.setFloatUniform("a1", c[0], c[1], c[2]);
            shader.setFloatUniform("a2", c[3], c[4], c[5]);
            shader.setFloatUniform("scroll", scroll[0], scroll[1]);
            shader.setFloatUniform("scale", scale);
            shader.setFloatUniform("light", 0f);
            canvas.drawRect(b, paint);
        }
    }

    static final class LayerFill implements Fill {
        private final BitmapShader[] shaders = new BitmapShader[2];
        private final Paint[] paints = new Paint[2];
        private final Matrix place = new Matrix();
        private final ColorMatrix colours = new ColorMatrix();

        LayerFill(Bitmap[] layers) {
            for (int i = 0; i < 2; i++) {
                shaders[i] = new BitmapShader(layers[i], Shader.TileMode.REPEAT, Shader.TileMode.REPEAT);
                paints[i] = new Paint(Paint.FILTER_BITMAP_FLAG);
                paints[i].setShader(shaders[i]);
            }
            paints[1].setBlendMode(BlendMode.PLUS);
        }

        private static float shown(float c) { return (float) Math.pow(c, 1 / 2.2); }

        @Override
        public void draw(Canvas canvas, Rect b, float[] c, float[] scroll, float scale) {
            place.setTranslate(-scroll[0], -scroll[1]);
            place.postScale(1 / scale, 1 / scale);
            for (int i = 0; i < 2; i++) {
                shaders[i].setLocalMatrix(place);
                colours.setScale(shown(c[3 * i]), shown(c[3 * i + 1]), shown(c[3 * i + 2]), 1);
                paints[i].setColorFilter(new ColorMatrixColorFilter(colours));
                canvas.drawRect(b, paints[i]);
            }
        }
    }

    static final class SpaceDrawable extends Drawable {
        private final Space s;
        private final Fill fill;
        private final float[] c = new float[6];
        private final Pacer pacer = new Pacer(this::invalidateSelf);

        SpaceDrawable(Space s) {
            this.s = s;
            fill = SHADERS ? new ShaderFill(s) : new LayerFill(s.layers);
        }

        static BitmapShader tiled(Bitmap b) {
            BitmapShader t = new BitmapShader(b, Shader.TileMode.REPEAT, Shader.TileMode.REPEAT);
            t.setFilterMode(BitmapShader.FILTER_MODE_LINEAR);
            return t;
        }

        @Override
        public void draw(Canvas canvas) {
            Rect b = getBounds();
            if (b.isEmpty()) return;
            float t = seconds(SystemClock.uptimeMillis());
            colour(s, t, HOLD, c);
            float[] at = scroll(s, t);
            fill.draw(canvas, b, c, at, 1080f / b.height());
            pacer.next();
        }

        @Override public void setAlpha(int alpha) {}
        @Override public void setColorFilter(ColorFilter cf) {}
        @Override public int getOpacity() { return PixelFormat.OPAQUE; }
    }

    static final int SETTINGS_FPS = 30;
    static volatile int fps = SETTINGS_FPS;

    static volatile int bottomFps = 60;

    static int capped(int fps, int most) { return fps / ((fps + most - 1) / most); }

    static final long PACE_SLACK = 1_000_000;

    static long pace(long next, long now, long period) {
        if (now < next - PACE_SLACK) return -1;
        return now - next > period ? now + period : next + period;
    }

    static final class Pacer implements android.view.Choreographer.FrameCallback {
        private final Runnable draw;
        private long next;
        private boolean posted;

        private final boolean bottom;

        Pacer(Runnable draw) { this(draw, false); }

        Pacer(Runnable draw, boolean bottom) {
            this.draw = draw;
            this.bottom = bottom;
        }

        void next() {
            if (posted) return;
            posted = true;
            android.view.Choreographer.getInstance().postFrameCallback(this);
        }

        @Override
        public void doFrame(long now) {
            posted = false;
            long at = pace(next, now, 1_000_000_000L / (bottom ? capped(fps, bottomFps) : fps));
            if (at < 0) {
                next();
                return;
            }
            next = at;
            draw.run();
        }
    }

    static void drawButton(Canvas canvas, RectF box, Art look, boolean down, String text, Paint art, Paint label, float[] idle) {
        drawButton(canvas, box, look, down, text, text, 0, art, label, idle);
    }

    static void drawButton(Canvas canvas, RectF box, Art look, boolean down, String text, String other, float mix, Paint art, Paint label, float[] idle) {
        canvas.save();
        canvas.translate(0, -idle[0] * box.height());
        canvas.rotate((float) Math.toDegrees(-idle[1]), box.centerX(), box.centerY());
        int alpha = art.getAlpha();
        Bitmap back = mix > 0 ? GameIcons.get(down ? GameIcons.GAME_DOWN : GameIcons.GAME) : null;
        String caps = other.toUpperCase(java.util.Locale.ROOT);
        boolean likeTop = back != null && GameFont.covers(caps);
        if (mix < 1 || !likeTop) {
            RectF at = drawPlate(canvas, box, look, down, art);
            Bitmap plate = down ? look.buttonDown : look.button;
            Rect seen = GameUi.opaque(plate);
            float middle = at.top + (seen.top + seen.bottom) / 2f * at.height() / plate.getHeight();
            if (mix < 1) drawLabel(canvas, at, middle, text, Math.round(alpha * (1 - mix)), art, label);
            if (mix > 0 && !likeTop) drawLabel(canvas, at, middle, other, Math.round(alpha * mix), art, label);
        }
        if (likeTop) drawBack(canvas, box, back, caps, Math.round(alpha * mix), art);
        art.setAlpha(alpha);
        canvas.restore();
    }

    private static void drawBack(Canvas canvas, RectF box, Bitmap plate, String text, int alpha, Paint art) {
        int layer = alpha < 255 ? canvas.saveLayerAlpha(box.left, box.top, box.right, box.bottom, alpha) : canvas.save();
        art.setAlpha(255);
        GameUi.drawPill(canvas, plate, box);
        float s = Math.min(box.height() * 0.62f / GameFont.cellHeight(), (box.width() - box.height() * 0.6f) / GameFont.width(text));
        float x = box.centerX() - (GameFont.width(text) / 2 + GameFont.labelLeft(text)) * s, y = box.centerY() - GameFont.cellHeight() * s / 2;
        GameFont.draw(canvas, GameFont.label(text, 0xFFFFFFFF, GameUi.STRIP_EDGE, s), x, y, art);
        canvas.restoreToCount(layer);
    }

    private static RectF drawPlate(Canvas canvas, RectF box, Art look, boolean down, Paint art) {
        Bitmap b = down ? look.buttonDown : look.button;
        float k = Math.min(box.width() / b.getWidth(), box.height() / b.getHeight()), w = b.getWidth() * k, h = b.getHeight() * k;
        RectF at = new RectF(box.centerX() - w / 2, box.centerY() - h / 2, box.centerX() + w / 2, box.centerY() + h / 2);
        canvas.drawBitmap(look.buttonShadow, null, at, art);
        canvas.drawBitmap(b, null, at, art);
        return at;
    }

    private static void drawLabel(Canvas canvas, RectF at, float middle, String text, int alpha, Paint art, Paint label) {
        GameFont.Font f = usable(GameFont.get(GameFont.POP), text);
        float th = at.height() * 0.42f;
        if (f != null) {
            int[] tb = GameFont.box(f, text, 0);
            float s = th / f.cellH, tw = (tb[0] - tb[2]) * s;
            float x = at.centerX() - tw / 2 - tb[2] * s, y = middle - (f.top + f.end) / 2f * s;
            int was = art.getAlpha();
            art.setAlpha(alpha);
            GameFont.draw(canvas, GameFont.label(f, text, LABEL, LABEL, 0, s), x, y, art);
            art.setAlpha(was);
            return;
        }
        label.setColor(LABEL);
        label.setAlpha(alpha);
        label.setTextSize(th * 0.8f);
        label.setTextAlign(Paint.Align.CENTER);
        canvas.drawText(text, at.centerX(), middle + th * 0.28f, label);
    }

    static boolean hasButton(Art a) { return a != null && a.button != null && a.buttonDown != null && a.buttonShadow != null; }

    static final class Strip extends Drawable {
        private final Art a;
        private final android.view.ViewGroup column;
        private final float margin, ew;
        private final Paint paint = new Paint(Paint.FILTER_BITMAP_FLAG);

        Strip(Art a, android.view.ViewGroup column, float margin, float endHeight) {
            this.a = a;
            this.column = column;
            this.margin = margin;
            this.ew = endWidth(a, endHeight);
            paint.setAlpha(158);
        }

        static float endWidth(Art a, float h) { return a.paperEnd.getWidth() * h / (a.paperEnd.getHeight() / 3f); }

        static int pad(Art a, float h, float margin) { return Math.round(endWidth(a, h) + margin); }

        static float[] span(float left, float right, float textRight, float end, float margin) {
            float r = Math.min(right, textRight + margin + end);
            return new float[] {left, Math.max(left + 2 * end, r)};
        }

        @Override
        public void draw(Canvas canvas) {
            RectF b = new RectF(getBounds());
            if (b.isEmpty()) return;
            float text = 0;
            for (int i = 0; i < column.getChildCount(); i++) text = Math.max(text, column.getChildAt(i).getRight());
            float[] x = span(b.left, b.right, b.left + text, ew, margin);
            int ph = a.paper.getHeight() / 3, eh = a.paperEnd.getHeight() / 3;
            int sw = Math.max(1, Math.min(a.paper.getWidth(), Math.round((x[1] - x[0] - 2 * ew) * ph / b.height())));
            canvas.drawBitmap(a.paper, new Rect(0, 0, sw, ph), new RectF(x[0] + ew, b.top, x[1] - ew, b.bottom), paint);
            Rect end = new Rect(0, 0, a.paperEnd.getWidth(), eh);
            canvas.drawBitmap(a.paperEnd, end, new RectF(x[1] - ew, b.top, x[1], b.bottom), paint);
            canvas.save();
            canvas.scale(-1, 1, x[0] + ew / 2, b.centerY());
            canvas.drawBitmap(a.paperEnd, end, new RectF(x[0], b.top, x[0] + ew, b.bottom), paint);
            canvas.restore();
        }

        @Override public void setAlpha(int alpha) {}
        @Override public void setColorFilter(ColorFilter cf) {}
        @Override public int getOpacity() { return PixelFormat.TRANSLUCENT; }
    }

    static final class Frame extends Drawable {
        private final Art a;
        private final float edge;
        private final Paint paint = new Paint(Paint.FILTER_BITMAP_FLAG), wash = new Paint();

        Frame(Art a, float edge) {
            this.a = a;
            this.edge = edge;
            wash.setColor(0x78FFFFFF);
        }

        @Override
        public void draw(Canvas canvas) {
            RectF b = new RectF(getBounds()), in = new RectF(b);
            in.inset(edge, edge);
            if (in.isEmpty()) return;
            canvas.save();
            canvas.clipOutRect(in);
            canvas.drawBitmap(a.paper, null, b, paint);
            canvas.restore();
            canvas.drawRect(in, wash);
        }

        @Override public void setAlpha(int alpha) {}
        @Override public void setColorFilter(ColorFilter cf) {}
        @Override public int getOpacity() { return PixelFormat.TRANSLUCENT; }
    }
}
