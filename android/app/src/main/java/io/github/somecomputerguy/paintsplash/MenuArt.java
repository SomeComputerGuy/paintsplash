package io.github.somecomputerguy.paintsplash;

import android.content.SharedPreferences;
import android.graphics.Bitmap;
import android.graphics.BitmapShader;
import android.graphics.Canvas;
import android.graphics.ColorFilter;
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
    static final int BUTTON_CLEAR = 0, BUTTON_GAME = 1;
    static final int FILL = 0xFFFFFFFF, INK = 0xFF1E1923, PAPER_INK = 0xFF2B2E24, LABEL = 0xFF3D3D3D;
    static final float HOLD = 1.5f, FADE = 0.5f, FPS = 60f;
    static final String[] STARS = {"Red", "Orange", "Yellow", "Green", "Blue", "Violet"};

    static int border(SharedPreferences p) {
        int v = p.getInt("menu_border", OUTLINE);
        return v >= OUTLINE && v <= PAPER ? v : OUTLINE;
    }

    static void setBorder(SharedPreferences p, int v) { p.edit().putInt("menu_border", v).apply(); }

    static int buttonLook(SharedPreferences p) { return p.getInt("menu_button_look", BUTTON_CLEAR) == BUTTON_GAME ? BUTTON_GAME : BUTTON_CLEAR; }

    static void setButtonLook(SharedPreferences p, int v) { p.edit().putInt("menu_button_look", v).apply(); }

    static String textFont(int border, boolean title) { return border == OUTLINE ? GameFont.POP_O : title ? GameFont.POP_L : GameFont.POP; }

    static GameFont.Font usable(GameFont.Font f, String text) { return GameFont.covers(f, text.replace("\n", "")) ? f : null; }

    static final class Space {
        Bitmap tint, mask;
        float dx, dy;
        int step;
        final int[] frames = new int[STARS.length];
        final float[][] colours = new float[STARS.length][];
    }

    static final class Art {
        Space space;
        Bitmap paper, paperEnd, button, buttonDown, buttonShadow;
    }

    private static Art art;
    private static boolean started;
    private static final List<Runnable> waiting = new ArrayList<>();

    static File dir(File filesDir) { return new File(filesDir, "menu_art/v" + VERSION); }

    static String sourceKey(String gameDir) {
        String ui = gameDir + "/content/Graphics/UI/";
        return GameIcons.sourceKey(ui + "Bg/BigStarSpace.bfres.lz", ui + "WorldTran/TN_Bg.bfres.lz", ui + "Cmn/BtnMenuDrc.bfres.lz");
    }

    static synchronized Art get() { return art; }

    static synchronized void prepare(MainActivity a, Runnable whenDone) {
        if (art != null) {
            whenDone.run();
            return;
        }
        waiting.add(whenDone);
        start(a.getFilesDir(), a.gameDir());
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
        if (!key.equals(GameIcons.marker(dir))) {
            File[] old = dir.getParentFile().listFiles();
            if (old != null) for (File f : old) Backup.deleteTree(f);
            if (dir.mkdirs()) {
                if (!build.test(dir.getAbsolutePath())) android.util.Log.w("paintsplash", what + ": not all of it could be built");
                GameIcons.mark(dir, key);
            }
        }
        return key.equals(GameIcons.marker(dir));
    }

    static Art load(File dir) throws IOException {
        Art a = new Art();
        File txt = new File(dir, "space.txt");
        if (txt.isFile()) {
            Space s = parse(Files.readAllLines(txt.toPath()));
            if (s != null && (s.tint = read(new File(dir, "tint.img"))) != null && (s.mask = read(new File(dir, "mask.img"))) != null) a.space = s;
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

    static Space parse(List<String> lines) {
        try {
            if (lines.size() != STARS.length + 1) return null;
            String[] head = lines.get(0).trim().split(" ");
            if (head.length != 3 || !head[0].equals("scroll")) return null;
            Space s = new Space();
            s.dx = Float.parseFloat(head[1]);
            s.dy = Float.parseFloat(head[2]);
            if (!(Math.abs(s.dx) < 1) || !(Math.abs(s.dy) < 1)) return null;
            for (int i = 0; i < STARS.length; i++) {
                String[] v = lines.get(i + 1).trim().split(" ");
                if (v.length < 3 || !v[0].equals(STARS[i])) return null;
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

    private static void sample(Space s, int star, float frame, float w, float[] out) {
        float[] c = s.colours[star];
        int n = c.length / 6;
        float at = (frame % s.frames[star]) / s.step;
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

    static boolean canDraw(Art a) { return a != null && a.space != null && Build.VERSION.SDK_INT >= Build.VERSION_CODES.TIRAMISU; }

    private static final String SHADER = "uniform shader tint;\n"
            + "uniform shader mask;\n"
            + "uniform float2 scroll;\n"
            + "uniform float scale;\n"
            + "uniform half3 a1;\n"
            + "uniform half3 a2;\n"
            + "half4 main(float2 p) {\n"
            + "    float2 q = p * scale + scroll;\n"
            + "    half3 t = pow(tint.eval(q).rgb, half3(2.2));\n"
            + "    half3 c = mix(a1, a2, mask.eval(q).r) * t;\n"
            + "    return half4(pow(clamp(c, 0.0, 1.0), half3(1.0 / 2.2)), 1.0);\n"
            + "}\n";

    static final class SpaceDrawable extends Drawable {
        private final Space s;
        private final float hold;
        private final android.graphics.RuntimeShader shader = new android.graphics.RuntimeShader(SHADER);
        private final Paint paint = new Paint();
        private final long start = SystemClock.uptimeMillis();
        private final float[] c = new float[6];
        private final Runnable tick = this::invalidateSelf;

        SpaceDrawable(Space s) { this(s, HOLD); }

        SpaceDrawable(Space s, float hold) {
            this.s = s;
            this.hold = hold;
            shader.setInputShader("tint", tiled(s.tint));
            shader.setInputShader("mask", tiled(s.mask));
            paint.setShader(shader);
        }

        private static BitmapShader tiled(Bitmap b) {
            BitmapShader t = new BitmapShader(b, Shader.TileMode.REPEAT, Shader.TileMode.REPEAT);
            t.setFilterMode(BitmapShader.FILTER_MODE_LINEAR);
            return t;
        }

        @Override
        public void draw(Canvas canvas) {
            Rect b = getBounds();
            if (b.isEmpty()) return;
            float t = (SystemClock.uptimeMillis() - start) / 1000f;
            colour(s, t, hold, c);
            float[] at = scroll(s, t);
            shader.setFloatUniform("a1", c[0], c[1], c[2]);
            shader.setFloatUniform("a2", c[3], c[4], c[5]);
            shader.setFloatUniform("scroll", at[0], at[1]);
            shader.setFloatUniform("scale", 1080f / b.height());
            canvas.drawRect(b, paint);
            unscheduleSelf(tick);
            scheduleSelf(tick, SystemClock.uptimeMillis() + 33);
        }

        @Override public void setAlpha(int alpha) {}
        @Override public void setColorFilter(ColorFilter cf) {}
        @Override public int getOpacity() { return PixelFormat.OPAQUE; }
    }

    static final class Strip extends Drawable {
        private final Art a;
        private final Paint paint = new Paint(Paint.FILTER_BITMAP_FLAG);

        Strip(Art a) {
            this.a = a;
            paint.setAlpha(158);
        }

        @Override
        public void draw(Canvas canvas) {
            RectF b = new RectF(getBounds());
            if (b.isEmpty()) return;
            int ph = a.paper.getHeight() / 3, eh = a.paperEnd.getHeight() / 3;
            float ew = Math.min(b.width() / 3, a.paperEnd.getWidth() * b.height() / eh);
            int sw = Math.max(1, Math.min(a.paper.getWidth(), Math.round((b.width() - 2 * ew) * ph / b.height())));
            canvas.drawBitmap(a.paper, new Rect(0, 0, sw, ph), new RectF(b.left + ew, b.top, b.right - ew, b.bottom), paint);
            Rect end = new Rect(0, 0, a.paperEnd.getWidth(), eh);
            canvas.drawBitmap(a.paperEnd, end, new RectF(b.right - ew, b.top, b.right, b.bottom), paint);
            canvas.save();
            canvas.scale(-1, 1, b.left + ew / 2, b.centerY());
            canvas.drawBitmap(a.paperEnd, end, new RectF(b.left, b.top, b.left + ew, b.bottom), paint);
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
