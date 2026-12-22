package io.github.somecomputerguy.paintsplash;

import android.graphics.Bitmap;
import android.graphics.Canvas;
import android.graphics.ColorFilter;
import android.graphics.Paint;
import android.graphics.PixelFormat;
import android.graphics.RectF;
import android.graphics.drawable.Drawable;
import android.os.SystemClock;

final class PaintMeter extends Drawable {
    static final int TUBES = 3, MAX_LEVEL = 10000;
    static final float LONG = 120, WIDE = 32, GAP = 1, PAD_Y = 6, EDGE = 2;
    static final float W = TUBES * LONG + (TUBES - 1) * GAP, H = WIDE + 2 * PAD_Y;
    private static final float SHINE = 0.2f, GLIDE_MS = 250, NEAR = 4;

    private final Bitmap back, frame, scale, shine;
    private final Bitmap[] paints;
    private final Paint paint = new Paint(Paint.FILTER_BITMAP_FLAG | Paint.ANTI_ALIAS_FLAG);
    private final RectF tube = new RectF(0, 0, WIDE, LONG), fill = new RectF();
    private float shown;
    private int target, alpha = 255;
    private long last;

    private PaintMeter(Bitmap back, Bitmap frame, Bitmap scale, Bitmap shine, Bitmap[] paints) {
        this.back = back;
        this.frame = frame;
        this.scale = scale;
        this.shine = shine;
        this.paints = paints;
    }

    static PaintMeter create() {
        Bitmap[] paints = {GameIcons.get(GameIcons.METER_RED), GameIcons.get(GameIcons.METER_BLUE), GameIcons.get(GameIcons.METER_YELLOW)};
        Bitmap back = GameIcons.get(GameIcons.METER_BACK), frame = GameIcons.get(GameIcons.METER_FRAME);
        Bitmap scale = GameIcons.get(GameIcons.METER_SCALE), shine = GameIcons.get(GameIcons.METER_SHINE);
        for (Bitmap p : paints) if (p == null) return null;
        return back == null || frame == null || scale == null || shine == null ? null : new PaintMeter(back, frame, scale, shine, paints);
    }

    static float share(int tube, float level) { return Math.max(0, Math.min(1, level * TUBES / MAX_LEVEL - tube)); }

    static float glide(float from, float to, long ms) {
        float left = (to - from) * (float) Math.exp(-ms / GLIDE_MS);
        return Math.abs(left) < NEAR ? to : to - left;
    }

    void move() {
        if (shown != target) invalidateSelf();
    }

    @Override public void draw(Canvas c) {
        if (shown != target) {
            long now = SystemClock.uptimeMillis();
            shown = glide(shown, target, now - last);
            last = now;
        }
        android.graphics.Rect b = getBounds();
        float s = b.width() / W;
        for (int i = 0; i < TUBES; i++) {
            c.save();
            c.translate(b.left, b.top);
            c.scale(s, s);
            c.translate(i * (LONG + GAP) + LONG, PAD_Y);
            c.rotate(90);
            c.drawBitmap(back, null, tube, paint);
            float share = share(i, shown);
            if (share > 0) {
                fill.set(EDGE, LONG - EDGE - share * (LONG - 2 * EDGE), WIDE - EDGE, LONG - EDGE);
                c.drawBitmap(paints[i], null, fill, paint);
            }
            paint.setAlpha(Math.round(alpha * SHINE));
            c.drawBitmap(shine, null, tube, paint);
            paint.setAlpha(alpha);
            c.drawBitmap(scale, null, tube, paint);
            c.drawBitmap(frame, null, tube, paint);
            c.restore();
        }
    }

    @Override protected boolean onLevelChange(int level) {
        if (shown == target) last = SystemClock.uptimeMillis();
        target = level;
        if (shown == 0 || level < shown) shown = level;
        invalidateSelf();
        return true;
    }

    @Override public void setAlpha(int a) {
        alpha = a;
        paint.setAlpha(a);
    }

    @Override public void setColorFilter(ColorFilter f) { paint.setColorFilter(f); }

    @Override public int getOpacity() { return PixelFormat.TRANSLUCENT; }
}
