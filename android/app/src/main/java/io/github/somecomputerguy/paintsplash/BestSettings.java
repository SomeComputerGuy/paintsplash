package io.github.somecomputerguy.paintsplash;

import android.os.Handler;
import android.os.Looper;

/** "Find the best settings" (best_settings.h): measures, shows what was found and saves what the player accepts. */
final class BestSettings {
    private BestSettings() {}

    static final int IDLE = 0, RUNNING = 1, FOUND = 2, SAME = 3, LIGHTEST = 4, PROCESSOR = 5, LATER = 6, FAILED = 7, MEMORY = 8, OTHER = 9, EDGE = 10, HEAVIER = 11, STEP = 12;
    static final int KEEP = Integer.MIN_VALUE, FIRST = 4, EVERY = 250;

    private static final int STANDS_MS = 10000;  // until the game stands still: it may be writing its save

    /** Holds the game while it is there. The next dialog of a run is made before the last one lets go. */
    private static GameDialog dialog(MainActivity a) {
        GameDialog d = new GameDialog(a).title(R.string.opt_best);
        a.holdMenuPause();
        d.setOnDismissListener(x -> a.releaseMenuPause());
        return d;
    }

    static void ask(MainActivity a, String rate, Runnable changed) {
        dialog(a).message(a.getString(R.string.best_ask, rate))
                .button(R.string.opt_cancel, null).button(R.string.best_go, () -> start(a, rate, changed)).primary().show();
    }

    /** the question over the game, asked by the hint */
    static void offer(MainActivity a) {
        String rate = OptionsMenu.rateName(a);
        dialog(a).message(a.getString(R.string.best_ask, rate)).button(R.string.opt_cancel, null)
                .button(R.string.slow_hint_never, () -> a.prefs.edit().putBoolean("slow_hint", false).apply())
                .button(R.string.best_go, () -> start(a, rate, () -> {})).primary().show();
    }

    /** a result that says all there is to say about the settings it leaves in use */
    private static boolean settled(int state) { return state != IDLE && state != RUNNING && state != LATER && state != MEMORY && state != FAILED && state != STEP; }

    /** true once for every choice of settings */
    static boolean noteSettings(MainActivity a) {
        StringBuilder all = new StringBuilder(OptionsMenu.rateName(a));
        for (String option : Native.bestOptions()) all.append(' ').append(now(a, option));
        all.append(' ').append(a.prefs.getInt("dyn_res_min", 0)).append(a.prefs.getBoolean("smaa", false)).append(a.prefs.getBoolean("fsr", false));
        java.util.Set<String> seen = new java.util.HashSet<>(a.prefs.getStringSet("slow_hint_seen", java.util.Set.of()));
        if (!seen.add(Integer.toHexString(all.toString().hashCode()))) return false;
        a.prefs.edit().putStringSet("slow_hint_seen", seen).apply();
        return true;
    }

    private static int now(MainActivity a, String option) {
        switch (option) {
            case "res_scale": case "res_scale_drc": return SafeStart.used(option, MainActivity.scalePercent(a.prefs.getString(option, "auto")));
            case "shadows": return SafeStart.used(option, a.shadows());
            case "aniso": return SafeStart.used(option, a.prefs.getBoolean(option, Native.getOption(option) != 0) ? 1 : 0);
            default: return SafeStart.used(option, a.prefs.getBoolean(option, !option.equals("sharp_shadows")) ? 1 : 0);
        }
    }

    private static int label(MainActivity a, String option) {
        switch (option) {
            case "res_scale": return a.onePicture() ? R.string.opt_resolution : a.padOnSecond() ? R.string.res_group_top : R.string.res_group_tv;
            case "res_scale_drc": return a.padOnSecond() ? R.string.res_group_bottom : R.string.res_group_pad;
            case "shadows": return R.string.opt_shadows;
            case "depth_of_field": return R.string.opt_depth_of_field;
            case "edge_smoothing": return R.string.opt_edge_smoothing;
            case "aniso": return R.string.opt_aniso;
            default: return R.string.opt_sharp_shadows;
        }
    }

    private static int scaleIndex(int percent) {
        for (int i = 0; i < MainActivity.RES_SCALES.length; i++)
            if (MainActivity.scalePercent(MainActivity.RES_SCALES[i]) == percent) return i;
        return 0;
    }

    private static String value(MainActivity a, String option, int v) {
        if (option.startsWith("res_scale")) return a.resolutionLabel(MainActivity.RES_SCALES[scaleIndex(v)], option.equals("res_scale") ? 720 : 480);
        if (option.equals("shadows")) return a.getString(v == 0 ? R.string.opt_off : v == 1 ? R.string.opt_shadows_near : R.string.opt_shadows_all);
        if (option.equals("edge_smoothing") && v != 0) return SafeStart.used("smaa", a.prefs.getBoolean("smaa", false) ? 1 : 0) != 0 ? "SMAA" : a.getString(R.string.opt_edge_smoothing_game);
        return a.getString(v != 0 ? R.string.opt_on : R.string.opt_off);
    }

    private static void use(MainActivity a, String option, int v) {
        switch (option) {
            case "res_scale": a.setResolution(scaleIndex(v)); break;
            case "res_scale_drc": a.setDrcResolution(scaleIndex(v)); break;
            case "shadows": a.setShadows(v); break;
            default: a.setBool(option, v != 0);
        }
    }

    private static String running(MainActivity a, int[] r) { return r[2] == 0 ? a.getString(R.string.best_starting) : a.getString(R.string.best_running, r[1], r[2]); }

    private static void start(MainActivity a, String rate, Runnable changed) {
        String[] options = Native.bestOptions();
        int[] now = new int[options.length];
        for (int i = 0; i < now.length; i++) now[i] = now(a, options[i]);
        GameDialog[] stopping = {null};
        Runnable stop = () -> {
            Native.bestStop();
            stopping[0] = dialog(a).message(R.string.compile_stopping).cancelable(false);
            stopping[0].show();
        };
        GameDialog d = dialog(a).message(R.string.best_starting)
                .button(R.string.work_stop, stop).destructive();
        d.setOnCancelListener(x -> stop.run());
        d.show();
        Handler h = new Handler(Looper.getMainLooper());
        final long until = android.os.SystemClock.uptimeMillis() + STANDS_MS;
        h.postDelayed(new Runnable() {
            private boolean begun;

            @Override
            public void run() {
                if (a.isFinishing() || a.isDestroyed()) {
                    Native.bestStop();
                    return;
                }
                if (!begun && stopping[0] == null) {
                    begun = Native.bestStart(now, !a.onePicture());
                    if (!begun && android.os.SystemClock.uptimeMillis() >= until) {
                        d.dismiss();
                        tell(a, a.getString(R.string.best_failed));
                        return;
                    }
                }
                int[] r = begun ? Native.bestReport() : new int[] {stopping[0] == null ? RUNNING : IDLE, 0, 0};
                if (r[0] == RUNNING) {
                    if (stopping[0] == null) d.setMessage(running(a, r));
                    h.postDelayed(this, EVERY);
                    return;
                }
                if (stopping[0] != null) {
                    stopping[0].dismiss();
                    return;
                }
                d.dismiss();
                show(a, rate, options, now, r, changed);
            }
        }, EVERY);
    }

    private static void tell(MainActivity a, String words) { dialog(a).message(words).button(R.string.opt_ok, null).show(); }

    private static void show(MainActivity a, String rate, String[] options, int[] now, int[] r, Runnable changed) {
        if (r[0] == IDLE) return;
        if (settled(r[0])) noteSettings(a);
        String leftOut = r[3] != 0 ? "\n\n" + a.getString(R.string.best_left_out) : "";
        boolean any = false;
        for (int i = FIRST; i < r.length; i++) any |= r[i] != KEEP;
        if (!any || r[0] != FOUND && r[0] != LIGHTEST && r[0] != STEP) {
            tell(a, r[0] == LIGHTEST ? a.getString(R.string.best_lightest_same, rate) : r[0] == SAME ? a.getString(R.string.best_same, rate) + leftOut : r[0] == PROCESSOR ? a.getString(R.string.best_processor, rate) : r[0] == OTHER ? a.getString(R.string.best_other, rate)
                    : r[0] == EDGE ? a.getString(R.string.best_edge, rate) : r[0] == HEAVIER ? a.getString(R.string.best_heavier, rate)
                    : a.getString(r[0] == LATER ? R.string.best_later : r[0] == MEMORY ? R.string.best_memory : R.string.best_failed));
            return;
        }
        StringBuilder words = new StringBuilder(a.getString(r[0] == FOUND ? R.string.best_found : r[0] == STEP ? R.string.best_step : R.string.best_lightest, rate)).append('\n');
        for (int i = 0; i < options.length; i++)
            if (r[FIRST + i] != KEEP)
                words.append('\n').append(a.getString(R.string.best_line, a.getString(label(a, options[i])), value(a, options[i], r[FIRST + i]), value(a, options[i], now[i])));
        words.append(leftOut);
        Runnable take = () -> {
            for (int i = 0; i < options.length; i++) if (r[FIRST + i] != KEEP) use(a, options[i], r[FIRST + i]);
            if (settled(r[0])) noteSettings(a);
            changed.run();
        };
        GameDialog d = dialog(a).message(words);
        if (r[0] != LIGHTEST) d.button(R.string.best_keep, null).button(R.string.best_use, take).primary().show();
        else d.button(R.string.best_use, take).button(R.string.best_keep, null).primary().show();
    }
}
