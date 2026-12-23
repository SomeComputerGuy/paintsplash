package io.github.somecomputerguy.paintsplash;

import android.graphics.Bitmap;
import android.graphics.Canvas;
import android.graphics.Matrix;
import android.graphics.Paint;
import android.graphics.Path;
import android.graphics.Rect;
import android.graphics.RectF;
import android.graphics.RenderNode;

final class CanvasLook extends Canvas {
    private int w, h, depth;
    private long seen;
    private boolean known;

    void begin(int width, int height) {
        w = width;
        h = height;
        depth = 1;
        seen = 0;
        known = true;
        add(w);
        add(h);
    }

    boolean known() { return known; }

    long seen() { return seen; }

    private void add(long v) { seen = (seen ^ v) * 0x9E3779B97F4A7C15L ^ seen >>> 29; }

    private void add(float v) { add(Float.floatToRawIntBits(v)); }

    private void add(Bitmap b) {
        add(System.identityHashCode(b));
        add(b.getGenerationId());
    }

    private void add(Paint p) {
        if (p == null) {
            add(-1);
            return;
        }
        if (p.getShader() != null || p.getMaskFilter() != null || p.getPathEffect() != null || p.getXfermode() != null) known = false;
        add(p.getColor());
        add(System.identityHashCode(p.getColorFilter()));
        add(p.getStrokeWidth());
        add(p.getStrokeCap().ordinal());
        add(p.getStyle().ordinal());
        add(p.getFlags());
    }

    private void add(int what, float a, float b, float c, float d) {
        add(what);
        add(a);
        add(b);
        add(c);
        add(d);
    }

    @Override public boolean isHardwareAccelerated() { return true; }
    @Override public int getWidth() { return w; }
    @Override public int getHeight() { return h; }

    @Override
    public int save() {
        add(1);
        return depth++;
    }

    @Override
    public void restore() {
        add(2);
        depth--;
    }

    @Override
    public void restoreToCount(int count) {
        add(3);
        add(count);
        depth = count;
    }

    @Override public int getSaveCount() { return depth; }

    @Override
    public int saveLayerAlpha(float l, float t, float r, float b, int alpha) {
        add(4, l, t, r, b);
        add(alpha);
        return depth++;
    }

    @Override public void translate(float x, float y) { add(5, x, y, 0, 0); }
    @Override public void scale(float x, float y) { add(6, x, y, 0, 0); }
    @Override public void rotate(float by) { add(7, by, 0, 0, 0); }

    @Override
    public boolean clipRect(float l, float t, float r, float b) {
        add(8, l, t, r, b);
        return true;
    }

    @Override public boolean clipRect(RectF r) { return clipRect(r.left, r.top, r.right, r.bottom); }
    @Override public boolean clipRect(Rect r) { return clipRect((float) r.left, r.top, r.right, r.bottom); }
    @Override public boolean clipRect(int l, int t, int r, int b) { return clipRect((float) l, t, r, b); }

    @Override
    public boolean clipOutRect(float l, float t, float r, float b) {
        add(9, l, t, r, b);
        return true;
    }

    @Override public boolean clipOutRect(RectF r) { return clipOutRect(r.left, r.top, r.right, r.bottom); }

    @Override
    public void drawColor(int colour) {
        add(10);
        add(colour);
    }

    @Override
    public void drawBitmap(Bitmap b, float x, float y, Paint p) {
        add(11, x, y, 0, 0);
        add(b);
        add(p);
    }

    @Override
    public void drawBitmap(Bitmap b, Rect from, RectF to, Paint p) {
        add(12, to.left, to.top, to.right, to.bottom);
        if (from != null) add(13, from.left, from.top, from.right, from.bottom);
        add(b);
        add(p);
    }

    @Override
    public void drawLine(float x, float y, float toX, float toY, Paint p) {
        add(14, x, y, toX, toY);
        add(p);
    }

    @Override
    public void drawPoints(float[] at, Paint p) {
        add(15);
        for (float v : at) add(v);
        add(p);
    }

    @Override public void drawBitmap(Bitmap b, Matrix m, Paint p) { known = false; }
    @Override public void drawBitmap(Bitmap b, Rect from, Rect to, Paint p) { known = false; }
    @Override public void drawBitmapMesh(Bitmap b, int w, int h, float[] at, int from, int[] colours, int first, Paint p) { known = false; }
    @Override public void drawRoundRect(RectF r, float x, float y, Paint p) { known = false; }
    @Override public void drawRoundRect(float l, float t, float r, float b, float x, float y, Paint p) { known = false; }
    @Override public void drawOval(RectF r, Paint p) { known = false; }
    @Override public void drawOval(float l, float t, float r, float b, Paint p) { known = false; }
    @Override public void drawArc(RectF r, float from, float by, boolean centre, Paint p) { known = false; }
    @Override public void drawLines(float[] at, Paint p) { known = false; }
    @Override public void drawPaint(Paint p) { known = false; }
    @Override public void drawText(String text, int from, int to, float x, float y, Paint p) { known = false; }
    @Override public void drawText(CharSequence text, int from, int to, float x, float y, Paint p) { known = false; }
    @Override public void setMatrix(Matrix m) { known = false; }
    @Override public void skew(float x, float y) { known = false; }

    @Override
    public int saveLayer(float l, float t, float r, float b, Paint p) {
        known = false;
        return depth++;
    }

    @Override
    public int saveLayer(RectF r, Paint p) {
        known = false;
        return depth++;
    }

    @Override public void drawRect(float l, float t, float r, float b, Paint p) { known = false; }
    @Override public void drawRect(RectF r, Paint p) { known = false; }
    @Override public void drawRect(Rect r, Paint p) { known = false; }
    @Override public void drawCircle(float x, float y, float r, Paint p) { known = false; }
    @Override public void drawPath(Path path, Paint p) { known = false; }
    @Override public void drawText(String text, float x, float y, Paint p) { known = false; }
    @Override public void drawRenderNode(RenderNode node) { known = false; }
    @Override public void concat(Matrix m) { known = false; }

    @Override
    public boolean clipPath(Path path) {
        known = false;
        return true;
    }
}
