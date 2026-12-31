package io.github.somecomputerguy.paintsplash;

import android.content.Context;
import android.content.Intent;
import android.content.IntentFilter;
import android.os.BatteryManager;
import android.os.SystemClock;

import java.io.BufferedReader;
import java.io.FileReader;
import java.util.ArrayList;
import java.util.List;

/**
 * Numbers for the performance overlay. Android lets apps read little of the system's state: the
 * whole-system CPU load (/proc/stat) is hidden, so CPU is this app's share of all cores
 * (/proc/self/stat); GPU load is the GPU driver's busy counter (Adreno kgsl, Mali, MediaTek GED)
 * where readable;
 * temperatures come from the thermal zones whose names say cpu / gpu, and the battery from the
 * system's battery broadcast. Anything not readable on a device shows as "–".
 */
final class PerfStats {
    float gameFps, frameMs, frameMaxMs, shownFps, fgGpuMs;
    // live: rendering resolution scale in effect, the 3D view's size, dynamic resolution's minimum
    // (0 = off) and the GPU busy share it measured (-1 = off)
    float resScale = 1, resW = 1280, resH = 720, dynMin, dynBusy = -1;
    float avgFps = Float.NaN;  // since the overlay was switched on
    private float frames0 = -1, sec0;
    float cpuPercent = -1, gpuPercent = -1;
    float cpuTemp = Float.NaN, gpuTemp = Float.NaN, batteryTemp = Float.NaN, batteryPercent = Float.NaN, batteryWatts = Float.NaN;

    private final Context context;
    private final int cores = Runtime.getRuntime().availableProcessors();
    private final long ticksPerSec = 100;  // USER_HZ, 100 on Android
    private long lastCpuTicks = -1, lastWallMs;
    private List<String> cpuZones, gpuZones;

    PerfStats(Context context) { this.context = context; }

    private static String gpu = "";
    /** the GPU's name without the trademark sign, "" until the renderer has started */
    static String gpuName() {
        if (gpu.isEmpty()) gpu = Native.gpuName().replace(" (TM)", "").replace("(TM)", "").trim();
        return gpu;
    }

    /** the average starts again with the next numbers */
    void resetAverage() {
        frames0 = -1;
        avgFps = Float.NaN;
    }

    void update() {
        float[] n = Native.perfStats();
        gameFps = n[0];
        frameMs = n[1];
        frameMaxMs = n[2];
        shownFps = n[3];
        fgGpuMs = n[4];
        if (n.length >= 12) {
            resScale = n[7];
            resW = n[8];
            resH = n[9];
            dynMin = n[10];
            dynBusy = n[11];
        }
        if (frames0 < 0) {
            frames0 = n[5];
            sec0 = n[6];
        } else if (n[6] - sec0 >= 1) {
            avgFps = (n[5] - frames0) / (n[6] - sec0);
        }
        readCpu();
        readGpu();
        if (cpuZones == null) findZones();
        cpuTemp = maxTemp(cpuZones);
        gpuTemp = maxTemp(gpuZones);
        readBattery();
    }

    // this process's CPU time (all threads) per wall time and core
    private void readCpu() {
        String s = readLine("/proc/self/stat");
        if (s == null) return;
        // fields after the command name in parentheses: utime and stime are the 12th and 13th
        String[] f = s.substring(s.lastIndexOf(')') + 2).split(" ");
        if (f.length < 13) return;
        long ticks = Long.parseLong(f[11]) + Long.parseLong(f[12]);
        long now = SystemClock.elapsedRealtime();
        if (lastCpuTicks >= 0 && now > lastWallMs)
            cpuPercent = 100f * (ticks - lastCpuTicks) * 1000f / ticksPerSec / (now - lastWallMs) / cores;
        lastCpuTicks = ticks;
        lastWallMs = now;
    }

    // GPU load files: Adreno's "busy total" counter, else the first number of a percentage file
    // (Mali: utilization of the kernel driver, MediaTek GED, Exynos). The first readable one is used.
    private static final String KGSL = "/sys/class/kgsl/kgsl-3d0/gpubusy";
    private static final String[] PERCENT_FILES = {
        "/sys/class/kgsl/kgsl-3d0/gpu_busy_percentage",
        "/sys/kernel/ged/hal/gpu_utilization",
        "/sys/class/misc/mali0/device/utilization",
        "/sys/kernel/gpu/gpu_busy",
        "/sys/class/devfreq/gpufreq/device/utilization",
    };
    private static final java.util.regex.Pattern NUMBER = java.util.regex.Pattern.compile("\\d+(\\.\\d+)?");
    private String gpuFile;  // chosen source; "" if none is readable

    private void readGpu() {
        if (gpuFile == null) {
            gpuFile = "";
            if (readLine(KGSL) != null) gpuFile = KGSL;
            else for (String p : PERCENT_FILES)
                if (!Float.isNaN(firstNumber(readLine(p)))) { gpuFile = p; break; }
        }
        if (gpuFile.isEmpty()) {
            readHeadroom();
            return;
        }
        String s = readLine(gpuFile);
        if (s == null) return;
        if (gpuFile.equals(KGSL)) {
            String[] f = s.trim().split("\\s+");
            if (f.length < 2) return;
            long busy = Long.parseLong(f[0]), total = Long.parseLong(f[1]);
            if (total > 0) gpuPercent = 100f * busy / total;
        } else {
            float v = firstNumber(s);
            if (v >= 0 && v <= 100) gpuPercent = v;
        }
    }

    private boolean headroom = android.os.Build.VERSION.SDK_INT >= 36;
    private long headroomMs, headroomWait;

    @android.annotation.TargetApi(36)
    private void readHeadroom() {
        long now = SystemClock.elapsedRealtime();
        if (!headroom || now - headroomMs < headroomWait) return;
        headroomMs = now;
        try {
            android.os.health.SystemHealthManager m = context.getSystemService(android.os.health.SystemHealthManager.class);
            headroomWait = m.getGpuHeadroomMinIntervalMillis();
            float left = m.getGpuHeadroom(new android.os.GpuHeadroomParams.Builder()
                    .setCalculationType(android.os.GpuHeadroomParams.GPU_HEADROOM_CALCULATION_TYPE_AVERAGE).build());
            gpuPercent = left >= 0 && left <= 100 ? 100 - left : -1;
        } catch (RuntimeException e) {
            headroom = false;
            gpuPercent = -1;
            android.util.Log.i("paintsplash", "no GPU headroom: " + e);
        }
    }

    private static float firstNumber(String s) {
        if (s == null) return Float.NaN;
        java.util.regex.Matcher m = NUMBER.matcher(s);
        return m.find() ? Float.parseFloat(m.group()) : Float.NaN;
    }

    private void findZones() {
        cpuZones = new ArrayList<>();
        gpuZones = new ArrayList<>();
        for (int i = 0; i < 128; i++) {
            String type = readLine("/sys/class/thermal/thermal_zone" + i + "/type");
            if (type == null) {
                if (i > 0 && readLine("/sys/class/thermal/thermal_zone" + (i + 1) + "/type") == null) break;
                continue;
            }
            String t = type.trim().toLowerCase(java.util.Locale.ROOT);
            String path = "/sys/class/thermal/thermal_zone" + i + "/temp";
            if (cpuZone(t)) cpuZones.add(path);
            else if (gpuZone(t)) gpuZones.add(path);
        }
    }

    static boolean cpuZone(String t) {
        return t.startsWith("cpu") || t.contains("cpu-") || t.contains("cluster") || t.equals("big") || t.equals("mid") || t.equals("little");
    }

    static boolean gpuZone(String t) { return t.startsWith("gpu") || t.contains("gpuss") || t.contains("mali") || t.contains("g3d"); }

    // hottest sensor of a group, °C (zones report millidegrees, a few report degrees)
    private static float maxTemp(List<String> zones) {
        float max = Float.NaN;
        for (String z : zones) {
            String s = readLine(z);
            if (s == null) continue;
            try {
                float v = Float.parseFloat(s.trim());
                if (Math.abs(v) > 1000) v /= 1000f;
                if (v > -30 && v < 150 && (Float.isNaN(max) || v > max)) max = v;
            } catch (NumberFormatException ignored) {
            }
        }
        return max;
    }

    private static final long BATTERY_MS = 5000;
    private long batteryAt = -BATTERY_MS;

    static boolean hasBattery(Context c) {
        Intent b = c.registerReceiver(null, new IntentFilter(Intent.ACTION_BATTERY_CHANGED));
        return b != null && b.getBooleanExtra(BatteryManager.EXTRA_PRESENT, false);
    }

    private void readBattery() {
        long now = SystemClock.elapsedRealtime();
        if (now - batteryAt < BATTERY_MS) return;
        batteryAt = now;
        Intent b = context.registerReceiver(null, new IntentFilter(Intent.ACTION_BATTERY_CHANGED));
        if (b == null || !b.getBooleanExtra(BatteryManager.EXTRA_PRESENT, false)) return;
        int level = b.getIntExtra(BatteryManager.EXTRA_LEVEL, -1), most = b.getIntExtra(BatteryManager.EXTRA_SCALE, 0);
        batteryPercent = level >= 0 && most > 0 ? 100f * level / most : Float.NaN;
        batteryWatts = b.getIntExtra(BatteryManager.EXTRA_PLUGGED, 0) != 0 ? Float.NaN
                : watts(context.getSystemService(BatteryManager.class).getIntProperty(BatteryManager.BATTERY_PROPERTY_CURRENT_NOW), b.getIntExtra(BatteryManager.EXTRA_VOLTAGE, 0));
        int t = b.getIntExtra(BatteryManager.EXTRA_TEMPERATURE, Integer.MIN_VALUE);  // tenths of °C
        if (t != Integer.MIN_VALUE) batteryTemp = t / 10f;
    }

    /**
     * What the whole device draws while nothing is plugged in. Android promises µA, below zero while the battery empties, and mV; devices keep
     * neither to the unit nor to the sign. The sign does not matter then, and the unit shows: a display alone needs more than 20 mA, and no
     * device draws 20 A. Not promised: that the chip measures at all (0 or the lowest number), or both cells of a battery with two.
     */
    static float watts(int current, int millivolts) {
        if (current == Integer.MIN_VALUE || millivolts < 2500 || millivolts > 25000) return Float.NaN;
        double milliamps = Math.abs((double) current);
        if (milliamps >= 20000) milliamps /= 1000;
        double w = milliamps * millivolts / 1e6;
        return w >= 0.3 && w <= 100 ? (float) w : Float.NaN;
    }

    private static String readLine(String path) {
        try (BufferedReader r = new BufferedReader(new FileReader(path))) {
            return r.readLine();
        } catch (Exception e) {
            return null;
        }
    }
}
