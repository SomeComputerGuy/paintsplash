package io.github.somecomputerguy.paintsplash;

final class AppDensity {
    static final int REFERENCE_DPI = 369, REFERENCE_SIDE = 1080;
    static final float TEXT_SCALE = 0.85f;

    private AppDensity() {}

    static int dpi(int w, int h) { return Math.round(REFERENCE_DPI * Math.min(w, h) / (float) REFERENCE_SIDE); }

    static android.content.Context wrap(android.content.Context base) {
        android.content.res.Configuration c = new android.content.res.Configuration(base.getResources().getConfiguration());
        c.setLocale(AppLanguage.locale(base.getSharedPreferences("settings", android.content.Context.MODE_PRIVATE)));
        android.graphics.Rect s = base.getSystemService(android.view.WindowManager.class).getMaximumWindowMetrics().getBounds();
        int dpi = dpi(s.width(), s.height());
        c.screenWidthDp = c.screenWidthDp * c.densityDpi / dpi;
        c.screenHeightDp = c.screenHeightDp * c.densityDpi / dpi;
        c.smallestScreenWidthDp = c.smallestScreenWidthDp * c.densityDpi / dpi;
        c.densityDpi = dpi;
        c.fontScale = TEXT_SCALE;
        return base.createConfigurationContext(c);
    }
}
