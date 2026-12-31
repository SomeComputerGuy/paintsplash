package io.github.somecomputerguy.paintsplash;

import android.content.Context;
import android.view.InputDevice;
import android.view.KeyEvent;
import android.view.MotionEvent;

final class InputMapper {
    int padButtons, keyButtons;

    static final int[] WIIU = {Native.A, Native.B, Native.X, Native.Y, Native.L, Native.R, Native.ZL, Native.ZR,
            Native.MINUS, Native.PLUS, Native.STICK_L, Native.STICK_R, Native.UP, Native.DOWN, Native.LEFT, Native.RIGHT};
    static final int[] DEFAULT_MAP = {KeyEvent.KEYCODE_BUTTON_B, KeyEvent.KEYCODE_BUTTON_A, KeyEvent.KEYCODE_BUTTON_Y,
            KeyEvent.KEYCODE_BUTTON_X, KeyEvent.KEYCODE_BUTTON_L1, KeyEvent.KEYCODE_BUTTON_R1, KeyEvent.KEYCODE_BUTTON_L2,
            KeyEvent.KEYCODE_BUTTON_R2, KeyEvent.KEYCODE_BUTTON_SELECT, KeyEvent.KEYCODE_BUTTON_START,
            KeyEvent.KEYCODE_BUTTON_THUMBL, KeyEvent.KEYCODE_BUTTON_THUMBR, KeyEvent.KEYCODE_DPAD_UP,
            KeyEvent.KEYCODE_DPAD_DOWN, KeyEvent.KEYCODE_DPAD_LEFT, KeyEvent.KEYCODE_DPAD_RIGHT};
    final int[] map = DEFAULT_MAP.clone();
    static final int[] FACE_CODES = {KeyEvent.KEYCODE_BUTTON_A, KeyEvent.KEYCODE_BUTTON_B, KeyEvent.KEYCODE_BUTTON_X,
            KeyEvent.KEYCODE_BUTTON_Y};
    static final int SOUTH = 0, EAST = 1, NORTH = 2, WEST = 3;
    static final int[] ANDROID_PLACES = {SOUTH, EAST, WEST, NORTH}, THOR_PLACES = {EAST, SOUTH, NORTH, WEST};

    /** the place of face button `code` (SOUTH..WEST), -1: not a face button */
    int placeOf(int code) {
        for (int i = 0; i < 4; i++) if (FACE_CODES[i] == code) return (thorLetters ? THOR_PLACES : ANDROID_PLACES)[i];
        return -1;
    }

    private static final class Pad {
        final java.util.Map<Integer, Integer> pressed = new java.util.HashMap<>();  // controller buttons held
        float lx, ly, rx, ry, hatX, hatY;
    }

    private final java.util.Map<Integer, Pad> pads = new java.util.HashMap<>();
    int mapUser = -1;

    private Pad pad(int device) { return pads.computeIfAbsent(device, k -> new Pad()); }

    private int held;
    private int pulse;  // Wii U buttons held for a moment by the activity (a short press of Select)

    void loadMap(String s) {
        preset(thorLetters);
        String[] f = s == null ? new String[0] : s.split(",");
        if (f.length == map.length || f.length == map.length + 1) {
            try {
                for (int i = 0; i < map.length; i++) map[i] = Integer.parseInt(f[i].trim());
                for (int i = 0; i < map.length && f.length > map.length; i++)
                    if (map[i] == 0) { map[i] = Integer.parseInt(f[map.length].trim()); break; }
            } catch (NumberFormatException e) {
                preset(thorLetters);
            }
        }
        mapChanged();  // (buttons held meanwhile: by the new map)
    }

    boolean thorLetters;

    static boolean odinThor(InputDevice d) { return d != null && d.getVendorId() == 0x2020 && d.getProductId() == 0x0111; }

    String mapString() {
        StringBuilder b = new StringBuilder();
        for (int i = 0; i < map.length; i++) b.append(i == 0 ? "" : ",").append(map[i]);
        return b.toString();
    }

    boolean isDefaultMap() {
        InputMapper m = new InputMapper();
        m.preset(thorLetters);
        return java.util.Arrays.equals(map, m.map);
    }

    /** Wii U button i goes to controller button `code`; the button that had it gets i's old one (i had none: a free
     *  one, else none) */
    void assign(int i, int code) {
        int old = map[i] != 0 ? map[i] : freeButton(code);
        for (int j = 0; j < map.length; j++)
            if (j != i && map[j] == code) map[j] = old;
        map[i] = code;
        mapChanged();
    }

    private int freeButton(int except) {
        for (int c : DEFAULT_MAP) {
            if (c == except || c == 0) continue;
            boolean free = true;
            for (int j = 0; j < map.length && free; j++)
                if (map[j] == c) free = false;
            if (free) return c;
        }
        return 0;
    }

    void preset(boolean letters) {
        System.arraycopy(DEFAULT_MAP, 0, map, 0, map.length);
        if (letters) System.arraycopy(FACE_CODES, 0, map, 0, 4);
        mapChanged();
    }

    /** the app's menus and dialogs: the controller button that selects (the Wii U's A: the right face button, or
     *  the A button with the Wii U's A on it, by letters; issue #61), and the one that goes back */
    static int menuSelect(InputDevice d) {
        return of(d).map[0] == KeyEvent.KEYCODE_BUTTON_A ? KeyEvent.KEYCODE_BUTTON_A : KeyEvent.KEYCODE_BUTTON_B;
    }

    static InputMapper of(InputDevice d) {
        MainActivity a = MainActivity.instance;
        if (a == null) return new InputMapper();
        return !isController(d) || d.getId() == a.inputMapper().mapUser ? a.inputMapper() : saved(a.prefs, d);
    }

    private static InputMapper saved(android.content.SharedPreferences p, InputDevice d) {
        InputMapper m = new InputMapper();
        m.thorLetters = odinThor(d);
        m.loadMap(d != null ? p.getString("pad_map@" + d.getDescriptor(), m.thorLetters ? "" : p.getString("pad_map", "")) : p.getString("pad_map", ""));
        return m;
    }

    /** A controller's A / B on a plain Android page (the start page, the screen / GamePad search) as the app's menus
     *  take them: Android clicks with A and goes back with B, the menus go by the controller's map (by position the
     *  right button selects; a Wii U player pressed B to choose and left the app). The select button becomes the
     *  d-pad's centre (clicks the focused view), the back one Back if `back`, else nothing (null); other keys: e */
    static KeyEvent pageKey(android.content.SharedPreferences p, KeyEvent e, boolean back) {
        int code = e.getKeyCode();
        if (code != KeyEvent.KEYCODE_BUTTON_A && code != KeyEvent.KEYCODE_BUTTON_B) return e;
        InputMapper m = saved(p, e.getDevice());
        int select = m.map[0] == KeyEvent.KEYCODE_BUTTON_A ? KeyEvent.KEYCODE_BUTTON_A : KeyEvent.KEYCODE_BUTTON_B;
        boolean selects = code == select || !MainActivity.instance.gameStarted() && unknown(p, e.getDevice());
        if (!selects && !back) return null;
        return new KeyEvent(e.getDownTime(), e.getEventTime(), e.getAction(), selects ? KeyEvent.KEYCODE_DPAD_CENTER : KeyEvent.KEYCODE_BACK,
                e.getRepeatCount(), e.getMetaState(), e.getDeviceId(), e.getScanCode(), e.getFlags(), e.getSource());
    }

    /** a controller nobody has set up yet, whose letters may not be the Wii U's: its player may press either button to select */
    static boolean unknown(android.content.SharedPreferences p, InputDevice d) {
        return isController(d) && !isNintendo(d) && !odinThor(d) && !p.contains("pad_map@" + d.getDescriptor());
    }

    static int menuBack(InputDevice d) { return menuSelect(d) == KeyEvent.KEYCODE_BUTTON_A ? KeyEvent.KEYCODE_BUTTON_B : KeyEvent.KEYCODE_BUTTON_A; }

    /** a PlayStation controller (Sony's vendor id, or its name): its face buttons have symbols, not letters */
    static boolean isSony(InputDevice d) {
        if (d == null) return false;
        String n = d.getName() == null ? "" : d.getName().toLowerCase(java.util.Locale.ROOT);
        return d.getVendorId() == 0x054C || n.contains("dualsense") || n.contains("dualshock") || n.contains("playstation");
    }

    /** a Nintendo controller: Android reads it by position, where its letters are the Wii U's */
    static boolean isNintendo(InputDevice d) { return d != null && d.getVendorId() == 0x057E; }

    private static boolean named(InputDevice d, String part) { return d.getName() != null && d.getName().toLowerCase(java.util.Locale.ROOT).contains(part); }

    static boolean isGameCube(InputDevice d) { return isNintendo(d) && (d.getProductId() == 0x0337 || d.getProductId() == 0x2073) || d != null && named(d, "gamecube"); }

    /** a face button's printed letter: Xbox-style (A bottom), Nintendo's (B bottom); null for other buttons */
    static String faceLetter(int code, boolean nintendo) {
        switch (code) {
            case KeyEvent.KEYCODE_BUTTON_A: return nintendo ? "B" : "A";
            case KeyEvent.KEYCODE_BUTTON_B: return nintendo ? "A" : "B";
            case KeyEvent.KEYCODE_BUTTON_X: return nintendo ? "Y" : "X";
            case KeyEvent.KEYCODE_BUTTON_Y: return nintendo ? "X" : "Y";
            default: return null;
        }
    }

    static String faceShape(int code) {
        switch (code) {
            case KeyEvent.KEYCODE_BUTTON_A: return "✕";
            case KeyEvent.KEYCODE_BUTTON_B: return "○";
            case KeyEvent.KEYCODE_BUTTON_X: return "□";
            case KeyEvent.KEYCODE_BUTTON_Y: return "△";
            default: return null;
        }
    }

    private static String shortMark(int code, boolean sony, boolean nintendo) {
        String face = sony ? faceShape(code) : faceLetter(code, nintendo);
        if (face != null) return face;
        switch (code) {
            case KeyEvent.KEYCODE_BUTTON_L1: return nintendo ? "L" : sony ? "L1" : "LB";
            case KeyEvent.KEYCODE_BUTTON_R1: return nintendo ? "R" : sony ? "R1" : "RB";
            case KeyEvent.KEYCODE_BUTTON_L2: return nintendo ? "ZL" : sony ? "L2" : "LT";
            case KeyEvent.KEYCODE_BUTTON_R2: return nintendo ? "ZR" : sony ? "R2" : "RT";
            case KeyEvent.KEYCODE_BUTTON_SELECT: return nintendo ? "−" : sony ? "Create" : "Select";
            case KeyEvent.KEYCODE_BUTTON_START: return nintendo ? "+" : sony ? "Options" : "Start";
            case KeyEvent.KEYCODE_BUTTON_THUMBL: return "L3";
            case KeyEvent.KEYCODE_BUTTON_THUMBR: return "R3";
            case KeyEvent.KEYCODE_DPAD_UP: return "↑";
            case KeyEvent.KEYCODE_DPAD_DOWN: return "↓";
            case KeyEvent.KEYCODE_DPAD_LEFT: return "←";
            case KeyEvent.KEYCODE_DPAD_RIGHT: return "→";
            default: return "";
        }
    }

    static final int PICTURES = 5;  // the setting: automatic, then the first four of button_art::Style
    static final int WII_U = 0, XBOX = 1, PLAYSTATION = 2, NINTENDO = 3, LETTERS = 5;

    /** whose pictures the game shows for this controller; LETTERS: the names printed on one of another maker */
    static int style(InputDevice d) {
        if (d == null || isGameCube(d)) return WII_U;
        if (isSony(d)) return PLAYSTATION;
        if (isNintendo(d)) return NINTENDO;
        return !odinThor(d) && (d.getVendorId() == 0x045E || named(d, "xbox")) ? XBOX : LETTERS;
    }

    String marks(InputDevice d, boolean easy) { return d == null ? "" : marks(isSony(d), isNintendo(d), easy, map); }

    String marks(int style, boolean easy) {
        return marks(style == PLAYSTATION, style == NINTENDO || style == WII_U, easy && style != WII_U, style == WII_U ? DEFAULT_MAP : map);
    }

    private String marks(boolean sony, boolean nintendo, boolean easy, int[] map) {
        StringBuilder b = new StringBuilder();
        for (int i = 0; i < map.length; i++) {
            int code = map[i == 9 && easy ? 8 : i], place = map != DEFAULT_MAP && thorLetters && (sony || nintendo) ? placeOf(code) : -1;
            for (int k = 0; k < 4 && place >= 0; k++)
                if (ANDROID_PLACES[k] == place) {
                    code = FACE_CODES[k];
                    break;
                }
            b.append(i == 0 ? "" : ",").append(shortMark(code, sony, nintendo));
        }
        return b.toString();
    }

    /** the Wii U buttons the controller button presses */
    int bitFor(int code) {
        if (code == KeyEvent.KEYCODE_BACK) code = KeyEvent.KEYCODE_BUTTON_SELECT;  // some controllers send BACK for View
        if (code == 0) return 0;  // (0 in the map: none)
        int bits = 0;
        for (int i = 0; i < map.length; i++)
            if (map[i] == code) bits |= WIIU[i];
        return bits;
    }

    int held() { return held; }

    int pulsed() { return pulse; }

    String mark(int i) {
        InputDevice d = InputDevice.getDevice(mapUser);
        return map[i] == 0 ? "—" : shortMark(map[i], isSony(d), isNintendo(d));
    }

    void pulse(int bits, boolean on) {
        pulse = on ? (pulse | bits) : (pulse & ~bits);
        recompute();
    }

    private void press(Pad p, int code, boolean down) {
        if (down) p.pressed.putIfAbsent(code, bitFor(code));
        else p.pressed.remove(code);
    }

    private void mapChanged() {
        Pad user = pads.get(mapUser);
        if (user != null) user.pressed.replaceAll((code, bits) -> bitFor(code));
        recompute();
    }

    private void recompute() {
        int b = 0;
        float left = 0, right = 0;
        lx = ly = rx = ry = 0;
        for (Pad p : pads.values()) {
            for (int bits : p.pressed.values()) b |= bits;
            float l = (float) Math.hypot(p.lx, p.ly), r = (float) Math.hypot(p.rx, p.ry);
            if (l > left) {
                left = l;
                lx = p.lx;
                ly = p.ly;
            }
            if (r > right) {
                right = r;
                rx = p.rx;
                ry = p.ry;
            }
        }
        held = b;
        padButtons = b | pulse;
    }

    /** a controller button a user can assign (not Home / Guide, which opens the menu) */
    static boolean assignable(int code) {
        return code != KeyEvent.KEYCODE_BUTTON_MODE && code != KeyEvent.KEYCODE_HOME
                && (KeyEvent.isGamepadButton(code) || code == KeyEvent.KEYCODE_BACK || code == KeyEvent.KEYCODE_DPAD_UP
                        || code == KeyEvent.KEYCODE_DPAD_DOWN || code == KeyEvent.KEYCODE_DPAD_LEFT || code == KeyEvent.KEYCODE_DPAD_RIGHT);
    }

    /** the controller buttons an analog event holds down right now: triggers as L2 / R2, a hat as the D-pad */
    static java.util.List<Integer> analogButtons(MotionEvent e) {
        java.util.List<Integer> l = new java.util.ArrayList<>();
        if (Math.max(e.getAxisValue(MotionEvent.AXIS_LTRIGGER), e.getAxisValue(MotionEvent.AXIS_BRAKE)) > 0.5f) l.add(KeyEvent.KEYCODE_BUTTON_L2);
        if (Math.max(e.getAxisValue(MotionEvent.AXIS_RTRIGGER), e.getAxisValue(MotionEvent.AXIS_GAS)) > 0.5f) l.add(KeyEvent.KEYCODE_BUTTON_R2);
        float hx = e.getAxisValue(MotionEvent.AXIS_HAT_X), hy = e.getAxisValue(MotionEvent.AXIS_HAT_Y);
        if (hx < -0.5f) l.add(KeyEvent.KEYCODE_DPAD_LEFT);
        if (hx > 0.5f) l.add(KeyEvent.KEYCODE_DPAD_RIGHT);
        if (hy < -0.5f) l.add(KeyEvent.KEYCODE_DPAD_UP);
        if (hy > 0.5f) l.add(KeyEvent.KEYCODE_DPAD_DOWN);
        return l;
    }

    /** a controller button's name, by position for the face buttons (their letters differ by brand) */
    static String buttonName(Context c, int code) {
        switch (code) {
            case 0: return "—";
            case KeyEvent.KEYCODE_BUTTON_A: return c.getString(R.string.btn_bottom, shortName(c, code));
            case KeyEvent.KEYCODE_BUTTON_B: return c.getString(R.string.btn_right, shortName(c, code));
            case KeyEvent.KEYCODE_BUTTON_X: return c.getString(R.string.btn_left, shortName(c, code));
            case KeyEvent.KEYCODE_BUTTON_Y: return c.getString(R.string.btn_top, shortName(c, code));
            case KeyEvent.KEYCODE_BUTTON_L1: return "L1 / LB";
            case KeyEvent.KEYCODE_BUTTON_R1: return "R1 / RB";
            case KeyEvent.KEYCODE_BUTTON_L2: return "L2 / LT";
            case KeyEvent.KEYCODE_BUTTON_R2: return "R2 / RT";
            case KeyEvent.KEYCODE_BUTTON_SELECT: case KeyEvent.KEYCODE_BACK: return "Select / View / Share";
            case KeyEvent.KEYCODE_BUTTON_START: return "Start / Menu / Options";
            case KeyEvent.KEYCODE_BUTTON_THUMBL: return c.getResources().getStringArray(R.array.wiiu_buttons)[10];
            case KeyEvent.KEYCODE_BUTTON_THUMBR: return c.getResources().getStringArray(R.array.wiiu_buttons)[11];
            case KeyEvent.KEYCODE_DPAD_UP: return c.getResources().getStringArray(R.array.wiiu_buttons)[12];
            case KeyEvent.KEYCODE_DPAD_DOWN: return c.getResources().getStringArray(R.array.wiiu_buttons)[13];
            case KeyEvent.KEYCODE_DPAD_LEFT: return c.getResources().getStringArray(R.array.wiiu_buttons)[14];
            case KeyEvent.KEYCODE_DPAD_RIGHT: return c.getResources().getStringArray(R.array.wiiu_buttons)[15];
            default: return KeyEvent.keyCodeToString(code).replace("KEYCODE_", "").replace('_', ' ');
        }
    }
    static String shortName(Context c, int code) {
        switch (code) {
            case KeyEvent.KEYCODE_BUTTON_A: return "A / " + c.getString(R.string.btn_cross);
            case KeyEvent.KEYCODE_BUTTON_B: return "B / " + c.getString(R.string.btn_circle);
            case KeyEvent.KEYCODE_BUTTON_X: return "X / " + c.getString(R.string.btn_square);
            case KeyEvent.KEYCODE_BUTTON_Y: return "Y / " + c.getString(R.string.btn_triangle);
            case KeyEvent.KEYCODE_BUTTON_SELECT: case KeyEvent.KEYCODE_BACK: return "Select";
            case KeyEvent.KEYCODE_BUTTON_START: return "Start";
            case KeyEvent.KEYCODE_BUTTON_THUMBL: return "L3";
            case KeyEvent.KEYCODE_BUTTON_THUMBR: return "R3";
            default: return buttonName(c, code);
        }
    }
    float lx, ly, rx, ry;          // controller sticks
    private boolean kW, kA, kS, kD, kUp, kDown, kLeft, kRight;
    long lastControllerInput;      // uptime ms, to hide the on-screen controls while a controller is used
    boolean motionActive;          // the last onMotion moved a stick past its dead zone, a trigger or the hat

    static boolean isController(InputDevice d) {
        if (d == null) return false;
        int s = d.getSources();
        return (s & InputDevice.SOURCE_GAMEPAD) == InputDevice.SOURCE_GAMEPAD
                || (s & InputDevice.SOURCE_JOYSTICK) == InputDevice.SOURCE_JOYSTICK;
    }

    private static int keyboardBit(int code) {
        switch (code) {
            case KeyEvent.KEYCODE_K: case KeyEvent.KEYCODE_SPACE: return Native.A;
            case KeyEvent.KEYCODE_J: return Native.B;
            case KeyEvent.KEYCODE_L: return Native.X;
            case KeyEvent.KEYCODE_I: return Native.Y;
            case KeyEvent.KEYCODE_Q: return Native.L;
            case KeyEvent.KEYCODE_E: return Native.R;
            case KeyEvent.KEYCODE_SHIFT_LEFT: return Native.ZL;
            case KeyEvent.KEYCODE_C: return Native.ZR;
            case KeyEvent.KEYCODE_ENTER: return Native.PLUS;
            case KeyEvent.KEYCODE_TAB: return Native.MINUS;
            case KeyEvent.KEYCODE_H: return Native.HOME;
            case KeyEvent.KEYCODE_1: return Native.UP;
            case KeyEvent.KEYCODE_2: return Native.DOWN;
            case KeyEvent.KEYCODE_3: return Native.LEFT;
            case KeyEvent.KEYCODE_4: return Native.RIGHT;
            case KeyEvent.KEYCODE_X: return Native.STICK_L;
            case KeyEvent.KEYCODE_V: return Native.STICK_R;
            default: return 0;
        }
    }

    /** True if the event was used. */
    boolean onKey(KeyEvent e) {
        boolean down = e.getAction() == KeyEvent.ACTION_DOWN;
        if (e.getAction() != KeyEvent.ACTION_DOWN && e.getAction() != KeyEvent.ACTION_UP) return false;
        int code = e.getKeyCode();
        InputDevice dev = e.getDevice();
        if (isController(dev) || KeyEvent.isGamepadButton(code)) {
            if (code == KeyEvent.KEYCODE_BACK) code = KeyEvent.KEYCODE_BUTTON_SELECT;
            Pad p = pad(e.getDeviceId());
            if (down && e.getRepeatCount() > 0 && !p.pressed.containsKey(code)) return true;
            if (bitFor(code) == 0 && !p.pressed.containsKey(code)) return false;
            press(p, code, down);
            recompute();
            lastControllerInput = e.getEventTime();
            return true;
        }
        switch (code) {
            case KeyEvent.KEYCODE_W: kW = down; return true;
            case KeyEvent.KEYCODE_A: kA = down; return true;
            case KeyEvent.KEYCODE_S: kS = down; return true;
            case KeyEvent.KEYCODE_D: kD = down; return true;
            case KeyEvent.KEYCODE_DPAD_UP: kUp = down; return true;
            case KeyEvent.KEYCODE_DPAD_DOWN: kDown = down; return true;
            case KeyEvent.KEYCODE_DPAD_LEFT: kLeft = down; return true;
            case KeyEvent.KEYCODE_DPAD_RIGHT: kRight = down; return true;
            default: break;
        }
        int bit = keyboardBit(code);
        if (bit == 0) return false;
        keyButtons = down ? (keyButtons | bit) : (keyButtons & ~bit);
        return true;
    }

    private static float axis(MotionEvent e, InputDevice dev, int axis) {
        InputDevice.MotionRange r = dev.getMotionRange(axis, e.getSource());
        if (r == null) return 0;
        float v = e.getAxisValue(axis);
        float flat = Math.max(r.getFlat(), 0.12f);
        if (Math.abs(v) < flat) return 0;
        return Math.max(-1f, Math.min(1f, (v - Math.signum(v) * flat) / (1f - flat)));
    }

    private static float radialScale(float x, float y) {
        float len = (float) Math.hypot(x, y);
        if (len <= 0.15f) return 0f;
        return Math.min(1f, (len - 0.15f) / 0.85f) / len;
    }

    /** Sticks, triggers and hat switches of a controller; true if taken (motionActive: really used; sticks
     * resting on a table jitter around their centre and send events too) */
    boolean onMotion(MotionEvent e) {
        InputDevice dev = e.getDevice();
        if (!isController(dev) || e.getAction() != MotionEvent.ACTION_MOVE) return false;
        Pad p = pad(e.getDeviceId());
        float lx = e.getAxisValue(MotionEvent.AXIS_X);
        float ly = -e.getAxisValue(MotionEvent.AXIS_Y);
        // right stick: Z/RZ on most controllers, RX/RY on some
        boolean zrz = dev.getMotionRange(MotionEvent.AXIS_Z) != null && dev.getMotionRange(MotionEvent.AXIS_RZ) != null;
        float rx = zrz ? e.getAxisValue(MotionEvent.AXIS_Z) : e.getAxisValue(MotionEvent.AXIS_RX);
        float ry = -(zrz ? e.getAxisValue(MotionEvent.AXIS_RZ) : e.getAxisValue(MotionEvent.AXIS_RY));
        float sl = radialScale(lx, ly);
        lx *= sl;
        ly *= sl;
        float sr = radialScale(rx, ry);
        rx *= sr;
        ry *= sr;
        p.lx = lx;
        p.ly = ly;
        p.rx = rx;
        p.ry = ry;
        // analog triggers (controllers without L2/R2 key events) as L2 / R2
        float lt = Math.max(axis(e, dev, MotionEvent.AXIS_LTRIGGER), axis(e, dev, MotionEvent.AXIS_BRAKE));
        float rt = Math.max(axis(e, dev, MotionEvent.AXIS_RTRIGGER), axis(e, dev, MotionEvent.AXIS_GAS));
        if (dev.getMotionRange(MotionEvent.AXIS_LTRIGGER) != null || dev.getMotionRange(MotionEvent.AXIS_BRAKE) != null)
            press(p, KeyEvent.KEYCODE_BUTTON_L2, lt > 0.5f);
        if (dev.getMotionRange(MotionEvent.AXIS_RTRIGGER) != null || dev.getMotionRange(MotionEvent.AXIS_GAS) != null)
            press(p, KeyEvent.KEYCODE_BUTTON_R2, rt > 0.5f);
        // D-pad reported as a hat, as the D-pad's buttons
        float hx = e.getAxisValue(MotionEvent.AXIS_HAT_X), hy = e.getAxisValue(MotionEvent.AXIS_HAT_Y);
        motionActive = lx != 0 || ly != 0 || rx != 0 || ry != 0 || lt > 0.5f || rt > 0.5f || hx != p.hatX || hy != p.hatY;
        if (hx != p.hatX || hy != p.hatY) {
            p.hatX = hx;
            p.hatY = hy;
            press(p, KeyEvent.KEYCODE_DPAD_LEFT, hx < -0.5f);
            press(p, KeyEvent.KEYCODE_DPAD_RIGHT, hx > 0.5f);
            press(p, KeyEvent.KEYCODE_DPAD_UP, hy < -0.5f);
            press(p, KeyEvent.KEYCODE_DPAD_DOWN, hy > 0.5f);
        }
        recompute();
        if (motionActive) lastControllerInput = e.getEventTime();
        return true;
    }

    float keyLX() { return (kD ? 1f : 0f) - (kA ? 1f : 0f); }
    float keyLY() { return (kW ? 1f : 0f) - (kS ? 1f : 0f); }
    float keyRX() { return (kRight ? 1f : 0f) - (kLeft ? 1f : 0f); }
    float keyRY() { return (kUp ? 1f : 0f) - (kDown ? 1f : 0f); }

    boolean deviceGone(int id) {
        if (pads.remove(id) == null) return false;
        recompute();
        return true;
    }

    /** Drop everything held (the activity lost focus). */
    void reset() {
        padButtons = keyButtons = pulse = held = 0;
        pads.clear();
        lx = ly = rx = ry = 0;
        kW = kA = kS = kD = kUp = kDown = kLeft = kRight = false;
    }
}
