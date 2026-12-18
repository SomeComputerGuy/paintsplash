package io.github.somecomputerguy.paintsplash;

import android.content.SharedPreferences;

final class DecompChoice {
    enum Step { ASK, WARN, GO }

    static Step next(SharedPreferences prefs, boolean hasUnits) {
        boolean chosen = prefs.contains("decomp_chosen");
        if (!hasUnits) {
            boolean wanted = chosen && prefs.getBoolean("decomp_chosen", false);
            if (!chosen || wanted) prefs.edit().putBoolean("decomp_chosen", false).commit();
            return wanted ? Step.WARN : Step.GO;
        }
        return chosen ? Step.GO : Step.ASK;
    }
}
