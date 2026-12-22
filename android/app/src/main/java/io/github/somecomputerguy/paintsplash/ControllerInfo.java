package io.github.somecomputerguy.paintsplash;

import android.hardware.BatteryState;
import android.hardware.Sensor;
import android.os.Build;
import android.os.Vibrator;
import android.os.VibratorManager;
import android.view.InputDevice;
import android.view.KeyEvent;
import android.view.MotionEvent;

import java.util.ArrayList;
import java.util.List;
import java.util.Locale;

final class ControllerInfo {
    private ControllerInfo() {}

    static List<InputDevice> connected() {
        List<InputDevice> l = new ArrayList<>();
        for (int id : InputDevice.getDeviceIds()) {
            InputDevice d = InputDevice.getDevice(id);
            if (d == null || d.isVirtual() || !InputMapper.isController(d)) continue;
            l.add(d);
        }
        return l;
    }

    static String log() {
        StringBuilder b = new StringBuilder();
        for (InputDevice d : connected()) describe(b, d);
        return b.toString();
    }

    private static void describe(StringBuilder b, InputDevice d) {
        String vendor = vendorName(d.getVendorId());
        b.append(String.format(Locale.ROOT, "  controller %04x:%04x%s, player %d, %s\n", d.getVendorId(), d.getProductId(),
                vendor != null ? " (" + vendor + ")" : "", d.getControllerNumber(), d.isExternal() ? "external" : "built in"));
        b.append("    sources: ").append(sources(d.getSources())).append('\n');
        b.append("    rumble: ").append(rumble(d)).append('\n');
        if (notPassedOn(d)) b.append("    no rumble: needs ").append(driver(d)).append(", kernel ").append(System.getProperty("os.version", "?")).append('\n');
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.S) {
            BatteryState s = d.getBatteryState();
            if (s.isPresent()) b.append("    battery: ").append(Math.round(s.getCapacity() * 100)).append(" %, status ").append(s.getStatus()).append('\n');
            for (Sensor x : d.getSensorManager().getSensorList(Sensor.TYPE_ALL))
                b.append("    sensor: ").append(x.getStringType()).append(", range ").append(x.getMaximumRange()).append(", step ").append(x.getResolution())
                        .append(", min delay ").append(x.getMinDelay()).append(" us\n");
        }
        b.append("    buttons:");
        boolean[] has = d.hasKeys(KEYS);
        for (int i = 0; i < KEYS.length; i++) if (has[i]) b.append(' ').append(KeyEvent.keyCodeToString(KEYS[i]).replace("KEYCODE_", ""));
        b.append('\n');
        for (InputDevice.MotionRange r : d.getMotionRanges())
            b.append("    axis ").append(MotionEvent.axisToString(r.getAxis()).replace("AXIS_", "")).append(": ").append(r.getMin()).append(" to ").append(r.getMax())
                    .append(", flat ").append(r.getFlat()).append(", fuzz ").append(r.getFuzz()).append('\n');
    }

    private static String rumble(InputDevice d) {
        if (Build.VERSION.SDK_INT < Build.VERSION_CODES.S) return hasRumble(d) ? "yes" : "none";
        VibratorManager m = d.getVibratorManager();
        StringBuilder b = new StringBuilder();
        for (int id : m.getVibratorIds()) {
            Vibrator v = m.getVibrator(id);
            if (v.hasVibrator()) b.append(b.length() == 0 ? "" : ", ").append("motor ").append(id).append(v.hasAmplitudeControl() ? " with strength" : " on or off only");
        }
        return b.length() == 0 ? "none" : b.toString();
    }

    /** the Linux kernel driver that hands this controller's rumble to Android, or null: none known
     *  (a controller this app doesn't know to have them) */
    static String driver(InputDevice d) {
        if (InputMapper.isSony(d))  // DualSense / DualSense Edge: hid-playstation; DualShock 4 (and 3): hid-sony
            return d.getProductId() == 0x0CE6 || d.getProductId() == 0x0DF2 ? "hid-playstation (Linux 5.12+)" : "hid-sony";
        if (InputMapper.isNintendo(d)) return "hid-nintendo (Linux 5.16+)";
        if (d.getVendorId() == 0x045E) return "xpad / hid-microsoft";  // Xbox
        return null;
    }

    /** a controller known to have rumble, whose Android doesn't hand it to apps on this device */
    static boolean notPassedOn(InputDevice d) {
        return d != null && driver(d) != null && !hasRumble(d);
    }

    /** the first connected controller whose rumble doesn't reach apps here (Rumble's hint), or null */
    static InputDevice firstNotPassedOn() {
        for (InputDevice d : connected())
            if (notPassedOn(d)) return d;
        return null;
    }

    static boolean hasRumble(InputDevice d) {
        Vibrator v = Build.VERSION.SDK_INT >= Build.VERSION_CODES.S ? d.getVibratorManager().getDefaultVibrator() : d.getVibrator();
        return v != null && v.hasVibrator();
    }

    private static final int[] KEYS = {KeyEvent.KEYCODE_BUTTON_A, KeyEvent.KEYCODE_BUTTON_B, KeyEvent.KEYCODE_BUTTON_C,
            KeyEvent.KEYCODE_BUTTON_X, KeyEvent.KEYCODE_BUTTON_Y, KeyEvent.KEYCODE_BUTTON_Z,
            KeyEvent.KEYCODE_BUTTON_L1, KeyEvent.KEYCODE_BUTTON_R1, KeyEvent.KEYCODE_BUTTON_L2, KeyEvent.KEYCODE_BUTTON_R2,
            KeyEvent.KEYCODE_BUTTON_THUMBL, KeyEvent.KEYCODE_BUTTON_THUMBR,
            KeyEvent.KEYCODE_BUTTON_SELECT, KeyEvent.KEYCODE_BUTTON_START, KeyEvent.KEYCODE_BUTTON_MODE,
            KeyEvent.KEYCODE_BACK, KeyEvent.KEYCODE_HOME, KeyEvent.KEYCODE_MENU, KeyEvent.KEYCODE_MEDIA_RECORD,
            KeyEvent.KEYCODE_DPAD_UP, KeyEvent.KEYCODE_DPAD_DOWN, KeyEvent.KEYCODE_DPAD_LEFT, KeyEvent.KEYCODE_DPAD_RIGHT,
            KeyEvent.KEYCODE_DPAD_CENTER,
            KeyEvent.KEYCODE_BUTTON_1, KeyEvent.KEYCODE_BUTTON_2, KeyEvent.KEYCODE_BUTTON_3, KeyEvent.KEYCODE_BUTTON_4,
            KeyEvent.KEYCODE_BUTTON_5, KeyEvent.KEYCODE_BUTTON_6, KeyEvent.KEYCODE_BUTTON_7, KeyEvent.KEYCODE_BUTTON_8,
            KeyEvent.KEYCODE_BUTTON_9, KeyEvent.KEYCODE_BUTTON_10, KeyEvent.KEYCODE_BUTTON_11, KeyEvent.KEYCODE_BUTTON_12,
            KeyEvent.KEYCODE_BUTTON_13, KeyEvent.KEYCODE_BUTTON_14, KeyEvent.KEYCODE_BUTTON_15, KeyEvent.KEYCODE_BUTTON_16};

    private static final int[] SOURCES = {InputDevice.SOURCE_GAMEPAD, InputDevice.SOURCE_JOYSTICK, InputDevice.SOURCE_DPAD,
            InputDevice.SOURCE_KEYBOARD, InputDevice.SOURCE_MOUSE, InputDevice.SOURCE_MOUSE_RELATIVE, InputDevice.SOURCE_TOUCHPAD,
            InputDevice.SOURCE_TOUCHSCREEN, InputDevice.SOURCE_TOUCH_NAVIGATION, InputDevice.SOURCE_STYLUS,
            InputDevice.SOURCE_BLUETOOTH_STYLUS, InputDevice.SOURCE_TRACKBALL, InputDevice.SOURCE_ROTARY_ENCODER,
            InputDevice.SOURCE_HDMI, 0x04000000 /* SOURCE_SENSOR, API 31 */};
    private static final String[] SOURCE_NAMES = {"gamepad", "joystick", "d-pad", "keyboard", "mouse", "mouse (relative)",
            "touchpad", "touchscreen", "touch navigation", "stylus", "Bluetooth stylus", "trackball", "rotary encoder", "HDMI", "sensor"};

    private static String sources(int bits) {
        StringBuilder b = new StringBuilder();
        for (int i = 0; i < SOURCES.length; i++)
            if ((bits & SOURCES[i]) == SOURCES[i]) b.append(b.length() == 0 ? "" : ", ").append(SOURCE_NAMES[i]);
        return b + "  (" + String.format(Locale.ROOT, "0x%08X", bits) + ")";
    }

    private static String vendorName(int v) {
        switch (v) {
            case 0x054C: return "Sony";
            case 0x057E: return "Nintendo";
            case 0x045E: return "Microsoft";
            case 0x046D: return "Logitech";
            case 0x2DC8: return "8BitDo";
            case 0x0F0D: return "Hori";
            case 0x0E6F: return "PDP";
            case 0x24C6: return "PowerA";
            case 0x20D6: return "PowerA";
            case 0x1532: return "Razer";
            case 0x28DE: return "Valve";
            case 0x18D1: return "Google";
            case 0x1949: return "Amazon";
            case 0x0738: return "Mad Catz";
            case 0x044F: return "Thrustmaster";
            case 0x3537: return "GameSir";
            case 0x0079: return "DragonRise";
            case 0x2E95: return "SCUF";
            case 0x0B05: return "ASUS";
            case 0x1038: return "SteelSeries";
            case 0x2C22: return "Qanba";
            case 0x0955: return "NVIDIA";
            case 0x2F24: return "Backbone";
            default: return null;
        }
    }
}
