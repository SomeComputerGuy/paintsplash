package io.github.somecomputerguy.paintsplash;

import android.content.Context;
import android.view.View;
import android.widget.FrameLayout;

/** Android ignores every further finger while the first one rests where nothing takes it (the hand that holds the
 *  phone, on the edge of the display). A view below all others takes it. */
final class Fingers {
    private Fingers() {}

    static View rest(Context c) {
        View v = new View(c);
        v.setOnTouchListener((x, e) -> true);
        return v;
    }

    static FrameLayout over(View rows) {
        FrameLayout f = new FrameLayout(rows.getContext());
        f.addView(rest(rows.getContext()), new FrameLayout.LayoutParams(-1, -1));
        f.addView(rows, new FrameLayout.LayoutParams(-1, -2));
        return f;
    }
}
