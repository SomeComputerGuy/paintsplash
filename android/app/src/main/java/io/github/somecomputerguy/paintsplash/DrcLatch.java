package io.github.somecomputerguy.paintsplash;

import android.os.Build;
import android.util.Log;
import android.view.SurfaceControl;
import android.view.SurfaceView;
import java.util.function.Predicate;

final class DrcLatch {
    static final int PICTURES = 3;
    private final Predicate<Runnable> next;
    private int turn, latched;
    private boolean asked;

    DrcLatch(Predicate<Runnable> next) { this.next = next; }

    void reset() {
        turn++;
        latched = 0;
        asked = false;
    }

    boolean done(boolean handed) {
        if (!handed) {
            if (asked || latched > 0) reset();
            return false;
        }
        if (latched >= PICTURES) return true;
        if (!asked) {
            int now = turn;
            asked = next.test(() -> {
                if (now != turn) return;
                asked = false;
                if (++latched == PICTURES) Log.i("paintsplash", "GamePad display: Android has taken the picture for its new size");
            });
        }
        return false;
    }

    static boolean next(SurfaceView of, Runnable then) {
        if (Build.VERSION.SDK_INT < Build.VERSION_CODES.UPSIDE_DOWN_CAKE) return false;
        try {
            of.applyTransactionToFrame(new SurfaceControl.Transaction().addTransactionCommittedListener(of.getContext().getMainExecutor(), then::run));
            return true;
        } catch (IllegalStateException e) {
            return false;
        }
    }
}
