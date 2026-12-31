package io.github.somecomputerguy.paintsplash;

import android.content.Context;
import android.graphics.Canvas;
import android.graphics.Paint;
import android.view.KeyEvent;
import android.view.View;
import android.view.ViewGroup;
import android.widget.LinearLayout;
import android.widget.Space;
import android.widget.TextView;

final class OptionRow extends LinearLayout {
    static final float LEAST_TEXT = 0.35f, LEAST_SIZE = 0.8f;
    private static final int BESIDE = 0, COLUMN = 1, BELOW = 2;
    private final int gap;
    private int form;
    private Runnable reset;

    OptionRow(Context c, int gap) {
        super(c);
        this.gap = gap;
        setBaselineAligned(false);
    }

    /** the option is not at its default: a dot, and how it gets back there */
    void changed(Runnable reset) {
        this.reset = reset;
        invalidate();
    }

    Runnable reset() { return isEnabled() ? reset : null; }

    @Override
    protected void dispatchDraw(Canvas c) {
        super.dispatchDraw(c);
        if (reset() == null) return;
        float unit = gap / OptionsMenu.ROW_GAP;
        DOT.setColor(0xFFD9480F);
        c.drawCircle(9.5f * unit, getHeight() / 2f, 4.5f * unit, DOT);
    }

    private static final Paint DOT = new Paint(Paint.ANTI_ALIAS_FLAG);

    void reach(View button) {
        setOnKeyListener((v, code, e) -> e.getAction() == KeyEvent.ACTION_DOWN
                && (code == KeyEvent.KEYCODE_DPAD_LEFT || form == COLUMN && code == KeyEvent.KEYCODE_DPAD_DOWN) && button.requestFocus());
        button.setOnKeyListener((v, code, e) -> e.getAction() == KeyEvent.ACTION_DOWN
                && (code == KeyEvent.KEYCODE_DPAD_RIGHT || form == COLUMN && code == KeyEvent.KEYCODE_DPAD_UP) && requestFocus());
    }

    private static LayoutParams params(View v) { return (LayoutParams) v.getLayoutParams(); }

    private static int exactly(int size) { return MeasureSpec.makeMeasureSpec(size, MeasureSpec.EXACTLY); }

    private int textAt() {
        for (int i = 0; i < getChildCount(); i++) if (params(getChildAt(i)).weight > 0) return i;
        return -1;
    }

    private static boolean fits(View text, int width, int row) {
        int room = width - text.getPaddingLeft() - text.getPaddingRight();
        if (room < LEAST_TEXT * row) return false;
        for (int i = 0; i < ((ViewGroup) text).getChildCount(); i++) {
            View v = ((ViewGroup) text).getChildAt(i);
            if (v instanceof MenuText && ((MenuText) v).widestWord() * LEAST_SIZE > room) return false;
        }
        return true;
    }

    @Override
    protected void onMeasure(int wSpec, int hSpec) {
        form = BESIDE;
        super.onMeasure(wSpec, hSpec);
        int at = textAt(), n = getChildCount(), inner = getMeasuredWidth() - getPaddingLeft() - getPaddingRight();
        if (at < 0 || at == n - 1) return;
        View text = getChildAt(at);
        if (fits(text, text.getMeasuredWidth(), inner)) return;
        int room = inner - params(text).leftMargin - params(text).rightMargin, high = 0, wide = 0, column = -gap, across = -gap, line = 0, controls = 0;
        for (int i = 0; i < n; i++) {
            View v = getChildAt(i);
            if (i < at) {
                room -= params(v).leftMargin + v.getMeasuredWidth() + params(v).rightMargin;
                high = v.getMeasuredHeight();
            } else if (i > at && !(v instanceof Space)) {
                controls++;
                wide = Math.max(wide, v.getMeasuredWidth());
                column += gap + v.getMeasuredHeight();
                across += gap + v.getMeasuredWidth();
                line = Math.max(line, v.getMeasuredHeight());
            }
        }
        form = fits(text, room - wide, inner) ? COLUMN : BELOW;
        text.measure(exactly(form == COLUMN ? room - wide : room), MeasureSpec.makeMeasureSpec(0, MeasureSpec.UNSPECIFIED));
        high = Math.max(high, text.getMeasuredHeight());
        high = form == COLUMN ? Math.max(high, column) : high + gap + line;
        for (int i = at + 1; i < n; i++) {
            View v = getChildAt(i);
            if (!(v instanceof TextView) || ((TextView) v).getText().length() == 0) continue;
            if (form == COLUMN) v.measure(exactly(wide), exactly(v.getMeasuredHeight()));
            else if (across > inner) v.measure(exactly(v.getMeasuredWidth() - (across - inner + controls - 1) / controls), exactly(v.getMeasuredHeight()));
        }
        setMeasuredDimension(getMeasuredWidth(), Math.max(high + getPaddingTop() + getPaddingBottom(), getSuggestedMinimumHeight()));
    }

    @Override
    protected void onLayout(boolean changed, int l, int t, int r, int b) {
        if (form == BESIDE) {
            super.onLayout(changed, l, t, r, b);
            return;
        }
        int at = textAt(), n = getChildCount(), right = r - l - getPaddingRight(), bottom = b - t - getPaddingBottom(), wide = 0, tall = -gap, line = 0;
        for (int i = at + 1; i < n; i++) {
            View v = getChildAt(i);
            if (v instanceof Space) continue;
            wide = Math.max(wide, v.getMeasuredWidth());
            tall += gap + v.getMeasuredHeight();
            line = Math.max(line, v.getMeasuredHeight());
        }
        int mid = (getPaddingTop() + (form == COLUMN ? bottom : bottom - line - gap)) / 2, x = getPaddingLeft();
        for (int i = 0; i <= at; i++) {
            View v = getChildAt(i);
            x += params(v).leftMargin;
            place(v, x, mid - v.getMeasuredHeight() / 2);
            x += v.getMeasuredWidth() + params(v).rightMargin;
        }
        if (form == BELOW) {
            for (int i = n - 1; i > at; i--) {
                View v = getChildAt(i);
                if (v instanceof Space) continue;
                right -= v.getMeasuredWidth();
                place(v, right, bottom - line + (line - v.getMeasuredHeight()) / 2);
                right -= gap;
            }
            return;
        }
        int y = mid - tall / 2;
        for (boolean value : new boolean[] {true, false})
            for (int i = at + 1; i < n; i++) {
                View v = getChildAt(i);
                if (v instanceof Space || v.isDuplicateParentStateEnabled() != value) continue;
                place(v, right - (wide + v.getMeasuredWidth()) / 2, y);
                y += v.getMeasuredHeight() + gap;
            }
    }

    private static void place(View v, int x, int y) { v.layout(x, y, x + v.getMeasuredWidth(), y + v.getMeasuredHeight()); }
}
