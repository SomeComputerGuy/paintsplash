package io.github.somecomputerguy.paintsplash;

import android.os.Handler;
import android.os.Looper;
import android.view.View;
import android.view.ViewGroup;

import java.util.ArrayList;
import java.util.List;
import java.util.concurrent.LinkedBlockingQueue;
import java.util.concurrent.ThreadPoolExecutor;
import java.util.concurrent.TimeUnit;
import java.util.concurrent.atomic.AtomicInteger;

final class TextAhead {
    interface Text { void ahead(List<Runnable> work); }

    private static final int THREADS = Math.max(2, Math.min(4, Runtime.getRuntime().availableProcessors()));
    private static final ThreadPoolExecutor POOL = new ThreadPoolExecutor(THREADS, THREADS, 3, TimeUnit.SECONDS, new LinkedBlockingQueue<>(), r -> new Thread(r, "menu-text"));

    static {
        POOL.allowCoreThreadTimeOut(true);
    }

    private final Handler main = new Handler(Looper.getMainLooper());
    private final List<Runnable> waiting = new ArrayList<>();
    private boolean changed, working;

    void changed() { changed = true; }

    boolean shown() { return !changed && !working; }

    void whenShown(Runnable r) {
        if (changed || working) waiting.add(r);
        else r.run();
    }

    boolean mayDraw(View root) {
        if (working) return false;
        if (changed && root.getVisibility() == View.VISIBLE) {
            List<Runnable> work = new ArrayList<>();
            collect(root, work);
            if (!work.isEmpty()) {
                run(root, work);
                return false;
            }
        }
        if (root.getVisibility() != View.VISIBLE) return true;
        changed = false;
        List<Runnable> now = new ArrayList<>(waiting);
        waiting.clear();
        for (Runnable r : now) r.run();
        return true;
    }

    private void run(View root, List<Runnable> work) {
        changed = false;
        working = true;
        AtomicInteger left = new AtomicInteger(work.size());
        for (Runnable w : work)
            POOL.execute(() -> {
                try {
                    w.run();
                } catch (RuntimeException | OutOfMemoryError e) {
                    android.util.Log.w("paintsplash", "menu text: cannot draw ahead", e);
                } finally {
                    if (left.decrementAndGet() == 0) main.post(() -> {
                        working = false;
                        root.invalidate();
                    });
                }
            });
    }

    private static void collect(View v, List<Runnable> work) {
        if (v.getVisibility() != View.VISIBLE) return;
        if (v instanceof Text t) t.ahead(work);
        if (v instanceof ViewGroup g) for (int i = 0; i < g.getChildCount(); i++) collect(g.getChildAt(i), work);
    }
}
