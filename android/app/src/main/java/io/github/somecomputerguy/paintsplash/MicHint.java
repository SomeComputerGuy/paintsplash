package io.github.somecomputerguy.paintsplash;

import android.content.Context;
import android.graphics.Color;
import android.graphics.RectF;
import android.view.Gravity;
import android.view.MotionEvent;
import android.view.View;
import android.view.ViewGroup;
import android.widget.FrameLayout;

import java.util.List;

/** One line over the picture, at its top or its bottom: the game listens to the GamePad's microphone, a scene can be fast-forwarded, the game is too slow. */
final class MicHint {
    private final int edge;
    private View view;

    MicHint() { this(Gravity.TOP); }

    MicHint(int edge) { this.edge = edge; }

    boolean shown() { return view != null; }

    boolean pressed() { return view != null && view.isPressed(); }

    /** null: hidden */
    void show(FrameLayout over, String text) {
        hide();
        if (text == null) return;
        FrameLayout.LayoutParams at = new FrameLayout.LayoutParams(-2, -2, edge | Gravity.CENTER_HORIZONTAL);
        at.topMargin = at.bottomMargin = GameUi.px(over.getContext(), 24);
        over.addView(view = line(over.getContext(), text), at);
    }

    void hide() {
        if (view != null && view.getParent() != null) ((ViewGroup) view.getParent()).removeView(view);
        view = null;
    }

    private static MenuText line(Context c, String text) {
        MenuText v = new MenuText(c);
        v.font(GameFont.get(GameFont.POP), Color.WHITE, 0, 0);
        v.setText(text);
        v.setTextColor(Color.WHITE);
        v.setTextSize(24);
        v.setPadding(GameUi.px(c, 24), GameUi.px(c, 10), GameUi.px(c, 24), GameUi.px(c, 10));
        v.setBackground(GameUi.slot(c, 0xD0101820, 0));
        return v;
    }

    /** a line to tap, where no button is in the upper w x h of `over`; without such a place the buttons under it still get their presses */
    void show(FrameLayout over, String text, int w, int h, List<RectF> taken, Runnable tapped) {
        hide();
        Context c = over.getContext();
        MenuText line = line(c, text);
        line.setGravity(Gravity.CENTER);
        int margin = GameUi.px(c, 24), any = View.MeasureSpec.makeMeasureSpec(0, View.MeasureSpec.UNSPECIFIED);
        int[] at = null;
        for (int size = 24; at == null && size >= 18; size -= 3) {
            line.setTextSize(size);
            line.measure(View.MeasureSpec.makeMeasureSpec(Math.max(1, w - 2 * margin), View.MeasureSpec.AT_MOST), any);
            int whole = line.getMeasuredWidth();
            for (float part : new float[] {1, 0.65f, 0.45f}) {
                line.measure(View.MeasureSpec.makeMeasureSpec(Math.round(whole * part), View.MeasureSpec.AT_MOST), any);
                at = place(w, h, line.getMeasuredWidth(), line.getMeasuredHeight(), margin, taken);
                if (at != null) break;
            }
        }
        int wide = line.getMeasuredWidth(), high = line.getMeasuredHeight();
        FrameLayout.LayoutParams p = new FrameLayout.LayoutParams(wide, high, Gravity.TOP | Gravity.LEFT);
        p.leftMargin = at != null ? at[0] : (w - wide) / 2;
        p.topMargin = at != null ? at[1] : h - margin - high;
        FrameLayout box = new FrameLayout(c) {
            @Override
            public boolean dispatchTouchEvent(MotionEvent e) {
                if (e.getActionMasked() == MotionEvent.ACTION_DOWN)
                    for (RectF r : taken) if (r.contains(getLeft() + e.getX(), getTop() + e.getY())) return false;
                return super.dispatchTouchEvent(e);
            }
        };
        box.addView(line, -1, -1);
        box.setOnClickListener(v -> tapped.run());
        box.setFocusable(false);
        over.addView(view = box, p);
    }

    /** {left, top} nearest to the middle of the lower edge, null: none */
    static int[] place(int w, int h, int wide, int high, int margin, List<RectF> taken) {
        int step = Math.max(1, margin / 4), side = (w - wide) / 2 - margin, far = Integer.MAX_VALUE;
        int[] best = null;
        for (int up = 0; up <= h - 2 * margin - high && up < far; up += step)
            for (int away = 0; away <= side && up + away < far; away += step)
                for (int left : new int[] {(w - wide) / 2 - away, (w - wide) / 2 + away}) {
                    int top = h - margin - high - up;
                    boolean free = up + away < far;
                    for (RectF r : taken) free &= r.right <= left || r.left >= left + wide || r.bottom <= top || r.top >= top + high;
                    if (!free) continue;
                    best = new int[] {left, top};
                    far = up + away;
                }
        return best;
    }
}
