package io.github.somecomputerguy.paintsplash;

import android.content.Context;
import android.hardware.display.DisplayManager;
import android.os.Build;
import android.view.Display;

final class Displays {
    static final int IN_HAND = 0, PAD_THERE = 1, PUT_DOWN = 2;
    static final int EXTERNAL = 2, WIFI = 3;

    private Displays() {}

    static boolean tv(int type, String maker) { return (type == EXTERNAL || type == WIFI) && !"QCM".equals(maker); }

    static boolean tv(Display d) {
        if (d == null || d.getDisplayId() == Display.DEFAULT_DISPLAY) return false;
        String maker = Build.VERSION.SDK_INT >= 31 && d.getDeviceProductInfo() != null ? d.getDeviceProductInfo().getManufacturerPnpId() : null;
        return tv(type(d), maker);
    }

    private static int type(Display d) {
        try {
            return (Integer) Display.class.getMethod("getType").invoke(d);
        } catch (ReflectiveOperationException | RuntimeException e) {
            return 0;
        }
    }

    private static Display first(Context c, int except, boolean tv) {
        Display pick = null;
        for (Display d : c.getSystemService(DisplayManager.class).getDisplays(DisplayManager.DISPLAY_CATEGORY_PRESENTATION))
            if (d.getDisplayId() != except && d.isValid() && tv(d) == tv && !(tv && d.getState() == Display.STATE_OFF) && (pick == null || d.getDisplayId() < pick.getDisplayId())) pick = d;
        return pick;
    }

    static Display tv(Context c, int except) { return first(c, except, true); }

    static Display gamePad(Context c, int except, boolean elsewhere, int role) {
        if (elsewhere || role == PUT_DOWN && tv(c, except) != null) return null;
        Display d = first(c, except, false);
        return d == null && role == PAD_THERE ? tv(c, except) : d;
    }

    static int role(int saved) { return saved == PUT_DOWN || saved == PAD_THERE ? saved : IN_HAND; }

    static boolean gameThere(boolean tvThere, boolean elsewhere, int role, boolean playing, boolean menuOpen) {
        return tvThere && !elsewhere && playing && role != PAD_THERE && !(role == PUT_DOWN && menuOpen);
    }

    static int lines(int displayLines, int scalePercent) { return Math.min(displayLines, Math.max(1440, 720 * scalePercent / 100)); }
}
