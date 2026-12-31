package io.github.somecomputerguy.paintsplash;

import android.content.Context;
import android.graphics.Canvas;
import android.graphics.Paint;
import android.graphics.Typeface;
import android.view.View;

/** Both sticks as they are pushed, with their dead zones and full pushes, and what the game gets. */
final class StickPicture extends View {
    static final float WIDE = 700, TALL = 230;
    private static final float WAY = 72, DOT = 13;
    private final InputMapper mapper;
    private final Paint p = new Paint(Paint.ANTI_ALIAS_FLAG);
    private float[] pushed = new float[4];
    private float k;

    StickPicture(Context c, InputMapper mapper) {
        super(c);
        this.mapper = mapper;
    }

    float[] pushed() { return pushed; }

    void show(float[] sticks) {
        pushed = sticks;
        invalidate();
    }

    private void disc(Canvas c, float x, float y, float r, float line, int edge, int fill) {
        p.setColor(edge);
        c.drawCircle(x, y, r * k, p);
        p.setColor(fill);
        c.drawCircle(x, y, (r - line) * k, p);
    }

    private void text(Canvas c, String s, float x, float y, float size) {
        p.setColor(GameUi.INK);
        p.setTextSize(size * k);
        float w = p.measureText(s);
        if (w > 330 * k) p.setTextSize(size * k * 330 * k / w);
        c.drawText(s, x, y - (p.descent() + p.ascent()) / 2, p);
    }

    private String percent(float part) { return getContext().getString(R.string.opt_volume_percent, Math.round(Math.min(1, part) * 100)); }

    @Override
    protected void onDraw(Canvas c) {
        k = Math.min(getWidth() / WIDE, getHeight() / TALL);
        float left = getWidth() / 2f - WIDE * k / 2, top = getHeight() / 2f - TALL * k / 2;
        p.setTypeface(Typeface.create("sans-serif", Typeface.BOLD));
        p.setTextAlign(Paint.Align.CENTER);
        for (int i = 0; i < 2; i++) {
            float sx = pushed[2 * i], sy = pushed[2 * i + 1], dead = mapper.sticks[2 * i] / 100f, full = mapper.sticks[2 * i + 1] / 100f;
            float x = left + (175 + 350 * i) * k, y = top + 114 * k, far = (float) Math.hypot(sx, sy), in = far > 1 ? 1 / far : 1;
            text(c, getContext().getString(i == 0 ? R.string.stick_left : R.string.stick_right), x, top + 12 * k, 20);
            disc(c, x, y, WAY + DOT, 2, GameUi.INK, 0xFFDCD6BE);
            disc(c, x, y, WAY * full, 2, GameUi.CYAN_DARK, 0xFFFFFFFF);
            if (dead > 0) disc(c, x, y, Math.max(4, WAY * dead), 2, 0xFF55626B, 0xFFC9C2A6);
            disc(c, x + sx * in * WAY * k, y - sy * in * WAY * k, DOT, 3, GameUi.INK, far > dead ? GameUi.YELLOW : 0xFF55626B);
            text(c, getContext().getString(R.string.stick_shows, percent(far), percent(far * mapper.radialScale(sx, sy, 2 * i))), x, top + 218 * k, 17);
        }
    }
}
