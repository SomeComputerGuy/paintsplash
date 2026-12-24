package io.github.somecomputerguy.paintsplash;

import android.content.Context;
import android.graphics.Bitmap;
import android.graphics.Canvas;
import android.graphics.Paint;
import android.graphics.drawable.Drawable;
import android.widget.TextView;

import java.util.ArrayList;
import java.util.List;

final class MenuText extends TextView implements TextAhead.Text {
    private static final Paint ART = new Paint(Paint.FILTER_BITMAP_FLAG);
    private GameFont.Font font;
    private int fill, edge, style;
    private float shrink = 1, drawnAt;
    private List<String> lines = new ArrayList<>();
    private final List<Bitmap> drawn = new ArrayList<>();

    MenuText(Context c) { super(c); }

    void font(GameFont.Font f, int fill, int edge, int style) {
        font = f;
        this.fill = fill;
        this.edge = edge;
        this.style = style;
        drawn.clear();
        requestLayout();
        invalidate();
    }

    @Override
    protected void onTextChanged(CharSequence text, int start, int before, int after) {
        super.onTextChanged(text, start, before, after);
        requestLayout();
    }

    private GameFont.Font shown() { return font == null ? null : MenuArt.usable(font, getText().toString()); }

    private float scale(GameFont.Font f) { return shrink * getTextSize() * 0.95f / f.baseline; }

    float widestWord() {
        GameFont.Font f = shown();
        return f == null ? 0 : GameFont.widestWord(f, getText().toString()) * scale(f) / shrink;
    }

    @Override
    protected void onMeasure(int wSpec, int hSpec) {
        super.onMeasure(wSpec, hSpec);
        GameFont.Font f = shown();
        if (f == null) return;
        shrink = 1;
        int pads = getCompoundPaddingLeft() + getCompoundPaddingRight();
        float free = MeasureSpec.getMode(wSpec) == MeasureSpec.UNSPECIFIED ? Float.MAX_VALUE : MeasureSpec.getSize(wSpec) - pads;
        shrink = Math.max(0.5f, Math.min(1, free / Math.max(1, widestWord())));
        float k = scale(f), room = free / k + 0.01f;
        List<String> now = GameFont.wrap(f, getText().toString(), Math.max(1, room));
        if (!now.equals(lines)) drawn.clear();
        lines = now;
        float widest = 0;
        for (String l : lines) {
            int[] b = GameFont.box(f, l, style);
            widest = Math.max(widest, (b[0] - b[2]) * k);
        }
        int w = MeasureSpec.getMode(wSpec) == MeasureSpec.EXACTLY ? MeasureSpec.getSize(wSpec)
                : resolveSize(Math.max(getSuggestedMinimumWidth(), Math.round(widest) + pads), wSpec);
        int h = Math.round(lines.size() * f.cellH * k) + getCompoundPaddingTop() + getCompoundPaddingBottom();
        setMeasuredDimension(w, resolveSize(Math.max(h, getSuggestedMinimumHeight()), hSpec));
    }

    private boolean ready(float k) { return drawn.size() == lines.size() && drawnAt == k; }

    @Override
    public void ahead(List<Runnable> work) {
        GameFont.Font f = shown();
        if (f == null || ready(scale(f))) return;
        float k = scale(f);
        for (String s : lines)
            if (!s.isEmpty() && GameFont.kept(f, s, fill, edge, style, k) == null) {
                int ink = fill, rim = edge, look = style;
                work.add(() -> GameFont.label(f, s, ink, rim, look, k));
            }
    }

    @Override
    protected void onDraw(Canvas canvas) {
        GameFont.Font f = shown();
        if (f == null) {
            super.onDraw(canvas);
            return;
        }
        float k = scale(f), line = f.cellH * k, top = getCompoundPaddingTop() + (getHeight() - getCompoundPaddingTop() - getCompoundPaddingBottom() - lines.size() * line) / 2;
        Drawable d = getCompoundDrawables()[0];
        if (d != null) {
            canvas.save();
            canvas.translate(getPaddingLeft(), (getHeight() - d.getBounds().height()) / 2f);
            d.draw(canvas);
            canvas.restore();
        }
        if (!ready(k)) {
            drawn.clear();
            drawnAt = k;
            for (String s : lines) drawn.add(s.isEmpty() ? null : GameFont.label(f, s, fill, edge, style, k));
        }
        for (int i = 0; i < lines.size(); i++) {
            String s = lines.get(i);
            Bitmap b = drawn.get(i);
            if (b == null) continue;
            int[] box = GameFont.box(f, s, style);
            float room = getWidth() - getCompoundPaddingLeft() - getCompoundPaddingRight(), ink = (box[0] - box[2] - box[3]) * k;
            float x = getCompoundPaddingLeft() - box[2] * k + ((getGravity() & android.view.Gravity.HORIZONTAL_GRAVITY_MASK) == android.view.Gravity.CENTER_HORIZONTAL ? Math.max(0, room - ink) / 2 : 0);
            float y = top + i * line - box[3] * k;
            GameFont.draw(canvas, b, x, y, ART);
        }
    }
}
