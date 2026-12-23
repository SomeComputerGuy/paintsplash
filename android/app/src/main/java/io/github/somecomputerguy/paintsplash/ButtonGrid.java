package io.github.somecomputerguy.paintsplash;

import android.content.Context;
import android.text.StaticLayout;
import android.text.TextPaint;
import android.util.TypedValue;
import android.view.View;
import android.view.ViewGroup;
import android.widget.TextView;

import java.util.ArrayList;
import java.util.List;

final class ButtonGrid extends ViewGroup {
    static final float READABLE = 0.8f;
    private final int gap, most, first;
    private int tall;
    private final List<TextView> buttons;
    private final float[] size;
    private int[][] at = {};

    ButtonGrid(Context c, List<TextView> buttons, int most, int tall, int gap) {
        super(c);
        this.buttons = buttons;
        this.most = most;
        this.tall = first = tall;
        this.gap = gap;
        size = new float[buttons.size()];
        for (int i = 0; i < size.length; i++) {
            TextView b = buttons.get(i);
            size[i] = b.getTextSize();
            b.setMinWidth(0);
            b.setMaxLines(1);
            b.setAutoSizeTextTypeWithDefaults(TextView.AUTO_SIZE_TEXT_TYPE_NONE);
            b.setPadding(b.getPaddingLeft(), 0, b.getPaddingRight(), 0);
            addView(b);
        }
    }

    void tall(int px) {
        for (TextView b : buttons) {
            int side = Math.round(b.getPaddingLeft() * (float) px / tall);
            b.setPadding(side, 0, side, 0);
        }
        tall = px;
        requestLayout();
    }

    private static boolean picture(TextView b) { return b.getText().length() == 0 && b.getBackground() != null && b.getBackground().getIntrinsicHeight() > 0; }

    private int pictureWidth(TextView b) { return tall * b.getBackground().getIntrinsicWidth() / b.getBackground().getIntrinsicHeight(); }

    static int[][] rows(float[] text, float[] pad, int most, float room, float gap) {
        List<int[]> rows = new ArrayList<>();
        for (int from = 0, to; from < text.length; from = to) {
            float used = 0;
            for (to = from; to < text.length && to - from < most; to++) {
                float need = (to > from ? gap : 0) + pad[to] + text[to] * READABLE;
                if (to > from && used + need > room) break;
                used += need;
            }
            rows.add(new int[] {from, to});
        }
        return rows.toArray(new int[0][]);
    }

    static float[] widths(float[] text, float[] pad, int from, int to, int most, float room, float gap) {
        int n = to - from;
        float cell = (room - gap * (Math.max(n, most) - 1)) / Math.max(n, most), sum = 0, pads = 0;
        boolean even = true;
        for (int i = from; i < to; i++) {
            even &= pad[i] + text[i] <= cell;
            sum += text[i];
            pads += pad[i];
        }
        float free = room - gap * (n - 1) - pads;
        float[] w = new float[n];
        for (int i = 0; i < n; i++) w[i] = even ? cell : pad[from + i] + text[from + i] * free / sum;
        return w;
    }

    private static boolean gameFont(TextView b) { return b instanceof GameUi.OutlinedText && GameFont.covers(b.getText().toString()); }

    private boolean fits(TextView b, float size, int wide) {
        TextPaint p = new TextPaint(b.getPaint());
        p.setTextSize(size);
        String s = b.getText().toString();
        StaticLayout l = StaticLayout.Builder.obtain(s, 0, s.length(), p, Math.max(1, wide - b.getCompoundPaddingLeft() - b.getCompoundPaddingRight()))
                .setUseLineSpacingFromFallbacks(b.isFallbackLineSpacing()).build();
        return l.getLineCount() <= 1 && l.getHeight() <= tall - b.getCompoundPaddingTop() - b.getCompoundPaddingBottom();
    }

    @Override
    protected void onMeasure(int wSpec, int hSpec) {
        int n = size.length;
        float[] text = new float[n], pad = new float[n];
        for (int i = 0; i < n; i++) {
            TextView b = buttons.get(i);
            String s = b.getText().toString();
            TextPaint p = new TextPaint(b.getPaint());
            p.setTextSize(size[i] * tall / first);
            text[i] = 2 + (gameFont(b) ? ((GameUi.OutlinedText) b).textWidth(s, tall) : p.measureText(s));
            pad[i] = b.getCompoundPaddingLeft() + b.getCompoundPaddingRight();
            if (picture(b)) {
                text[i] = 0;
                pad[i] = pictureWidth(b);
            }
        }
        int free = MeasureSpec.getMode(wSpec) == MeasureSpec.UNSPECIFIED ? Integer.MAX_VALUE / 4 : MeasureSpec.getSize(wSpec);
        float widest = 0;
        for (int i = 0; i < n; i++) widest = Math.max(widest, pad[i] + text[i]);
        int room = MeasureSpec.getMode(wSpec) == MeasureSpec.EXACTLY ? free : (int) Math.min(free, most * widest + gap * (most - 1));
        int[][] rows = rows(text, pad, most, room, gap);
        int cols = 1;
        for (int[] r : rows) cols = Math.max(cols, r[1] - r[0]);
        at = new int[n][];
        float scale = 1;
        for (int k = 0; k < rows.length; k++) {
            float[] w = widths(text, pad, rows[k][0], rows[k][1], cols, room, gap);
            float x = room + gap;
            for (float v : w) x -= v + gap;
            x /= 2;
            for (int j = 0; j < w.length; j++) {
                int i = rows[k][0] + j;
                at[i] = new int[] {Math.round(x), k * (tall + gap), Math.round(x + w[j]) - Math.round(x)};
                if (text[i] > 0) scale = Math.min(scale, (at[i][2] - pad[i]) / text[i]);
                else {
                    int wide = Math.min(at[i][2], (int) pad[i]);
                    at[i][0] += (at[i][2] - wide) / 2;
                    at[i][2] = wide;
                }
                x += w[j] + gap;
            }
        }
        for (int i = 0; i < n; i++)
            while (!gameFont(buttons.get(i)) && scale > 0.4f && !fits(buttons.get(i), size[i] * tall / first * scale, at[i][2])) scale -= 0.02f;
        for (int i = 0; i < n; i++) {
            TextView b = buttons.get(i);
            if (gameFont(b) && !picture(b)) ((GameUi.OutlinedText) b).gameFontScale = scale * tall * ((GameUi.OutlinedText) b).fit / GameFont.cellHeight();
            else b.setTextSize(TypedValue.COMPLEX_UNIT_PX, size[i] * tall / first * scale);
            b.measure(MeasureSpec.makeMeasureSpec(at[i][2], MeasureSpec.EXACTLY), MeasureSpec.makeMeasureSpec(tall, MeasureSpec.EXACTLY));
        }
        setMeasuredDimension(room, resolveSize(rows.length * (tall + gap) - gap, hSpec));
    }

    @Override
    protected void onLayout(boolean changed, int l, int t, int r, int b) {
        for (int i = 0; i < at.length; i++) {
            View v = buttons.get(i);
            v.layout(at[i][0], at[i][1], at[i][0] + at[i][2], at[i][1] + tall);
        }
    }
}
