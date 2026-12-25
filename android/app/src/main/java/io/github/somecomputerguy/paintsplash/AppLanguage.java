package io.github.somecomputerguy.paintsplash;

final class AppLanguage {
    static final String[] LANGUAGES = {"en", "fr", "de", "it", "es", "ja", "ru", "nl", "pt"};

    private AppLanguage() {}

    static int[] forRelease(String release) {
        if ("CS-EUR".equals(release)) return new int[] {0, 1, 2, 3, 4, 7, 8, 6};
        if ("CS-JPN".equals(release)) return new int[] {5};
        if (release == null || release.isEmpty()) return new int[] {0, 1, 2, 3, 4, 5, 6, 7, 8};
        return new int[] {0, 1, 4};
    }

    private static boolean allowed(String l, int[] langs) {
        for (int i : langs) if (LANGUAGES[i].equals(l)) return true;
        return false;
    }

    static String[] pick(String pref, String release, String device) {
        boolean setUp = release != null && !release.isEmpty();
        int[] langs = forRelease(setUp ? release : "");
        String l = setUp && pref != null && !pref.isEmpty() ? pref : device;
        if (!allowed(l, langs)) l = allowed("en", langs) ? "en" : LANGUAGES[langs[0]];
        return new String[] {l, "en".equals(l) && "CS-EUR".equals(release) ? "GB" : !"en".equals(l) && "CS-USA".equals(release) ? "US" : ""};
    }

    static java.util.Locale locale(android.content.SharedPreferences p) {
        String[] l = pick(p.getString("language", ""), p.getString("game_release", ""), java.util.Locale.getDefault().getLanguage());
        return new java.util.Locale(l[0], l[1]);
    }

    static android.content.Context context(android.content.Context display) {
        android.content.res.Configuration c = new android.content.res.Configuration();
        c.setLocale(locale(display.getSharedPreferences("settings", android.content.Context.MODE_PRIVATE)));
        return display.createConfigurationContext(c);
    }
}
