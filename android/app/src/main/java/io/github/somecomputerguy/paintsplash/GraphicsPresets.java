package io.github.somecomputerguy.paintsplash;

import android.app.ActivityManager;
import android.content.Context;
import android.content.SharedPreferences;
import android.opengl.EGL14;
import android.opengl.EGLConfig;
import android.opengl.EGLContext;
import android.opengl.EGLDisplay;
import android.opengl.EGLSurface;
import android.opengl.GLES20;
import android.util.Log;

import java.io.BufferedReader;
import java.io.File;
import java.io.FileReader;
import java.util.Locale;
import java.util.regex.Matcher;
import java.util.regex.Pattern;

final class GraphicsPresets {
    private static final String TAG = "paintsplash";

    static final int LOWEST = 0, LOW = 1, MEDIUM = 2, HIGH = 3, CUSTOM = -1;
    static final int COUNT = 4;

    private static final String[] RES_FG = {"0.75", "1", "1.5", "2"};
    private static final String[] RES = {"0.75", "1", "1", "1.5"};
    // 16x anisotropic filtering (texture bandwidth: the benchmark measures it).
    private static final boolean[] ANISO = {false, false, true, true};

    // pref "preset_state": unset before the first start of a version with presets; "guess" = the
    // starting guess was applied; "reset" = as unset, after Reset all settings; "existing" = an installation from before (settings kept)
    static final String STATE = "preset_state";

    static final String RESET = "reset";

    private GraphicsPresets() {}

    private static boolean guessed(SharedPreferences p) { return p.contains(STATE) && !RESET.equals(p.getString(STATE, null)); }

    static boolean existing(SharedPreferences p, boolean game) { return guessed(p) || (game && !p.contains(STATE)); }

    /** step t has 16x anisotropic filtering */
    static boolean aniso(int t) { return ANISO[t]; }

    /** step t's rendering resolution, with frame generation or without */
    static String res(int t, boolean fg) { return fg ? RES_FG[t] : RES[t]; }

    /** writes step t into the settings before the game starts (the renderer reads them when it starts) */
    static void write(SharedPreferences p, int t, boolean fg, boolean resScale) {
        SharedPreferences.Editor e = p.edit();
        if (resScale) e.putString("res_scale", res(t, fg));
        e.putInt("dyn_res_min", 0).putBoolean("aniso", ANISO[t]);
        e.commit();
    }

    /**
     * Once per installation, before the library loads: a new installation (no game files yet) starts
     * at the guess; an existing one keeps its settings.
     */
    static void firstStart(Context c, SharedPreferences p, File gameDir) {
        if (guessed(p)) return;
        String gpu = glRenderer();
        int mhz = maxCpuMhz();
        long ramMb = ramMb(c);
        int t = guess(gpu, mhz, ramMb);
        boolean existing = existing(p, gameDir.exists());
        Log.i(TAG, "graphics preset: starting guess " + t + " for GPU '" + gpu + "', CPU " + mhz + " MHz, RAM " + ramMb + " MB"
                + (existing ? " (existing installation: settings kept)" : ""));
        start(p, t, existing);
    }

    static void start(SharedPreferences p, int t, boolean existing) {
        if (!existing) write(p, t, false, false);
        // the guess is kept for the menu's hint either way
        p.edit().putString(STATE, existing ? "existing" : "guess").putInt("preset_guess", t).commit();
    }

    /**
     * A rough step from the GPU's name (OpenGL ES renderer string), refined later by the benchmark.
     * From the devices tested: Adreno 732 holds 60 fps, Adreno 640 30 fps at 1x, Mali-G52 / G57
     * stay below 30 fps at 1x. The steps with 60 fps need a fast CPU core and RAM for it.
     */
    static int guess(String gpu, int cpuMhz, long ramMb) {
        String g = gpu.toLowerCase(Locale.ROOT);
        int n = number(g);
        int t;
        if (g.contains("adreno")) t = n >= 730 ? HIGH : n >= 650 ? MEDIUM : n >= 616 ? LOW : LOWEST;
        else if (g.contains("immortalis")) t = HIGH;
        else if (g.contains("mali")) t = n >= 710 ? MEDIUM : n >= 610 || n == 68 || n == 77 || n == 78 ? LOW : LOWEST;
        else if (g.contains("xclipse")) t = MEDIUM;
        else if (g.contains("powervr") || g.contains("img ")) t = LOWEST;
        else t = LOW;
        if (t >= MEDIUM && (cpuMhz > 0 && cpuMhz < 2400 || ramMb > 0 && ramMb < 5000)) t = LOW;
        return t;
    }

    // the model number in a GPU name: "adreno (tm) 640" 640, "mali-g52 mc2" 52, "mali-g710" 710
    private static int number(String g) {
        Matcher m = Pattern.compile("(?:adreno\\D*|mali-g|immortalis-g)(\\d+)").matcher(g);
        return m.find() ? Integer.parseInt(m.group(1)) : 0;
    }

    /** the GPU's name from a throwaway OpenGL ES context ("" if none): Vulkan isn't up before the game */
    static String glRenderer() {
        EGLDisplay d = EGL14.eglGetDisplay(EGL14.EGL_DEFAULT_DISPLAY);
        if (d == EGL14.EGL_NO_DISPLAY || !EGL14.eglInitialize(d, new int[1], 0, new int[1], 0)) return "";
        String name = "";
        EGLContext ctx = EGL14.EGL_NO_CONTEXT;
        EGLSurface surf = EGL14.EGL_NO_SURFACE;
        try {
            EGLConfig[] cfg = new EGLConfig[1];
            int[] num = new int[1];
            int[] attrs = {EGL14.EGL_RENDERABLE_TYPE, EGL14.EGL_OPENGL_ES2_BIT, EGL14.EGL_SURFACE_TYPE, EGL14.EGL_PBUFFER_BIT, EGL14.EGL_NONE};
            if (!EGL14.eglChooseConfig(d, attrs, 0, cfg, 0, 1, num, 0) || num[0] < 1) return "";
            ctx = EGL14.eglCreateContext(d, cfg[0], EGL14.EGL_NO_CONTEXT, new int[] {EGL14.EGL_CONTEXT_CLIENT_VERSION, 2, EGL14.EGL_NONE}, 0);
            surf = EGL14.eglCreatePbufferSurface(d, cfg[0], new int[] {EGL14.EGL_WIDTH, 1, EGL14.EGL_HEIGHT, 1, EGL14.EGL_NONE}, 0);
            if (ctx == EGL14.EGL_NO_CONTEXT || surf == EGL14.EGL_NO_SURFACE || !EGL14.eglMakeCurrent(d, surf, surf, ctx)) return "";
            String r = GLES20.glGetString(GLES20.GL_RENDERER);
            if (r != null) name = r;
        } finally {
            EGL14.eglMakeCurrent(d, EGL14.EGL_NO_SURFACE, EGL14.EGL_NO_SURFACE, EGL14.EGL_NO_CONTEXT);
            if (surf != EGL14.EGL_NO_SURFACE) EGL14.eglDestroySurface(d, surf);
            if (ctx != EGL14.EGL_NO_CONTEXT) EGL14.eglDestroyContext(d, ctx);
            EGL14.eglTerminate(d);
        }
        return name;
    }

    /** the fastest core's highest clock in MHz (0 if unreadable) */
    static int maxCpuMhz() {
        int best = 0;
        File[] cpus = new File("/sys/devices/system/cpu").listFiles((dir, n) -> n.matches("cpu\\d+"));
        if (cpus == null) return 0;
        for (File cpu : cpus) {
            try (BufferedReader r = new BufferedReader(new FileReader(new File(cpu, "cpufreq/cpuinfo_max_freq")))) {
                best = Math.max(best, Integer.parseInt(r.readLine().trim()) / 1000);
            } catch (Exception ignored) {
            }
        }
        return best;
    }

    static long ramMb(Context c) {
        ActivityManager am = (ActivityManager) c.getSystemService(Context.ACTIVITY_SERVICE);
        if (am == null) return 0;
        ActivityManager.MemoryInfo mi = new ActivityManager.MemoryInfo();
        am.getMemoryInfo(mi);
        return mi.totalMem >> 20;
    }
}
