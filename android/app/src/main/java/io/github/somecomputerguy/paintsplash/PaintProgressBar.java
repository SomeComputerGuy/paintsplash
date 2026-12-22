package io.github.somecomputerguy.paintsplash;

import android.content.Context;
import android.graphics.Bitmap;
import android.graphics.BitmapFactory;
import android.graphics.Canvas;
import android.graphics.ColorFilter;
import android.graphics.Paint;
import android.graphics.PixelFormat;
import android.graphics.RectF;
import android.graphics.drawable.Drawable;
import android.widget.ProgressBar;

final class PaintProgressBar extends ProgressBar {
    private final float maxWidth;
    private PaintMeter meter;

    PaintProgressBar(Context c) {
        super(c, null, android.R.attr.progressBarStyleHorizontal);
        maxWidth = 380 * c.getResources().getDisplayMetrics().density;
        setProgressDrawable(new Art(c));
    }

    void useMeter() {
        meter = PaintMeter.create();
        if (meter == null) return;
        setProgressDrawable(meter);
        requestLayout();
    }

    void move() {
        if (meter != null) meter.move();
    }

    @Override protected synchronized void onMeasure(int wSpec, int hSpec) {
        int w = BarArt.width(MeasureSpec.getSize(wSpec), maxWidth);
        setMeasuredDimension(w, meter != null ? Math.round(w * PaintMeter.H / PaintMeter.W) : BarArt.height(w));
    }

    static final class Art extends Drawable {
        private final Bitmap track, fill, head;
        private final Paint paint = new Paint(Paint.FILTER_BITMAP_FLAG | Paint.ANTI_ALIAS_FLAG);
        private int level;

        Art(Context c) {
            track = BitmapFactory.decodeResource(c.getResources(), R.drawable.progress_track);
            fill = BitmapFactory.decodeResource(c.getResources(), R.drawable.progress_fill);
            head = BitmapFactory.decodeResource(c.getResources(), R.drawable.progress_head);
        }

        @Override public void draw(Canvas cv) {
            android.graphics.Rect b = getBounds();
            float s = b.width() / BarArt.W, top = BarArt.trackTop();
            cv.save();
            cv.translate(b.left, b.top);
            cv.scale(s, s);
            cv.drawBitmap(track, null, new RectF(BarArt.PAD_X, top, BarArt.PAD_X + BarArt.TRACK_W, top + BarArt.TRACK_H), paint);
            cv.save();
            cv.clipRect(BarArt.PAD_X + BarArt.GROOVE_L, top + BarArt.GROOVE_T, BarArt.PAD_X + BarArt.GROOVE_R, top + BarArt.GROOVE_B);
            float fx = fill.getWidth() / BarArt.FILL_PX_W, fy = fill.getHeight() / BarArt.FILL_PX_H;
            for (float[] q : BarArt.fill(level))
                cv.drawBitmap(fill, new android.graphics.Rect(Math.round(q[0] * fx), Math.round(q[1] * fy), Math.round(q[2] * fx), Math.round(q[3] * fy)),
                        new RectF(q[4], q[5], q[6], q[7]), paint);
            cv.restore();
            float hx = BarArt.edge(level), hy = BarArt.headCentreY(), r = BarArt.HEAD / 2;
            cv.drawBitmap(head, null, new RectF(hx - r, hy - r, hx + r, hy + r), paint);
            cv.restore();
        }

        @Override protected boolean onLevelChange(int l) {
            level = l;
            invalidateSelf();
            return true;
        }

        @Override public void setAlpha(int a) { paint.setAlpha(a); }

        @Override public void setColorFilter(ColorFilter f) { paint.setColorFilter(f); }

        @Override public int getOpacity() { return PixelFormat.TRANSLUCENT; }
    }
}
