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
    // after the Wii U's buttons: both sticks up, down, left, right, then what the app does itself
    static final int LEFT_UP = 16, RIGHT_UP = LEFT_UP + 4, SAVE_STATE = RIGHT_UP + 4, LOAD_STATE = SAVE_STATE + 1, MUTE = SAVE_STATE + 2, FAST = SAVE_STATE + 3,
            PERF = SAVE_STATE + 4, SLOTS = SAVE_STATE + 5;
    private static final int SHOULDER_L = 4, SHOULDER_R = 5;
    static final int SETTINGS = 9;  // the Wii U's +: its button also opens the settings, so it always has one
    static final int[] BITS = java.util.Arrays.copyOf(WIIU, SLOTS);  // those of the sticks and the app's stay here
    static final int WAYS, ACTIONS;
    static {
        int ways = 0;
        for (int i = LEFT_UP; i < SAVE_STATE; i++) ways |= BITS[i] = 1 << 22 + i - LEFT_UP;
        BITS[SAVE_STATE] = 1 << 30;
        BITS[LOAD_STATE] = 1 << 31;
        BITS[MUTE] = 1 << 16;
        BITS[FAST] = Native.FAST;
        BITS[PERF] = 1 << 19;
        WAYS = ways;
        ACTIONS = BITS[SAVE_STATE] | BITS[LOAD_STATE] | BITS[MUTE] | BITS[PERF];
    }
    final int[] map = java.util.Arrays.copyOf(DEFAULT_MAP, SLOTS);
    // what a Wii U button gets back when the shortcut or stick direction that has it lets go; stored as minus the code in its place
    private final int[] lent = new int[SLOTS];

    private static void giveBack(int[] map, int[] lent, int i) {
        int code = map[i];
        map[i] = 0;
        for (int j = 0; code != 0 && j < SLOTS; j++)
            if (lent[j] == code) {
                lent[j] = 0;
                map[j] = code;
                return;
            }
    }

    private static int owner(int[] map, int code) {
        for (int i = 0; i < SLOTS && code != 0; i++) if (map[i] == code) return i;
        return -1;
    }

    /** as controls.cpp, Map::assign(): Wii U buttons swap; what usual has none for borrows one and gives it back when it is
     *  chosen again, gets another or is asked for it by somebody else */
    private static void assign(int[] map, int[] lent, int[] usual, int i, int code) {
        int had = owner(map, code);
        if (i >= usual.length) giveBack(map, lent, i);
        if (had >= usual.length) giveBack(map, lent, had);
        if (had == i) return;
        int owner = owner(map, code);
        if (owner >= 0) {
            map[owner] = map[i];
            lent[owner] = i >= usual.length ? code : lent[i];
        }
        map[i] = code;
        lent[i] = 0;
    }

    private static int loses(int[] map, int[] lent, int[] usual, int i, int code) {
        int[] after = map.clone();
        assign(after, lent.clone(), usual, i, code);
        for (int j = 0; j < SLOTS; j++) if (j != i && map[j] != 0 && after[j] == 0) return j;
        return -1;
    }

    /** the slot that assign() would leave without a button; -1: none */
    int loses(int i, int code) { return loses(map, lent, DEFAULT_MAP, i, code); }

    /** the button that slot i waits for while another has it, as {button, the slot that has it}, once `code` is given to `to`; null: none */
    int[] waits(int i, int to, int code) { return waits(map, lent, DEFAULT_MAP, i, to, code); }

    int[] waitsKey(int i, int to, int code) { return waits(keys, keysLent, DEFAULT_KEYS, i, to, code); }

    private static int[] waits(int[] map, int[] lent, int[] usual, int i, int to, int code) {
        int[] after = map.clone(), then = lent.clone();
        assign(after, then, usual, to, code);
        return then[i] == 0 ? null : new int[] {then[i], owner(after, then[i])};
    }

    int losesKey(int i, int code) {
        int loser = loses(keys, keysLent, DEFAULT_KEYS, i, code);
        return loser < 0 && i != 0 && code == KeyEvent.KEYCODE_SPACE && spaceToo() ? 0 : loser;
    }

    private static String stored(int[] map, int[] lent) {
        StringBuilder b = new StringBuilder();
        for (int i = 0; i < SLOTS; i++) b.append(i == 0 ? "" : ",").append(lent[i] != 0 ? -lent[i] : map[i]);
        return b.toString();
    }

    private static void split(int[] map, int[] lent) {
        for (int i = 0; i < SLOTS; i++) {
            lent[i] = Math.max(0, -map[i]);
            map[i] = Math.max(0, map[i]);
        }
    }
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
        boolean leftTrigger, rightTrigger;
    }

    private final java.util.Map<Integer, Pad> pads = new java.util.HashMap<>();
    int mapUser = -1;

    private Pad pad(int device) { return pads.computeIfAbsent(device, k -> new Pad()); }

    private int held;
    int actions;  // the app's own that are held, as BITS
    private int pulse;  // Wii U buttons held for a moment by the activity (a short press of Select)

    void loadMap(String s) {
        preset(thorLetters);
        String[] f = s == null ? new String[0] : s.split(",");
        int n = f.length == map.length ? map.length : WIIU.length;  // 16 or 17: stored before the others could be chosen
        if (f.length == n || f.length == WIIU.length + 1) {
            try {
                for (int i = 0; i < n; i++) map[i] = Integer.parseInt(f[i].trim());
                for (int i = 0; i < n && f.length > n; i++)
                    if (map[i] == 0) { map[i] = Integer.parseInt(f[n].trim()); break; }
            } catch (NumberFormatException e) {
                preset(thorLetters);
            }
        }
        split(map, lent);
        mapChanged();  // (buttons held meanwhile: by the new map)
    }

    boolean thorLetters, gameCube;
    private static final int[] GAMECUBE_LETTERS = {KeyEvent.KEYCODE_BUTTON_A, KeyEvent.KEYCODE_BUTTON_X, KeyEvent.KEYCODE_BUTTON_B, KeyEvent.KEYCODE_BUTTON_Y};

    static boolean odinThor(InputDevice d) { return d != null && d.getVendorId() == 0x2020 && d.getProductId() == 0x0111; }

    String mapString() { return stored(map, lent); }

    boolean isDefaultMap() {
        InputMapper m = new InputMapper();
        m.preset(thorLetters);
        return java.util.Arrays.equals(map, m.map);
    }

    void assign(int i, int code) {
        assign(map, lent, DEFAULT_MAP, i, code);
        mapChanged();
    }

    /** the face buttons by letters or by place, the others as usual; shortcuts and stick directions stay */
    void setFace(boolean letters) {
        int[] before = map.clone();
        preset(letters);
        for (int i = DEFAULT_MAP.length; i < SLOTS; i++)
            if (before[i] != 0 && owner(map, before[i]) != SETTINGS) assign(map, lent, DEFAULT_MAP, i, before[i]);
        mapChanged();
    }

    void preset(boolean letters) {
        java.util.Arrays.fill(lent, 0);
        System.arraycopy(DEFAULT_MAP, 0, map, 0, DEFAULT_MAP.length);
        java.util.Arrays.fill(map, DEFAULT_MAP.length, map.length, 0);
        if (letters) System.arraycopy(gameCube ? GAMECUBE_LETTERS : FACE_CODES, 0, map, 0, 4);
        mapChanged();
    }

    /** the app's menus and dialogs: the controller button that selects (the Wii U's A: the right face button, or
     *  the A button with the Wii U's A on it, by letters; issue #61), and the one that goes back */
    static int menuSelect(InputDevice d) { return of(d).selecting(); }

    static int menuBack(InputDevice d) { return of(d).goingBack(); }

    int selecting() { return map[0] == KeyEvent.KEYCODE_BUTTON_A ? KeyEvent.KEYCODE_BUTTON_A : KeyEvent.KEYCODE_BUTTON_B; }

    /** the face button with the Wii U's B; none has it, or it selects: the other one of A and B */
    int goingBack() {
        int select = selecting();
        for (int code : FACE_CODES) if (code == map[1] && code != select) return code;
        return select == KeyEvent.KEYCODE_BUTTON_A ? KeyEvent.KEYCODE_BUTTON_B : KeyEvent.KEYCODE_BUTTON_A;
    }

    static InputMapper of(InputDevice d) {
        MainActivity a = MainActivity.instance;
        if (a == null) return new InputMapper();
        return !isController(d) || d.getId() == a.inputMapper().mapUser ? a.inputMapper() : saved(a.prefs, d);
    }

    private static InputMapper saved(android.content.SharedPreferences p, InputDevice d) {
        InputMapper m = new InputMapper();
        m.thorLetters = odinThor(d);
        m.gameCube = isGameCube(d);
        m.loadMap(d != null ? p.getString("pad_map@" + d.getDescriptor(), m.thorLetters ? "" : p.getString("pad_map", "")) : p.getString("pad_map", ""));
        return m;
    }

    /** A controller's A / B on a plain Android page (the start page, the screen / GamePad search) as the app's menus
     *  take them: Android clicks with A and goes back with B, the menus go by the controller's map (by position the
     *  right button selects; a Wii U player pressed B to choose and left the app). The select button becomes the
     *  d-pad's centre (clicks the focused view), the back one Back if `back`, else nothing (null); other keys: e */
    static KeyEvent pageKey(android.content.SharedPreferences p, KeyEvent e, boolean back) {
        int code = e.getKeyCode();
        if (!KeyEvent.isGamepadButton(code)) return e;
        InputMapper m = saved(p, e.getDevice());
        boolean ab = code == KeyEvent.KEYCODE_BUTTON_A || code == KeyEvent.KEYCODE_BUTTON_B, goes = code == m.goingBack();
        if (!ab && !goes) return e;
        boolean selects = code == m.selecting() || ab && !MainActivity.instance.gameStarted() && unknown(p, e.getDevice());
        if (!selects && !(back && goes)) return null;
        return new KeyEvent(e.getDownTime(), e.getEventTime(), e.getAction(), selects ? KeyEvent.KEYCODE_DPAD_CENTER : KeyEvent.KEYCODE_BACK,
                e.getRepeatCount(), e.getMetaState(), e.getDeviceId(), e.getScanCode(), e.getFlags(), e.getSource());
    }

    /** 1: the player has R on this button or key, -1: L; 0: neither, or the app's pages use it themselves */
    static int shoulder(android.content.SharedPreferences p, InputDevice d, int code) {
        switch (code) {
            case KeyEvent.KEYCODE_DPAD_UP: case KeyEvent.KEYCODE_DPAD_DOWN: case KeyEvent.KEYCODE_DPAD_LEFT: case KeyEvent.KEYCODE_DPAD_RIGHT:
            case KeyEvent.KEYCODE_DPAD_CENTER: case KeyEvent.KEYCODE_ENTER: case KeyEvent.KEYCODE_NUMPAD_ENTER: case KeyEvent.KEYCODE_SPACE:
            case KeyEvent.KEYCODE_TAB: case KeyEvent.KEYCODE_ESCAPE: case KeyEvent.KEYCODE_BACK: case KeyEvent.KEYCODE_UNKNOWN: case KeyEvent.KEYCODE_BUTTON_A: case KeyEvent.KEYCODE_BUTTON_B:
                return 0;
            default: break;
        }
        boolean pad = isController(d) || KeyEvent.isGamepadButton(code);
        InputMapper m = pad ? saved(p, d) : new InputMapper();
        if (!pad) m.loadKeys(p.getString("key_map", ""));
        else if (code == m.goingBack()) return 0;
        int[] map = pad ? m.map : m.keys;
        return code == map[SHOULDER_R] ? 1 : code == map[SHOULDER_L] ? -1 : 0;
    }

    /** the key that shoulder() takes for R (or L); null: none */
    static String shoulderKey(Context c, android.content.SharedPreferences p, boolean right) {
        InputMapper m = new InputMapper();
        m.loadKeys(p.getString("key_map", ""));
        int code = m.keys[right ? SHOULDER_R : SHOULDER_L];
        return code >= MOUSE || shoulder(p, null, code) == 0 ? null : keyName(c, code);
    }

    static boolean keyboard(InputDevice d) {
        return d != null && !d.isVirtual() && !isController(d) && d.supportsSource(InputDevice.SOURCE_KEYBOARD) && d.getKeyboardType() == InputDevice.KEYBOARD_TYPE_ALPHABETIC;
    }

    /** a controller nobody has set up yet, whose letters may not be the Wii U's: its player may press either button to select */
    static boolean unknown(android.content.SharedPreferences p, InputDevice d) {
        return isController(d) && !isNintendo(d) && !odinThor(d) && !p.contains("pad_map@" + d.getDescriptor());
    }

    /** a PlayStation controller (Sony's vendor id, or its name): its face buttons have symbols, not letters */
    static boolean isSony(InputDevice d) {
        if (d == null) return false;
        String n = d.getName() == null ? "" : d.getName().toLowerCase(java.util.Locale.ROOT);
        return d.getVendorId() == 0x054C || n.contains("dualsense") || n.contains("dualshock") || n.contains("playstation");
    }

    /** a Nintendo controller: Android reads it by position, where its letters are the Wii U's; not a GameCube one */
    static boolean isNintendo(InputDevice d) { return d != null && d.getVendorId() == 0x057E && !isGameCube(d); }

    private static boolean named(InputDevice d, String part) { return d.getName() != null && d.getName().toLowerCase(java.util.Locale.ROOT).contains(part); }

    static boolean isGameCube(InputDevice d) { return d != null && (d.getVendorId() == 0x057E && (d.getProductId() == 0x0337 || d.getProductId() == 0x2073) || named(d, "gamecube")); }

    static final int OTHER = 0, SONY = 1, NINTENDO_PAD = 2, GAMECUBE = 3, NUMBERED = 4, XBOX_PAD = 5, XBOX_360 = 6, PS4 = 7, PS3 = 8;

    static int maker(InputDevice d) {
        if (isSony(d)) return sonyModel(d);
        if (isGameCube(d)) return GAMECUBE;
        if (isNintendo(d)) return NINTENDO_PAD;
        if (d == null) return OTHER;
        if (odinThor(d) || d.getVendorId() == 0x28DE) return NUMBERED;  // L1, R1, L2, R2; Valve
        if (d.getVendorId() != 0x045E) return named(d, "xbox 360") ? XBOX_360 : named(d, "xbox") ? XBOX_PAD : OTHER;
        switch (d.getProductId()) {  // as SDL tells them apart
            case 0x028E: case 0x028F: case 0x0291: case 0x02A0: case 0x02A1: case 0x02A2: case 0x02A9: case 0x0719: return XBOX_360;
            default: return XBOX_PAD;
        }
    }

    private static int sonyModel(InputDevice d) {
        int product = d.getVendorId() == 0x054C ? d.getProductId() : 0;
        if (product == 0x0268 || named(d, "dualshock 3") || named(d, "playstation 3") || named(d, "playstation(r)3")) return PS3;
        return product == 0x05C4 || product == 0x05C5 || product == 0x09CC || product == 0x0BA0 || named(d, "dualshock") || named(d, "playstation 4") ? PS4 : SONY;
    }

    private static final int[] MARKED = {KeyEvent.KEYCODE_BUTTON_A, KeyEvent.KEYCODE_BUTTON_B, KeyEvent.KEYCODE_BUTTON_X, KeyEvent.KEYCODE_BUTTON_Y,
            KeyEvent.KEYCODE_BUTTON_L1, KeyEvent.KEYCODE_BUTTON_R1, KeyEvent.KEYCODE_BUTTON_L2, KeyEvent.KEYCODE_BUTTON_R2, KeyEvent.KEYCODE_BUTTON_SELECT,
            KeyEvent.KEYCODE_BUTTON_START, KeyEvent.KEYCODE_BUTTON_THUMBL, KeyEvent.KEYCODE_BUTTON_THUMBR, KeyEvent.KEYCODE_DPAD_UP, KeyEvent.KEYCODE_DPAD_DOWN,
            KeyEvent.KEYCODE_DPAD_LEFT, KeyEvent.KEYCODE_DPAD_RIGHT, KeyEvent.KEYCODE_BUTTON_C, KeyEvent.KEYCODE_BUTTON_Z};
    private static final String[][] MARKS = {
            {"A", "B", "X", "Y", "LB", "RB", "LT", "RT", "Select", "Start", "L3", "R3", "↑", "↓", "←", "→", "C", "Z"},
            {"✕", "○", "□", "△", "L1", "R1", "L2", "R2", "Create", "Options", "L3", "R3", "↑", "↓", "←", "→", "C", "Z"},
            {"B", "A", "Y", "X", "L", "R", "ZL", "ZR", "−", "+", "L3", "R3", "↑", "↓", "←", "→", "C", "Z"},
            {"A", "X", "B", "Y", "ZL", "Z", "L", "R", "", "Start", "", "", "↑", "↓", "←", "→", "C", "Z"},
            {"A", "B", "X", "Y", "L1", "R1", "L2", "R2", "Select", "Start", "L3", "R3", "↑", "↓", "←", "→", "C", "Z"}};
    // the small buttons of XBOX_PAD to PS3; the others have OTHER's or SONY's names
    private static final String[][] SMALL = {{"View", "Menu"}, {"Back", "Start"}, {"Share", "Options"}, {"Select", "Start"}};

    /** the usual name of the maker's button (nothing tells what is printed on it); "": none */
    static String shortMark(int code, int maker) {
        if (code >= KeyEvent.KEYCODE_BUTTON_1 && code <= KeyEvent.KEYCODE_BUTTON_16) return String.valueOf(code - KeyEvent.KEYCODE_BUTTON_1 + 1);
        if (maker >= XBOX_PAD) {
            if (code == KeyEvent.KEYCODE_BUTTON_SELECT) return SMALL[maker - XBOX_PAD][0];
            if (code == KeyEvent.KEYCODE_BUTTON_START) return SMALL[maker - XBOX_PAD][1];
            maker = maker >= PS4 ? SONY : OTHER;
        }
        for (int i = 0; i < MARKED.length; i++) if (MARKED[i] == code) return MARKS[maker][i];
        return "";
    }

    static final int PICTURES = 5;  // the setting: automatic, then the first four of button_art::Style
    static final int WII_U = 0, XBOX = 1, PLAYSTATION = 2, NINTENDO = 3, KEYBOARD = 4, LETTERS = 5;

    /** whose pictures the game shows for this controller; LETTERS: the usual names of another maker's buttons */
    static int style(InputDevice d) {
        if (d == null) return WII_U;
        switch (maker(d)) {
            case SONY: case PS4: case PS3: return PLAYSTATION;
            case NINTENDO_PAD: return NINTENDO;
            case XBOX_PAD: case XBOX_360: return XBOX;
            default: return LETTERS;
        }
    }

    /** the names of what presses the Wii U's buttons, in WIIU's order */
    String[] marks(InputDevice d, boolean easy) { return marks(maker(d), easy, map); }

    String[] marks(int style, boolean easy) {
        return style == WII_U ? marks(NINTENDO_PAD, false, DEFAULT_MAP) : marks(style == PLAYSTATION ? SONY : style == NINTENDO ? NINTENDO_PAD : style == XBOX ? XBOX_PAD : OTHER, easy, map);
    }

    private String[] marks(int maker, boolean easy, int[] map) {
        String[] names = new String[WIIU.length];
        for (int i = 0; i < names.length; i++) {
            int code = map[i == 9 && easy ? 8 : i], place = map != DEFAULT_MAP && thorLetters && (maker == SONY || maker == NINTENDO_PAD) ? placeOf(code) : -1;
            for (int k = 0; k < 4 && place >= 0; k++)
                if (ANDROID_PLACES[k] == place) {
                    code = FACE_CODES[k];
                    break;
                }
            names[i] = shortMark(code, maker);
        }
        return names;
    }

    private static final int[] DEFAULT_KEYS = {KeyEvent.KEYCODE_K, KeyEvent.KEYCODE_J, KeyEvent.KEYCODE_L, KeyEvent.KEYCODE_I, KeyEvent.KEYCODE_Q, KeyEvent.KEYCODE_E,
            KeyEvent.KEYCODE_SHIFT_LEFT, KeyEvent.KEYCODE_C, KeyEvent.KEYCODE_TAB, KeyEvent.KEYCODE_ENTER, KeyEvent.KEYCODE_X, KeyEvent.KEYCODE_V,
            KeyEvent.KEYCODE_1, KeyEvent.KEYCODE_2, KeyEvent.KEYCODE_3, KeyEvent.KEYCODE_4,
            KeyEvent.KEYCODE_W, KeyEvent.KEYCODE_S, KeyEvent.KEYCODE_A, KeyEvent.KEYCODE_D,
            KeyEvent.KEYCODE_DPAD_UP, KeyEvent.KEYCODE_DPAD_DOWN, KeyEvent.KEYCODE_DPAD_LEFT, KeyEvent.KEYCODE_DPAD_RIGHT};
    static final int MOUSE = 1000, MOUSE_LEFT = MOUSE + 1, MOUSE_MIDDLE = MOUSE + 2, MOUSE_RIGHT = MOUSE + 3, MOUSE_BACK = MOUSE + 4, MOUSE_FORWARD = MOUSE + 5, WHEEL_UP = 1100, WHEEL_DOWN = 1101;
    final int[] keys = java.util.Arrays.copyOf(DEFAULT_KEYS, SLOTS);
    private final int[] keysLent = new int[SLOTS];
    private final java.util.Set<Integer> keysDown = new java.util.HashSet<>();
    int keyActions;
    private int keyWays;

    void loadKeys(String s) {
        System.arraycopy(java.util.Arrays.copyOf(DEFAULT_KEYS, SLOTS), 0, keys, 0, SLOTS);
        java.util.Arrays.fill(keysLent, 0);
        String[] f = s == null ? new String[0] : s.split(",");
        if (f.length != SLOTS) return;
        try {
            int[] n = new int[SLOTS];
            for (int i = 0; i < SLOTS; i++) n[i] = Integer.parseInt(f[i].trim());
            System.arraycopy(n, 0, keys, 0, SLOTS);
            split(keys, keysLent);
        } catch (NumberFormatException e) {
            // the usual ones
        }
    }

    String keysString() { return stored(keys, keysLent); }

    boolean usualKeys() { return java.util.Arrays.equals(keys, java.util.Arrays.copyOf(DEFAULT_KEYS, SLOTS)); }

    void assignKey(int i, int code) { assign(keys, keysLent, DEFAULT_KEYS, i, code); }

    boolean hasKey(int code) {
        for (int k : keys) if (k == code) return true;
        return false;
    }

    /** the space bar is A as well, unless it was given something else */
    boolean spaceToo() { return !hasKey(KeyEvent.KEYCODE_SPACE); }

    private int keyBits(int code) {
        int bits = 0;
        for (int i = 0; i < SLOTS; i++) if (keys[i] == code) bits |= BITS[i];
        if (bits == 0 && code == KeyEvent.KEYCODE_SPACE) return Native.A;
        return bits == 0 && code == KeyEvent.KEYCODE_H ? Native.HOME : bits;
    }

    static boolean keyAssignable(KeyEvent e) {
        int code = e.getKeyCode();
        return !e.isSystem() && code != KeyEvent.KEYCODE_UNKNOWN && code != KeyEvent.KEYCODE_ESCAPE && code != KeyEvent.KEYCODE_DPAD_CENTER && code != KeyEvent.KEYCODE_ALT_LEFT
                && code != KeyEvent.KEYCODE_META_LEFT && code != KeyEvent.KEYCODE_META_RIGHT && !isController(e.getDevice()) && !KeyEvent.isGamepadButton(code);
    }

    /** the button a mouse event presses or releases, as one of MOUSE; 0: none */
    static int mouseButton(MotionEvent e) {
        if (e.getActionMasked() != MotionEvent.ACTION_BUTTON_PRESS && e.getActionMasked() != MotionEvent.ACTION_BUTTON_RELEASE || !e.isFromSource(InputDevice.SOURCE_MOUSE)) return 0;
        switch (e.getActionButton()) {
            case MotionEvent.BUTTON_PRIMARY: return MOUSE_LEFT;
            case MotionEvent.BUTTON_SECONDARY: return MOUSE_RIGHT;
            case MotionEvent.BUTTON_TERTIARY: return MOUSE_MIDDLE;
            case MotionEvent.BUTTON_BACK: return MOUSE_BACK;
            case MotionEvent.BUTTON_FORWARD: return MOUSE_FORWARD;
            default: return 0;
        }
    }

    static int wheel(MotionEvent e) {
        float way = e.getActionMasked() == MotionEvent.ACTION_SCROLL && e.isFromSource(InputDevice.SOURCE_MOUSE) ? e.getAxisValue(MotionEvent.AXIS_VSCROLL) : 0;
        return way > 0 ? WHEEL_UP : way < 0 ? WHEEL_DOWN : 0;
    }

    /** a press of the right button without the left one, where it does something of its own: no touch */
    boolean ownClick(MotionEvent e) {
        if (!e.isFromSource(InputDevice.SOURCE_MOUSE) || (e.getButtonState() & MotionEvent.BUTTON_PRIMARY) != 0) return false;
        int b = e.getButtonState();
        return (b & MotionEvent.BUTTON_SECONDARY) != 0 && hasKey(MOUSE_RIGHT) || (b & MotionEvent.BUTTON_TERTIARY) != 0 && hasKey(MOUSE_MIDDLE)
                || (b & MotionEvent.BUTTON_BACK) != 0 && hasKey(MOUSE_BACK) || (b & MotionEvent.BUTTON_FORWARD) != 0 && hasKey(MOUSE_FORWARD);
    }

    /** the Back key that Android makes of a mouse button which does something of its own */
    boolean ownBack(KeyEvent e) { return (e.getSource() & InputDevice.SOURCE_MOUSE) == InputDevice.SOURCE_MOUSE && (hasKey(MOUSE_BACK) || hasKey(MOUSE_RIGHT)); }

    boolean key(int code, boolean down) {
        if (down ? keyBits(code) == 0 : !keysDown.contains(code)) return false;
        if (down) keysDown.add(code);
        else keysDown.remove(code);
        int b = 0;
        for (int k : keysDown) b |= keyBits(k);
        keyWays = b & WAYS;
        keyActions = b & ACTIONS;
        keyButtons = b & ~(WAYS | ACTIONS);
        return true;
    }

    /** the key's name as computers show it; "": none */
    static String keyMark(int code) {
        switch (code) {
            case 0: return "";
            case KeyEvent.KEYCODE_DPAD_UP: return "↑";
            case KeyEvent.KEYCODE_DPAD_DOWN: return "↓";
            case KeyEvent.KEYCODE_DPAD_LEFT: return "←";
            case KeyEvent.KEYCODE_DPAD_RIGHT: return "→";
            case KeyEvent.KEYCODE_SPACE: return "Space";
            case KeyEvent.KEYCODE_ENTER: return "Return";
            case KeyEvent.KEYCODE_NUMPAD_ENTER: return "Keypad Enter";
            case KeyEvent.KEYCODE_TAB: return "Tab";
            case KeyEvent.KEYCODE_DEL: return "Backspace";
            case KeyEvent.KEYCODE_FORWARD_DEL: return "Delete";
            case KeyEvent.KEYCODE_MOVE_HOME: return "Home";
            case KeyEvent.KEYCODE_MOVE_END: return "End";
            case KeyEvent.KEYCODE_PAGE_UP: return "PageUp";
            case KeyEvent.KEYCODE_PAGE_DOWN: return "PageDown";
            case KeyEvent.KEYCODE_SHIFT_LEFT: return "Left Shift";
            case KeyEvent.KEYCODE_SHIFT_RIGHT: return "Right Shift";
            case KeyEvent.KEYCODE_CTRL_LEFT: return "Left Ctrl";
            case KeyEvent.KEYCODE_CTRL_RIGHT: return "Right Ctrl";
            case KeyEvent.KEYCODE_ALT_RIGHT: return "Right Alt";
            case MOUSE_RIGHT: return "MR";
            case MOUSE_MIDDLE: return "MM";
            case WHEEL_UP: return "WUP";
            case WHEEL_DOWN: return "WDN";
            default: break;
        }
        if (code > MOUSE) return "M" + (code - MOUSE);
        if (code >= KeyEvent.KEYCODE_NUMPAD_0 && code <= KeyEvent.KEYCODE_NUMPAD_9) return "Keypad " + (code - KeyEvent.KEYCODE_NUMPAD_0);
        char c = android.view.KeyCharacterMap.load(android.view.KeyCharacterMap.VIRTUAL_KEYBOARD).getDisplayLabel(code);
        if (c > ' ') return String.valueOf(c);
        String[] words = KeyEvent.keyCodeToString(code).replace("KEYCODE_", "").split("_");
        StringBuilder b = new StringBuilder();
        for (String w : words) if (!w.isEmpty()) b.append(b.length() == 0 ? "" : " ").append(w.charAt(0)).append(w.substring(1).toLowerCase(java.util.Locale.ROOT));
        return b.toString();
    }

    static String keyName(Context c, int code) {
        switch (code) {
            case 0: return "—";
            case MOUSE_RIGHT: return c.getString(R.string.mouse_right);
            case MOUSE_MIDDLE: return c.getString(R.string.mouse_middle);
            case WHEEL_UP: return c.getString(R.string.wheel_up);
            case WHEEL_DOWN: return c.getString(R.string.wheel_down);
            default: return code > MOUSE ? c.getString(R.string.mouse_other, String.valueOf(code - MOUSE)) : keyMark(code);
        }
    }

    /** what the controller button presses, as BITS */
    int bitFor(int code) {
        if (code == KeyEvent.KEYCODE_BACK) code = KeyEvent.KEYCODE_BUTTON_SELECT;  // some controllers send BACK for View
        if (code == 0) return 0;  // (0 in the map: none)
        int bits = 0;
        for (int i = 0; i < map.length; i++)
            if (map[i] == code) bits |= BITS[i];
        return bits;
    }

    /** no: it moves a stick or does something of the app's */
    boolean forGame(int code) { return (bitFor(code) & (WAYS | ACTIONS | Native.FAST)) == 0; }

    int held() { return held; }

    int pulsed() { return pulse; }

    String mark(int i) { return name(map[i]); }

    /** the button's name on the controller in use, a dash if it has none */
    String name(int code) {
        String s = shortMark(code, maker(InputDevice.getDevice(mapUser)));
        return s.isEmpty() ? "—" : s;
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
        float wx = way(b, LEFT_UP, 3, 2), wy = way(b, LEFT_UP, 0, 1), vx = way(b, RIGHT_UP, 3, 2), vy = way(b, RIGHT_UP, 0, 1);
        if (wx != 0 || wy != 0) {
            float full = (float) Math.hypot(wx, wy);
            lx = wx / full;
            ly = wy / full;
        }
        if (vx != 0 || vy != 0) {
            float full = (float) Math.hypot(vx, vy);
            rx = vx / full;
            ry = vy / full;
        }
        actions = b & ACTIONS;
        held = b & ~(WAYS | ACTIONS);
        padButtons = held | pulse;
    }

    private static int way(int bits, int stick, int plus, int minus) { return ((bits & BITS[stick + plus]) != 0 ? 1 : 0) - ((bits & BITS[stick + minus]) != 0 ? 1 : 0); }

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

    /** a mark as it stands in a sentence: the game's text font has neither PlayStation's signs nor the minus sign and would give way to another one */
    static String word(Context c, String mark) {
        switch (mark) {
            case "✕": return c.getString(R.string.btn_cross);
            case "○": return c.getString(R.string.btn_circle);
            case "□": return c.getString(R.string.btn_square);
            case "△": return c.getString(R.string.btn_triangle);
            case "−": return "–";
            default: return mark;
        }
    }

    /** as name(), with its place for the face buttons */
    String placeName(Context c, int code) {
        int[] places = {R.string.btn_bottom, R.string.btn_right, R.string.btn_top, R.string.btn_left};
        int place = placeOf(code);
        return place < 0 ? listName(c, code) : c.getString(places[place], listName(c, code));
    }

    /** as name(); no controller connected: the names of the usual makers */
    String listName(Context c, int code) {
        if (InputDevice.getDevice(mapUser) != null) return word(c, name(code));
        String[] wiiu = c.getResources().getStringArray(R.array.wiiu_buttons);
        switch (code) {
            case KeyEvent.KEYCODE_BUTTON_A: return "A / " + c.getString(R.string.btn_cross);
            case KeyEvent.KEYCODE_BUTTON_B: return "B / " + c.getString(R.string.btn_circle);
            case KeyEvent.KEYCODE_BUTTON_X: return "X / " + c.getString(R.string.btn_square);
            case KeyEvent.KEYCODE_BUTTON_Y: return "Y / " + c.getString(R.string.btn_triangle);
            case KeyEvent.KEYCODE_BUTTON_L1: return "L1 / LB";
            case KeyEvent.KEYCODE_BUTTON_R1: return "R1 / RB";
            case KeyEvent.KEYCODE_BUTTON_L2: return "L2 / LT";
            case KeyEvent.KEYCODE_BUTTON_R2: return "R2 / RT";
            case KeyEvent.KEYCODE_BUTTON_SELECT: return "Select / View";
            case KeyEvent.KEYCODE_BUTTON_START: return "Start / Menu";
            case KeyEvent.KEYCODE_DPAD_UP: return wiiu[12];
            case KeyEvent.KEYCODE_DPAD_DOWN: return wiiu[13];
            case KeyEvent.KEYCODE_DPAD_LEFT: return wiiu[14];
            case KeyEvent.KEYCODE_DPAD_RIGHT: return wiiu[15];
            default: return name(code);
        }
    }

    float lx, ly, rx, ry;          // controller sticks

    boolean motionActive;          // the last onMotion pushed a stick, a trigger or the hat
    private static final float STICK_USED = 0.5f, STICK_LET_GO = 0.4f;
    private final java.util.Map<Integer, boolean[]> used = new java.util.HashMap<>();  // each controller's sticks, until they are let go

    /** a stick was pushed: once, when it passes half way */
    boolean stickUsed(MotionEvent e) {
        float[] s = pushed(e);
        boolean[] was = used.computeIfAbsent(e.getDeviceId(), k -> new boolean[2]);
        boolean now = false;
        for (int i = 0; i < 2; i++) {
            boolean on = Math.hypot(s[2 * i], s[2 * i + 1]) > (was[i] ? STICK_LET_GO : STICK_USED);
            now |= on && !was[i];
            was[i] = on;
        }
        return now;
    }

    static boolean isController(InputDevice d) {
        if (d == null) return false;
        int s = d.getSources();
        return (s & InputDevice.SOURCE_GAMEPAD) == InputDevice.SOURCE_GAMEPAD
                || (s & InputDevice.SOURCE_JOYSTICK) == InputDevice.SOURCE_JOYSTICK;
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
            return true;
        }
        return key(code, down);
    }

    private static float axis(MotionEvent e, InputDevice dev, int axis) {
        InputDevice.MotionRange r = dev.getMotionRange(axis, e.getSource());
        if (r == null) return 0;
        float v = e.getAxisValue(axis);
        float flat = Math.max(r.getFlat(), 0.12f);
        if (Math.abs(v) < flat) return 0;
        return Math.max(-1f, Math.min(1f, (v - Math.signum(v) * flat) / (1f - flat)));
    }

    static final int LEFT = 0, RIGHT = 2, STICK_STEP = 5, DEAD_MOST = 45, FULL_LEAST = 50;
    private static final int[] STICKS = {15, 100, 15, 100};
    final int[] sticks = STICKS.clone();  // dead zone and full push of the left stick, then of the right one, percent

    void loadSticks(String s) {
        System.arraycopy(STICKS, 0, sticks, 0, 4);
        String[] f = s == null ? new String[0] : s.split(",");
        if (f.length != 4) return;
        try {
            int[] n = new int[4];
            for (int i = 0; i < 4; i++) {
                n[i] = Integer.parseInt(f[i].trim());
                if (i % 2 == 0 ? n[i] < 0 || n[i] > DEAD_MOST : n[i] < FULL_LEAST || n[i] > 100) return;
            }
            System.arraycopy(n, 0, sticks, 0, 4);
        } catch (NumberFormatException e) {
            // the usual ones
        }
    }

    String sticksString() { return sticks[0] + "," + sticks[1] + "," + sticks[2] + "," + sticks[3]; }

    boolean usualSticks() { return java.util.Arrays.equals(sticks, STICKS); }

    float radialScale(float x, float y, int stick) {
        float len = (float) Math.hypot(x, y), dead = sticks[stick] / 100f;
        if (len <= dead) return 0f;
        return Math.min(1f, (len - dead) / (sticks[stick + 1] / 100f - dead)) / len;
    }

    /** left x, y, right x, y as the sticks are pushed, y up */
    static float[] pushed(MotionEvent e) {
        InputDevice dev = e.getDevice();
        // right stick: Z/RZ on most controllers, RX/RY on some
        boolean zrz = dev.getMotionRange(MotionEvent.AXIS_Z) != null && dev.getMotionRange(MotionEvent.AXIS_RZ) != null;
        return new float[] {e.getAxisValue(MotionEvent.AXIS_X), -e.getAxisValue(MotionEvent.AXIS_Y),
                e.getAxisValue(zrz ? MotionEvent.AXIS_Z : MotionEvent.AXIS_RX), -e.getAxisValue(zrz ? MotionEvent.AXIS_RZ : MotionEvent.AXIS_RY)};
    }

    /** Sticks, triggers and hat switches of a controller; true if taken */
    boolean onMotion(MotionEvent e) {
        InputDevice dev = e.getDevice();
        if (!isController(dev) || e.getAction() != MotionEvent.ACTION_MOVE) return false;
        Pad p = pad(e.getDeviceId());
        float[] raw = pushed(e);
        float lx = raw[0], ly = raw[1], rx = raw[2], ry = raw[3];
        float sl = radialScale(lx, ly, LEFT);
        lx *= sl;
        ly *= sl;
        float sr = radialScale(rx, ry, RIGHT);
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
        motionActive = stickUsed(e) || lt > 0.5f && !p.leftTrigger || rt > 0.5f && !p.rightTrigger || hx != p.hatX || hy != p.hatY;
        p.leftTrigger = lt > 0.5f;
        p.rightTrigger = rt > 0.5f;
        if (hx != p.hatX || hy != p.hatY) {
            p.hatX = hx;
            p.hatY = hy;
            press(p, KeyEvent.KEYCODE_DPAD_LEFT, hx < -0.5f);
            press(p, KeyEvent.KEYCODE_DPAD_RIGHT, hx > 0.5f);
            press(p, KeyEvent.KEYCODE_DPAD_UP, hy < -0.5f);
            press(p, KeyEvent.KEYCODE_DPAD_DOWN, hy > 0.5f);
        }
        recompute();
        return true;
    }

    float keyLX() { return way(keyWays, LEFT_UP, 3, 2); }
    float keyLY() { return way(keyWays, LEFT_UP, 0, 1); }
    float keyRX() { return way(keyWays, RIGHT_UP, 3, 2); }
    float keyRY() { return way(keyWays, RIGHT_UP, 0, 1); }

    boolean deviceGone(int id) {
        used.remove(id);
        if (pads.remove(id) == null) return false;
        recompute();
        return true;
    }

    /** Drop everything held (the activity lost focus). */
    void reset() {
        padButtons = keyButtons = pulse = held = actions = keyActions = keyWays = 0;
        keysDown.clear();
        pads.clear();
        lx = ly = rx = ry = 0;
    }
}
