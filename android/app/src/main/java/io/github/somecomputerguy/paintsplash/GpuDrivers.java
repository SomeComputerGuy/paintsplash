package io.github.somecomputerguy.paintsplash;

import android.content.Context;
import android.net.Uri;
import android.opengl.EGL14;
import android.opengl.EGLConfig;
import android.opengl.EGLContext;
import android.opengl.EGLDisplay;
import android.opengl.EGLSurface;
import android.opengl.GLES20;

import org.json.JSONException;
import org.json.JSONObject;

import java.io.File;
import java.io.FileOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.io.OutputStream;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.util.ArrayList;
import java.util.List;
import java.util.zip.ZipEntry;
import java.util.zip.ZipFile;
import java.util.zip.ZipInputStream;

/**
 * GPU drivers the user installed, for Adreno GPUs: driver packages in the AdrenoTools format (a zip
 * with meta.json and the driver's .so files, as other emulators use them), which libadrenotools
 * loads in place of the system driver (runtime/src/vk/vk_device.cpp, load_vulkan). Each package is
 * unpacked into files/gpu_drivers/<id>/; libadrenotools' two hook libraries are copied from the APK
 * into files/gpu_drivers/.hooks/ (the APK's native libraries aren't extracted on install).
 *
 * Every start with an installed driver is checked: MainActivity creates <id>/.probe before it, and
 * the renderer deletes it after 120 frames with that driver. A .probe left from the last start
 * means the driver crashed, hung or couldn't be loaded there, and the system driver is used again.
 */
final class GpuDrivers {
    private GpuDrivers() {}

    static final String BUNDLED_PREFIX = "bundled-";

    private static byte[] bundledZip;

    static final class Driver {
        String id, name, version, description, library, vendor; int minApi;

        /** a Turnip (Mesa) build, by the package's vendor or the usual library and package names */
        boolean turnip() {
            return library.contains("freedreno") || vendor.equalsIgnoreCase("mesa") || name.toLowerCase(java.util.Locale.ROOT).contains("turnip");
        }
        File dir;
    }

    /** Custom drivers only work on Adreno GPUs (the kernel's kgsl device). */
    static boolean supported() { return new File("/dev/kgsl-3d0").exists(); }

    /** The GPU's model as the kernel names it ("Adreno650v3"), or "" if it can't be read. */
    static String gpuModel() {
        try {
            return new String(Files.readAllBytes(new File("/sys/class/kgsl/kgsl-3d0/gpu_model").toPath()), StandardCharsets.UTF_8).trim();
        } catch (IOException | RuntimeException e) {
            return "";
        }
    }

    static boolean needsUbwcHint(Context c, android.content.SharedPreferences prefs) {
        String gpu = gpuModel();
        if (!gpu.startsWith("Adreno740") && !gpu.contains("A32")) return false;
        return "samsung".equalsIgnoreCase(android.os.Build.MANUFACTURER) || phoneDriverVersion(prefs) >= 700;
    }

    static int parseDriverVersion(String gl) {
        java.util.regex.Matcher m = java.util.regex.Pattern.compile("V@(\\d{1,6})").matcher(gl == null ? "" : gl);
        return m.find() ? Integer.parseInt(m.group(1)) : 0;
    }

    private static int phoneDriverVersion(android.content.SharedPreferences prefs) {
        String key = android.os.Build.FINGERPRINT + "|";
        String known = prefs.getString("phone_gl_version", "");
        if (known.startsWith(key)) return parseDriverVersion(known.substring(key.length()));
        String gl = phoneGlVersion();
        if (!gl.isEmpty()) prefs.edit().putString("phone_gl_version", key + gl).apply();
        return parseDriverVersion(gl);
    }

    private static String phoneGlVersion() {
        EGLDisplay display = EGL14.eglGetDisplay(EGL14.EGL_DEFAULT_DISPLAY);
        int[] v = new int[2];
        if (display == EGL14.EGL_NO_DISPLAY || !EGL14.eglInitialize(display, v, 0, v, 1)) return "";
        EGLContext context = EGL14.EGL_NO_CONTEXT;
        EGLSurface surface = EGL14.EGL_NO_SURFACE;
        try {
            EGLConfig[] configs = new EGLConfig[1];
            int[] n = new int[1];
            int[] want = {EGL14.EGL_SURFACE_TYPE, EGL14.EGL_PBUFFER_BIT, EGL14.EGL_RENDERABLE_TYPE, EGL14.EGL_OPENGL_ES2_BIT, EGL14.EGL_NONE};
            if (!EGL14.eglChooseConfig(display, want, 0, configs, 0, 1, n, 0) || n[0] == 0) return "";
            context = EGL14.eglCreateContext(display, configs[0], EGL14.EGL_NO_CONTEXT, new int[] {EGL14.EGL_CONTEXT_CLIENT_VERSION, 2, EGL14.EGL_NONE}, 0);
            surface = EGL14.eglCreatePbufferSurface(display, configs[0], new int[] {EGL14.EGL_WIDTH, 1, EGL14.EGL_HEIGHT, 1, EGL14.EGL_NONE}, 0);
            if (context == EGL14.EGL_NO_CONTEXT || surface == EGL14.EGL_NO_SURFACE || !EGL14.eglMakeCurrent(display, surface, surface, context)) return "";
            String gl = GLES20.glGetString(GLES20.GL_VERSION);
            return gl == null ? "" : gl;
        } catch (RuntimeException e) {
            return "";
        } finally {
            EGL14.eglMakeCurrent(display, EGL14.EGL_NO_SURFACE, EGL14.EGL_NO_SURFACE, EGL14.EGL_NO_CONTEXT);
            if (surface != EGL14.EGL_NO_SURFACE) EGL14.eglDestroySurface(display, surface);
            if (context != EGL14.EGL_NO_CONTEXT) EGL14.eglDestroyContext(display, context);
        }
    }

    static File root(Context c) { return new File(c.getFilesDir(), "gpu_drivers"); }

    static File hookDir(Context c) { return new File(root(c), ".hooks"); }

    static List<Driver> list(Context c) {
        List<Driver> out = new ArrayList<>();
        File[] dirs = root(c).listFiles(f -> f.isDirectory() && !f.getName().startsWith("."));
        if (dirs == null) return out;
        java.util.Arrays.sort(dirs);
        for (File d : dirs) {
            Driver drv = read(d);
            if (drv != null && !drv.id.startsWith(BUNDLED_PREFIX)) out.add(drv);
        }
        return out;
    }

    static Driver find(Context c, String id) {
        if (id == null || id.isEmpty()) return null;
        Driver d = id.contains("/") || id.contains("\\") || id.equals(".") || id.equals("..") ? null : read(new File(root(c), id)); return d != null && d.minApi <= android.os.Build.VERSION.SDK_INT ? d : null;
    }

    private static String optStr(JSONObject m, String key) { Object v = m.opt(key); return v instanceof String ? (String) v : ""; }
    private static boolean textOk(String s) { return s.getBytes(StandardCharsets.UTF_8).length <= 512 && s.indexOf('\r') < 0 && s.indexOf('\n') < 0 && s.indexOf('\0') < 0; } private static boolean finite(Object v, int depth) { if (depth > 32) return false; if (v instanceof Number) return Double.isFinite(((Number) v).doubleValue());
        if (v instanceof JSONObject) for (java.util.Iterator<String> it = ((JSONObject) v).keys(); it.hasNext(); ) if (!finite(((JSONObject) v).opt(it.next()), depth + 1)) return false;
        if (v instanceof org.json.JSONArray) for (int i = 0; i < ((org.json.JSONArray) v).length(); i++) if (!finite(((org.json.JSONArray) v).opt(i), depth + 1)) return false; return true; }
    private static boolean strictKeys(String text) { java.util.ArrayList<java.util.HashSet<String>> stack = new java.util.ArrayList<>();
        for (int i = 0; i < text.length(); ) { char c = text.charAt(i);
            if (c == '"') {
                StringBuilder sb = new StringBuilder(); i++;
                for (; i < text.length(); i++) {
                    char k = text.charAt(i);
                    if (k == '"') { i++; break; }
                    if (k == '\\') {
                        if (++i >= text.length()) return false;
                        char e = text.charAt(i);
                        if (e == 'u') { if (i + 4 >= text.length()) return false; sb.append((char) Integer.parseInt(text.substring(i + 1, i + 5), 16)); i += 4; }
                        else { int p = "btnfr\"\\/".indexOf(e); if (p < 0) return false; sb.append("\b\t\n\f\r\"\\/".charAt(p)); }
                    } else if (k < 0x20) return false;
                    else sb.append(k);
                }
                for (int q = 0; q < sb.length(); q++) { char ch = sb.charAt(q); if (ch >= 0xd800 && ch < 0xdc00 && (q + 1 >= sb.length() || sb.charAt(q + 1) < 0xdc00 || sb.charAt(q + 1) > 0xdfff)) return false; if (ch >= 0xdc00 && ch <= 0xdfff && (q == 0 || sb.charAt(q - 1) < 0xd800 || sb.charAt(q - 1) > 0xdbff)) return false; }
                int j = i; while (j < text.length() && (text.charAt(j) == ' ' || text.charAt(j) == '\t' || text.charAt(j) == '\n' || text.charAt(j) == '\r')) j++; if (j < text.length() && text.charAt(j) == ':' && !stack.isEmpty() && stack.get(stack.size() - 1) != null && !stack.get(stack.size() - 1).add(sb.toString())) return false;
                continue;
            } else if (c == '{') stack.add(new java.util.HashSet<>());
            else if (c == '[') stack.add(null);
            else if (c == '}' || c == ']') { if (stack.isEmpty()) return false; stack.remove(stack.size() - 1); }
            i++;
        }
        return true; }
    private static boolean arm64Elf(File f) { try (InputStream in = Files.newInputStream(f.toPath())) { byte[] h = new byte[64]; int n = 0;
            for (int k; n < h.length && (k = in.read(h, n, h.length - n)) > 0; ) n += k; return n == 64 && h[0] == 127 && h[1] == 'E' && h[2] == 'L' && h[3] == 'F' && h[4] == 2 && h[5] == 1 && h[6] == 1 && h[16] == 3 && h[17] == 0 && (h[18] & 0xff) == 183 && h[19] == 0;
        } catch (IOException e) { return false; } }

    private static Driver read(File dir) {
        try {
            File metaFile = new File(dir, "meta.json");
            if (Files.isSymbolicLink(dir.toPath()) || !metaFile.isFile() || Files.isSymbolicLink(metaFile.toPath()) || metaFile.length() > 16384) return null; String text = new String(Files.readAllBytes(metaFile.toPath()), StandardCharsets.UTF_8); if (text.indexOf('\0') >= 0 || !strictKeys(text)) return null;
            org.json.JSONTokener tok = new org.json.JSONTokener(text); JSONObject m = new JSONObject(tok);
            if (tok.nextClean() != 0) return null;
            Object schema = m.opt("schemaVersion"); if (!(schema instanceof Number) || ((Number) schema).doubleValue() != 1.0 || !finite(m, 0)) return null;
            Driver d = new Driver();
            d.id = dir.getName();
            d.dir = dir;
            d.library = m.getString("libraryName"); Object name = m.opt("name"); if (!(name instanceof String)) return null; d.name = (String) name;
            d.version = optStr(m, "driverVersion"); if (d.version.isEmpty()) d.version = optStr(m, "packageVersion");
            d.description = optStr(m, "description"); d.vendor = optStr(m, "vendor");
            if (!textOk(d.library) || !textOk(d.name) || !textOk(d.version) || !textOk(d.vendor)) return null; if (d.name.isEmpty() || d.library.isEmpty() || !d.library.endsWith(".so") || d.library.contains("/") || d.library.contains("\\") || d.library.contains(":")) return null;
            Object api = m.opt("minApi"); if (!(api instanceof Number)) return null; double a = ((Number) api).doubleValue();
            if (a < 0 || a > 1000 || a != Math.floor(a)) return null; d.minApi = (int) a;
            File[] entries = dir.listFiles(); if (entries == null) return null; for (File e : entries) { String n = e.getName();
                boolean known = n.equals("meta.json") || n.equals(".probe") || n.equals(".pipeline_cache") || n.equals("LICENSE") || n.equals("LICENSE.txt") || n.equals("README.md"); if (Files.isSymbolicLink(e.toPath()) || !e.isFile() || (!known && !n.endsWith(".so")) || (n.endsWith(".so") && !arm64Elf(e))) return null; }
            return new File(dir, d.library).exists() ? d : null;
        } catch (IOException | JSONException | NumberFormatException | StackOverflowError e) { return null; }
    }

    /** Unpacks a driver package; returns its id. Throws with a message for the user if it isn't one. */
    static String install(Context c, Uri uri) throws IOException {
        try (InputStream in = c.getContentResolver().openInputStream(uri)) {
            if (in == null) throw new IOException(c.getString(R.string.gpu_driver_not_package));
            return installZip(c, in, null);
        }
    }

    private static String installZip(Context c, InputStream in, String fixedId) throws IOException {
        File tmp = new File(root(c), ".install");
        Backup.deleteTree(tmp);
        if (!tmp.mkdirs()) throw new IOException(c.getString(R.string.files_not_written));
        long total = 0, before = 0; int entries = 0; java.util.HashSet<String> seen = new java.util.HashSet<>();
        try (ZipInputStream zip = new ZipInputStream(in)) {
            byte[] buf = new byte[1 << 16];
            for (ZipEntry e; (e = zip.getNextEntry()) != null; ) {
                String n = e.getName(); before = total;
                if (++entries > 4096 || !seen.add(n) || e.isDirectory() || n.contains("/") || n.contains("\\") || n.contains(":") || !(n.equals("meta.json") || n.endsWith(".so") || n.equals("LICENSE") || n.equals("LICENSE.txt") || n.equals("README.md"))) throw new IOException(c.getString(R.string.gpu_driver_not_package));
                try (OutputStream out = new FileOutputStream(new File(tmp, n))) {
                    for (int k; (k = zip.read(buf)) > 0; ) {
                        total += k;
                        if (total - before > (128L << 20) || total > (512L << 20)) throw new IOException(c.getString(R.string.gpu_driver_not_package));
                        out.write(buf, 0, k);
                    }
                }
            }
        } catch (IOException e) {
            Backup.deleteTree(tmp);
            throw e;
        }
        Driver d = read(tmp);
        if (d == null) {
            Backup.deleteTree(tmp);
            throw new IOException(c.getString(R.string.gpu_driver_not_package));
        }
        if (d.minApi > android.os.Build.VERSION.SDK_INT) { Backup.deleteTree(tmp); throw new IOException(c.getString(R.string.gpu_driver_newer_android)); }
        String id = fixedId;
        if (id == null) {
            id = (d.name + "-" + d.version).replaceAll("[^A-Za-z0-9._-]+", "_");
            if (id.startsWith(BUNDLED_PREFIX)) id = "user-" + id;
            if (id.length() > 80) id = id.substring(0, 80);
        }
        File dest = new File(root(c), id);
        Backup.deleteTree(dest);
        if (!tmp.renameTo(dest)) {
            Backup.deleteTree(tmp);
            throw new IOException(c.getString(R.string.files_not_written));
        }
        return id;
    }

    static String chosenId(Context c, android.content.SharedPreferences prefs) {
        String id = prefs.getString("gpu_driver", "");
        if (id.isEmpty() ? !prefs.contains("gpu_driver") : id.startsWith(BUNDLED_PREFIX)) {
            String seeded = seedBundled(c);
            if (seeded != null) return seeded;
        }
        return id;
    }

    static String chosenLabel(Context c, android.content.SharedPreferences prefs, String systemVersion) {
        Driver d = supported() ? find(c, chosenId(c, prefs)) : null;
        if (d == null) return "system driver" + (systemVersion.isEmpty() ? "" : " (" + systemVersion + ")");
        return d.id.startsWith(BUNDLED_PREFIX) ? "bundled " + d.name + " " + d.version : d.name + " " + d.version + " (user driver)";
    }

    static Driver bundled(Context c) {
        String id = seedBundled(c);
        return id == null ? null : find(c, id);
    }

    static synchronized String seedBundled(Context c) {
        if (!supported()) return null;
        if (bundledZip == null) {
            try (InputStream in = c.getAssets().open("gpu_drivers/bundled.zip")) {
                java.io.ByteArrayOutputStream bos = new java.io.ByteArrayOutputStream();
                byte[] buf = new byte[1 << 16];
                for (int k; (k = in.read(buf)) > 0; ) bos.write(buf, 0, k);
                bundledZip = bos.toByteArray();
            } catch (IOException e) {
                return null;
            }
        }
        byte[] zipBytes = bundledZip;
        JSONObject m;
        try {
            m = bundledMeta(new java.io.ByteArrayInputStream(zipBytes));
        } catch (IOException e) {
            return null;
        }
        if (m == null) return null;
        String version = bundledVersion(m);
        if (version.isEmpty()) return null;
        String id = bundledId(version);
        Driver have = find(c, id);
        if (have == null || !sameLibrary(have, zipBytes, optStr(m, "libraryName"))) {
            try (InputStream in = new java.io.ByteArrayInputStream(zipBytes)) {
                id = installZip(c, in, id);
            } catch (IOException e) {
                android.util.Log.w("GpuDrivers", "bundled driver seed failed", e);
                return null;
            }
        }
        return id;
    }

    private static String bundledVersion(JSONObject m) {
        String v = optStr(m, "driverVersion");
        return v.isEmpty() ? optStr(m, "packageVersion") : v;
    }

    private static JSONObject bundledMeta(InputStream in) throws IOException {
        byte[] b = entry(in, "meta.json", 16384);
        if (b == null) return null;
        try {
            return new JSONObject(new String(b, StandardCharsets.UTF_8));
        } catch (JSONException e) {
            return null;
        }
    }

    private static byte[] zipEntry(byte[] zipBytes, String name) throws IOException {
        return entry(new java.io.ByteArrayInputStream(zipBytes), name, Integer.MAX_VALUE);
    }

    private static byte[] entry(InputStream in, String name, int cap) throws IOException {
        try (ZipInputStream zip = new ZipInputStream(in)) {
            byte[] buf = new byte[1 << 16];
            for (ZipEntry e; (e = zip.getNextEntry()) != null; ) {
                if (!e.getName().equals(name)) continue;
                java.io.ByteArrayOutputStream bos = new java.io.ByteArrayOutputStream();
                for (int k; (k = zip.read(buf)) > 0; ) {
                    bos.write(buf, 0, k);
                    if (bos.size() > cap) return null;
                }
                return bos.toByteArray();
            }
        }
        return null;
    }

    private static String verifiedLibrary;

    private static boolean sameLibrary(Driver have, byte[] zipBytes, String lib) {
        if (!have.library.equals(lib)) return false;
        try {
            java.nio.file.Path p = new File(have.dir, lib).toPath();
            String key = p + " " + Files.size(p) + " " + Files.getLastModifiedTime(p);
            if (key.equals(verifiedLibrary)) return true;
            byte[] want = zipEntry(zipBytes, lib);
            if (want == null || !java.util.Arrays.equals(want, Files.readAllBytes(p))) return false;
            verifiedLibrary = key;
            return true;
        } catch (IOException e) {
            return false;
        }
    }

    private static String bundledId(String version) {
        String id = BUNDLED_PREFIX + version.replaceAll("[^A-Za-z0-9._-]+", "_");
        return id.length() > 80 ? id.substring(0, 80) : id;
    }

    static void remove(Context c, String id) {
        if (id == null || id.isEmpty() || id.contains("/") || id.contains("\\") || id.equals(".") || id.equals("..")) return;
        File cache = pipelineCache(c, id);
        if (cache != null) {
            //noinspection ResultOfMethodCallIgnored
            cache.delete();
            //noinspection ResultOfMethodCallIgnored
            new File(cache.getPath().replaceFirst("\\.bin$", "-ahead.bin")).delete();
        }
        Backup.deleteTree(new File(root(c), id));
    }

    /** the driver's pipeline cache (noted in <id>/.pipeline_cache by the renderer), or null */
    static File pipelineCache(Context c, String id) {
        try {
            File note = new File(new File(root(c), id), ".pipeline_cache");
            if (!note.exists()) return null;
            File f = new File(new String(Files.readAllBytes(note.toPath()), StandardCharsets.UTF_8).trim());
            // only a file in the shader cache folder
            File dir = new File(c.getNoBackupFilesDir(), "shadercache"), parent = f.getParentFile();
            return parent != null && dir.getCanonicalPath().equals(parent.getCanonicalPath()) ? f : null;
        } catch (IOException e) {
            return null;
        }
    }

    /** Copies libadrenotools' hooks out of the APK (again after an update): false if that fails. */
    static boolean prepareHooks(Context c) {
        File dir = hookDir(c);
        File stamp = new File(dir, "apk");
        String apk = c.getApplicationInfo().sourceDir;
        String want = apk + " " + new File(apk).lastModified();
        try {
            if (stamp.exists() && new String(Files.readAllBytes(stamp.toPath()), StandardCharsets.UTF_8).equals(want)) return true;
            Backup.deleteTree(dir);
            if (!dir.mkdirs()) return false;
            try (ZipFile z = new ZipFile(apk)) {
                for (String lib : new String[] {"libhook_impl.so", "libmain_hook.so"}) {
                    ZipEntry e = z.getEntry("lib/arm64-v8a/" + lib);
                    if (e == null) return false;
                    try (InputStream in = z.getInputStream(e); OutputStream out = new FileOutputStream(new File(dir, lib))) {
                        byte[] buf = new byte[1 << 16];
                        for (int k; (k = in.read(buf)) > 0; ) out.write(buf, 0, k);
                    }
                }
            }
            Files.write(stamp.toPath(), want.getBytes(StandardCharsets.UTF_8));
            return true;
        } catch (IOException e) {
            return false;
        }
    }
}
