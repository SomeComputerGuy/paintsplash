package io.github.somecomputerguy.paintsplash;

import android.content.Context;
import android.graphics.Bitmap;
import android.graphics.Canvas;
import android.graphics.Paint;
import android.graphics.RectF;
import android.os.SystemClock;
import android.view.View;

final class ReaderView extends View {
    private static final int TALL = 140;
    private static final int[] KEYS = {0, 0, 16, 1, 66, 0, 82, 2, 88, 0, 94, 2, 100, 0, 116, 1, 166, 0, 182, 2, 188, 0, 194, 2, 200};

    private final Bitmap[] img;
    private final Paint paint = new Paint(Paint.FILTER_BITMAP_FLAG);
    private final RectF at = new RectF();
    private final long since = SystemClock.uptimeMillis();

    private ReaderView(Context c, Bitmap[] img) {
        super(c);
        this.img = img;
    }

    static ReaderView create(Context c) {
        Bitmap[] img = new Bitmap[GameIcons.READER.length];
        for (int i = 0; i < img.length; i++)
            if ((img[i] = GameIcons.get(GameIcons.READER[i])) == null) return null;
        return new ReaderView(c, img);
    }

    static int key(long ms) {
        long t = ms * 60 / 1000 % KEYS[KEYS.length - 1];
        int k = 0;
        while (KEYS[k + 2] <= t) k += 2;
        return k;
    }

    static long left(long ms, int key) {
        return Math.max(1, (KEYS[key + 2] * 1000L + 59) / 60 - ms % (KEYS[KEYS.length - 1] * 1000L / 60));
    }

    @Override
    protected void onMeasure(int wSpec, int hSpec) {
        int h = Math.min(img[0].getHeight(), GameUi.px(getContext(), TALL));
        setMeasuredDimension(Math.round((float) h * img[0].getWidth() / img[0].getHeight()), h);
    }

    @Override
    protected void onDraw(Canvas c) {
        long ms = SystemClock.uptimeMillis() - since;
        int k = key(ms);
        at.set(0, 0, getWidth(), getHeight());
        c.drawBitmap(img[KEYS[k + 1]], null, at, paint);
        postInvalidateDelayed(left(ms, k));
    }
}
