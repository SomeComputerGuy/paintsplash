package io.github.somecomputerguy.paintsplash;

import android.content.Context;
import android.graphics.Canvas;
import android.graphics.Paint;
import android.graphics.RectF;
import android.view.View;

final class PointerView extends View {
    private static final Paint PAINT = new Paint(Paint.ANTI_ALIAS_FLAG);

    private final RectF picture = new RectF();
    private boolean shown, down;
    private float u, v;

    PointerView(Context c) { super(c); }

    void set(boolean shown, boolean down, float u, float v) {
        if (!shown && !this.shown) return;
        this.shown = shown;
        this.down = down;
        this.u = u;
        this.v = v;
        invalidate();
    }

    @Override
    protected void onDraw(Canvas canvas) {
        if (!shown) return;
        picture.set(0, 0, getWidth(), getHeight());
        ControlsView.fitPicture(picture);
        mark(canvas, picture, down, u, v);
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
