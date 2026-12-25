package io.github.somecomputerguy.paintsplash;

import android.content.Context;
import android.graphics.Canvas;
import android.graphics.Paint;
import android.graphics.Path;
import android.graphics.RectF;
import android.os.SystemClock;

import java.util.function.Consumer;

final class PointerView extends SeeThroughView {
    private static final Paint PAINT = new Paint(Paint.ANTI_ALIAS_FLAG);
    private static final Path PATH = new Path();
    private static final int SETTLE_MS = 700;

    private final RectF picture = new RectF();
    private boolean shown, down;
    private float u, v;
    private float[] choice;
    private Consumer<float[]> place;
    private final float[] at = new float[4];
    private long moves;

    PointerView(Context c) { super(c); }

    void set(boolean shown, boolean down, float u, float v) {
        if (!shown && !this.shown) return;
        this.shown = shown;
        this.down = down;
        this.u = u;
        this.v = v;
        invalidate();
    }

    void setPlace(Consumer<float[]> rect) { place = rect; }

    void settle() {
        moves = SystemClock.uptimeMillis() + SETTLE_MS;
        if (choice != null) invalidate();
    }

    void setChoice(float[] box) {
        if (box == null && choice == null) return;
        choice = box;
        if (place != null) settle();
        invalidate();
    }

    @Override
    protected void onDraw(Canvas canvas) {
        if (!shown && choice == null) {
            drewNothing();
            return;
        }
        drewAnywhere();
        if (place != null) {
            place.accept(at);
            picture.set(at[0], at[1], at[0] + at[2], at[1] + at[3]);
            if (choice != null && SystemClock.uptimeMillis() < moves) postInvalidateOnAnimation();
        } else {
            picture.set(0, 0, getWidth(), getHeight());
            ControlsView.fitPicture(picture);
        }
        if (choice != null) corners(canvas, picture, choice);
        if (shown) mark(canvas, picture, down, u, v);
    }

    static void corners(Canvas canvas, RectF picture, float[] box) {
        if (box[4] > 0) {
            meter(canvas, picture, box);
            return;
        }
        float w = picture.width(), h = picture.height(), out = h * 0.012f, arm = h * 0.045f;
        float l = Math.max(picture.left + box[0] * w - out, picture.left + out), t = Math.max(picture.top + box[1] * h - out, picture.top + out);
        float r = Math.min(picture.left + box[2] * w + out, picture.right - out), b = Math.min(picture.top + box[3] * h + out, picture.bottom - out);
        PATH.rewind();
        for (int i = 0; i < 4; i++) {
            float x = i % 2 == 0 ? l : r, y = i < 2 ? t : b, dx = i % 2 == 0 ? arm : -arm, dy = i < 2 ? arm : -arm;
            PATH.moveTo(x + dx, y);
            PATH.lineTo(x, y);
            PATH.lineTo(x, y + dy);
        }
        PAINT.setStyle(Paint.Style.STROKE);
        PAINT.setStrokeCap(Paint.Cap.SQUARE);
        PAINT.setColor(0xFFFFFFFF);
        PAINT.setStrokeWidth(h * 0.022f);
        canvas.drawPath(PATH, PAINT);
        PAINT.setColor(0xFFFF5A00);
        PAINT.setStrokeWidth(h * 0.012f);
        canvas.drawPath(PATH, PAINT);
    }

    private static void meter(Canvas canvas, RectF picture, float[] box) {
        float w = picture.width(), h = picture.height(), l = picture.left + box[0] * w, t = picture.top + box[1] * h, r = picture.left + box[2] * w, b = picture.top + box[3] * h;
        PAINT.setStyle(Paint.Style.FILL);
        PAINT.setColor(0x80FFFFFF);
        canvas.save();
        canvas.clipRect(l, t, l + (r - l) * box[4], b);
        canvas.drawRoundRect(l, t, r, b, (b - t) / 2, (b - t) / 2, PAINT);
        canvas.restore();
    }

    static void mark(Canvas canvas, RectF picture, boolean down, float u, float v) {
        float x = picture.left + u * picture.width(), y = picture.top + v * picture.height(), r = picture.height() * (down ? 0.018f : 0.026f);
        PAINT.setStyle(Paint.Style.FILL);
        PAINT.setColor(down ? 0xFFFFFFFF : 0x60FFFFFF);
        canvas.drawCircle(x, y, r, PAINT);
        PAINT.setStyle(Paint.Style.STROKE);
        PAINT.setColor(0xFF000000);
        PAINT.setStrokeWidth(r * 0.5f);
        canvas.drawCircle(x, y, r, PAINT);
        PAINT.setColor(0xFFFFFFFF);
        PAINT.setStrokeWidth(r * 0.25f);
        canvas.drawCircle(x, y, r, PAINT);
    }
}
