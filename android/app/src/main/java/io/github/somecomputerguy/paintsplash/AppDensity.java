package io.github.somecomputerguy.paintsplash;

final class AppDensity {
    static final int REFERENCE_DPI = 369, REFERENCE_SIDE = 1080, LARGE_DP = 600;
    static final float TEXT_SCALE = 0.85f;
    static final int[] TEXT_SIZES = {85, 100, 115, 130};
    static final int TEXT_DEFAULT = 1;

    private AppDensity() {}

    static int side(int w, int h, boolean large) {
        int s = Math.min(w, h);
        return large ? Math.min(s, Math.round(Math.max(w, h) * 9 / 16f)) : s;
    }

    static int side(android.content.Context c, int w, int h) { return side(w, h, large(c)); }

    static boolean large(android.content.Context c) {
        android.view.Display d = c.getApplicationContext().getSystemService(android.hardware.display.DisplayManager.class).getDisplay(android.view.Display.DEFAULT_DISPLAY);
        if (d == null) return false;
        android.util.DisplayMetrics m = new android.util.DisplayMetrics();
        d.getRealMetrics(m);
        return Math.min(m.widthPixels, m.heightPixels) * 160f >= LARGE_DP * m.densityDpi;
    }

    static int dpi(int w, int h, boolean large) { return Math.round(REFERENCE_DPI * side(w, h, large) / (float) REFERENCE_SIDE); }

    static int dpi(android.content.Context c) {
        android.graphics.Rect s = c.getSystemService(android.view.WindowManager.class).getMaximumWindowMetrics().getBounds();
        return dpi(s.width(), s.height(), large(c));
    }

    static float textScale(int step) {
        if (step < 0 || step >= TEXT_SIZES.length) step = TEXT_DEFAULT;
        return TEXT_SCALE * TEXT_SIZES[step] / 100f;
    }

    static float textScale(android.content.SharedPreferences p) { return textScale(p.getInt("text_size", TEXT_DEFAULT)); }

    static android.content.Context wrap(android.content.Context base) {
        android.content.res.Configuration c = new android.content.res.Configuration(base.getResources().getConfiguration());
        android.content.SharedPreferences p = base.getSharedPreferences("settings", android.content.Context.MODE_PRIVATE);
        c.setLocale(AppLanguage.locale(p));
        int dpi = dpi(base);
        c.screenWidthDp = c.screenWidthDp * c.densityDpi / dpi;
        c.screenHeightDp = c.screenHeightDp * c.densityDpi / dpi;
        c.smallestScreenWidthDp = c.smallestScreenWidthDp * c.densityDpi / dpi;
        c.densityDpi = dpi;
        c.fontScale = textScale(p);
        return base.createConfigurationContext(c);
    }
}
