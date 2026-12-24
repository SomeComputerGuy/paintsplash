package io.github.somecomputerguy.paintsplash;

import android.content.ContentResolver;
import android.content.SharedPreferences;
import android.net.Uri;

import java.io.File;
import java.io.FileOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.io.OutputStream;
import java.nio.charset.StandardCharsets;
import java.util.ArrayList;
import java.util.Arrays;
import java.util.LinkedHashMap;
import java.util.List;
import java.util.Map;

final class ModPacks {
    private ModPacks() {}

    static File dir(File base) { return new File(base, "packs"); }

    static List<String> list(File base) {
        List<String> out = new ArrayList<>();
        File[] fs = dir(base).listFiles();
        if (fs == null) return out;
        for (File f : fs)
            if (f.isDirectory() && new File(f, "rules.txt").isFile()) out.add(f.getName());
        out.sort(String.CASE_INSENSITIVE_ORDER);
        return out;
    }

    static final class Info {
        String name = "", path = "", description = "";
        int groups, groupsOther, contentFiles, contentAdded, shaders, textureRules;
        String versions;
        final List<String> added = new ArrayList<>();
        boolean hasPatches;
        final List<String[]> categories = new ArrayList<>();
        final List<String> notes = new ArrayList<>(), unsupported = new ArrayList<>();

        String summary(android.content.Context c) {
            String files = contentFiles > 0 ? c.getResources().getQuantityString(R.plurals.packs_content, contentFiles, contentFiles) : null;
            if (textureRules > 0) {
                String tr = c.getResources().getQuantityString(R.plurals.packs_texture_rules, textureRules, textureRules);
                files = files == null ? tr : files + "; " + tr;
            }
            if (shaders > 0) {
                String sh = c.getResources().getQuantityString(R.plurals.packs_shaders, shaders, shaders);
                files = files == null ? sh : files + "; " + sh;
            }
            if (hasPatches && groups > 0) return c.getString(R.string.packs_applies) + (files != null ? "; " + files : "");
            if (files != null) return files;
            if (hasPatches && groupsOther > 0) return c.getString(R.string.packs_other_version);
            if (!notes.isEmpty()) return c.getString(R.string.packs_error, notes.get(0));
            if (!unsupported.isEmpty()) return c.getString(R.string.packs_unsupported, String.join(", ", unsupported));
            return c.getString(R.string.packs_nothing);
        }
    }

    static Info describe(android.content.Context c, File base, String gameDir, SharedPreferences prefs, String folder) {
        Info info = new Info();
        String d = Native.packDescribe(new File(dir(base), folder).getAbsolutePath(), prefs.getString(selKey(folder), ""), gameDir);
        for (String line : d.split("\n")) {
            String[] f = line.split("\t", -1);
            if (f.length < 2) continue;
            switch (f[0]) {
                case "name": info.name = f[1]; break;
                case "path": info.path = f[1]; break;
                case "description": info.description = f[1].replace("|", "\n"); break;
                case "category": if (f.length >= 4) info.categories.add(Arrays.copyOfRange(f, 1, f.length)); break;
                case "patches":
                    info.hasPatches = true;
                    info.groups = Integer.parseInt(f[1]);
                    info.groupsOther = f.length > 2 ? Integer.parseInt(f[2]) : 0;
                    break;
                case "content":
                    info.contentFiles = Integer.parseInt(f[1]);
                    info.contentAdded = f.length > 2 ? Integer.parseInt(f[2]) : 0;
                    break;
                case "added": info.added.add(f[1]); break;
                case "shaders": info.shaders = Integer.parseInt(f[1]); break;
                case "texrules": info.textureRules = Integer.parseInt(f[1]); break;
                case "versions": info.versions = f[1]; break;
                case "note": info.notes.add(f[1]); break;
                case "unsupported": info.unsupported.add(unsupported(c, f[1])); break;
                default: break;
            }
        }
        if (info.name.isEmpty()) info.name = folder;
        return info;
    }

    private static String unsupported(android.content.Context c, String what) {
        switch (what) {
            case "aoc": return c.getString(R.string.packs_no_dlc);
            case "geometry shaders": return c.getString(R.string.packs_no_geometry);
            case "OpenGL shaders": return c.getString(R.string.packs_no_opengl);
            case "texture sizes": return c.getString(R.string.packs_no_texture_sizes);
            default: return what;
        }
    }

    static void select(SharedPreferences prefs, String folder, String category, String preset) {
        String key = selKey(folder);
        Map<String, String> sel = new LinkedHashMap<>();
        for (String line : prefs.getString(key, "").split("\n")) {
            String[] f = line.split("\t", -1);
            if (f.length >= 2) sel.put(f[0], f[1]);
        }
        sel.put(category, preset);
        StringBuilder b = new StringBuilder();
        for (Map.Entry<String, String> e : sel.entrySet()) b.append(e.getKey()).append('\t').append(e.getValue()).append('\n');
        prefs.edit().putString(key, b.toString()).commit();
    }

    private static String onKey(String folder) { return "pack_on_" + folder; }

    private static String selKey(String folder) { return "pack_sel_" + folder; }

    private static final String ORDER_KEY = "pack_order";

    static boolean isOn(SharedPreferences prefs, String folder) { return prefs.getBoolean(onKey(folder), false); }

    static List<String> order(File base, SharedPreferences prefs) {
        List<String> on = new ArrayList<>(), out = new ArrayList<>();
        for (String f : list(base)) if (prefs.getBoolean(onKey(f), false)) on.add(f);
        for (String f : prefs.getString(ORDER_KEY, "").split("\n"))
            if (on.remove(f)) out.add(f);
        out.addAll(on);
        return out;
    }

    static List<String> loading(File base, SharedPreferences prefs) {
        List<String> out = new ArrayList<>();
        for (String f : order(base, prefs)) out.add(f + "\n" + prefs.getString(selKey(f), "") + "\n" + new File(dir(base), f).lastModified());
        return out;
    }

    static List<String> codePacks(android.content.Context c, File base, String gameDir, SharedPreferences prefs, List<String> loading) {
        List<String> out = new ArrayList<>();
        for (String p : loading) {
            String folder = p.substring(0, p.indexOf('\n'));
            if (!new File(dir(base), folder).exists() || describe(c, base, gameDir, prefs, folder).groups > 0) out.add(p.substring(0, p.lastIndexOf('\n')));
        }
        return out;
    }

    static void setOrder(SharedPreferences prefs, List<String> folders) {
        prefs.edit().putString(ORDER_KEY, String.join("\n", folders)).commit();
    }

    static void setOn(File base, SharedPreferences prefs, String folder, boolean on) {
        List<String> o = order(base, prefs);
        o.remove(folder);
        if (on) o.add(folder);
        prefs.edit().putBoolean(onKey(folder), on).commit();
        setOrder(prefs, o);
        writeEnabled(base, prefs);
    }

    static java.util.Set<String> contentFiles(File base, String folder) {
        List<String> all = new ArrayList<>();
        File[] kids = new File(dir(base), folder).listFiles();
        if (kids != null)
            for (File k : kids)
                if (k.isDirectory() && k.getName().equalsIgnoreCase("content")) listFiles(k, "", all);
        java.util.Set<String> out = new java.util.HashSet<>();
        for (String f : all) out.add(f.toLowerCase(java.util.Locale.ROOT));
        return out;
    }

    private static final String ENABLED_HEADER = "# written by the app: enabled mod packs (in their loading order: the last wins) and their presets\n";

    private static String enabledText(File base, SharedPreferences prefs) {
        StringBuilder b = new StringBuilder(ENABLED_HEADER);
        for (String folder : order(base, prefs)) {
            b.append("pack\t").append(folder).append('\n');
            for (String line : prefs.getString(selKey(folder), "").split("\n")) {
                String[] f = line.split("\t", -1);
                if (f.length >= 2) b.append("preset\t").append(folder).append('\t').append(f[0]).append('\t').append(f[1]).append('\n');
            }
        }
        return b.toString();
    }

    static void writeEnabled(File base, SharedPreferences prefs) { write(base, enabledText(base, prefs)); }

    static void writeNone(File base) { write(base, ENABLED_HEADER); }

    private static void write(File base, String text) {
        File d = dir(base);
        d.mkdirs();
        try (OutputStream out = new FileOutputStream(new File(d, "enabled.txt"))) {
            out.write(text.getBytes(StandardCharsets.UTF_8));
        } catch (IOException ignored) {
        }
    }

    static void dropSeededWorkarounds(File base, SharedPreferences prefs) {
        if (!prefs.getBoolean("cs_packs_seeded", false)) return;
        SharedPreferences.Editor e = prefs.edit().remove("cs_packs_seeded");
        for (String f : new String[] {"ColorSplash_GreenCharactersTint", "ColorSplash_InvisibleCharactersCutoutMode"}) e.remove(onKey(f));
        e.commit();
        writeEnabled(base, prefs);
    }

    static int countOn(File base, SharedPreferences prefs) {
        int n = 0;
        for (String folder : list(base)) if (isOn(prefs, folder)) n++;
        return n;
    }

    static void delete(File base, SharedPreferences prefs, String folder) {
        deleteTree(new File(dir(base), folder));
        SharedPreferences.Editor e = prefs.edit();
        e.remove(onKey(folder)).remove(selKey(folder));
        e.commit();
        writeEnabled(base, prefs);
    }

    static void deleteTree(File f) {
        File[] kids = f.listFiles();
        if (kids != null)
            for (File k : kids) deleteTree(k);
        f.delete();
    }

    interface Progress {
        void at(String text);
    }

    static List<String> importArchive(android.content.Context ctx, File base, String gameDir, ContentResolver cr, Uri uri, String name)
            throws IOException {
        return importArchive(ctx, base, gameDir, cr, uri, name, null);
    }

    static List<String> importArchive(android.content.Context ctx, File base, String gameDir, ContentResolver cr, Uri uri, String name,
                                      Progress progress) throws IOException {
        File packs = dir(base), stage = new File(packs, ".import");
        deleteTree(stage);
        stage.mkdirs();
        String base0 = clean(name.replaceAll("(?i)\\.(zip|rar|7z)$", ""));
        List<String> out = new ArrayList<>();
        try {
            try (android.os.ParcelFileDescriptor pfd = cr.openFileDescriptor(uri, "r")) {
                if (pfd == null) throw new IOException(ctx.getString(R.string.packs_unreadable));
                String err = Native.extractModArchive(pfd.getFd(), stage.getAbsolutePath());
                if (err != null) {
                    android.util.Log.w("paintsplash", "mod archive: " + err);
                    throw new IOException(ctx.getString(R.string.packs_unreadable));
                }
            }
            List<File> rules = new ArrayList<>(), contents = new ArrayList<>();
            find(stage, rules, contents);
            if (!rules.isEmpty()) {
                rules.sort((x, y) -> y.getAbsolutePath().length() - x.getAbsolutePath().length());
                for (File r : rules) out.add(install(ctx, packs, r, r == stage ? base0 : clean(r.getName()), null));
            } else if (!contents.isEmpty()) {
                for (File c : contents) {
                    File root = c.getParentFile();
                    String n = root.equals(stage) ? base0 : clean(root.getName());
                    out.add(install(ctx, packs, root, n, rulesText(n, name)));
                }
            } else {
                File root = new File(stage, ".matched");
                int placed = placeByGameFiles(stage, new File(gameDir, "content"), new File(root, "content"));
                if (placed == 0) throw new IOException(ctx.getString(R.string.packs_no_mod));
                out.add(install(ctx, packs, root, base0, rulesText(base0, name)));
            }
        } finally {
            deleteTree(stage);
        }
        return out;
    }

    private static String clean(String n) {
        n = n.replaceAll("[^A-Za-z0-9._ -]", "_").trim();
        return n.isEmpty() || n.startsWith(".") ? "pack" + n : n;
    }

    private static String rulesText(String packName, String archiveName) {
        return "[Definition]\ntitleIds = " + String.join(",", GameCheck.TITLE_IDS) + "\nname = \"" + packName.replace("\"", "'")
                + "\"\ndescription = Game files from " + archiveName.replace("\n", " ") + "\nversion = 6\n";
    }

    private static void find(File d, List<File> rules, List<File> contents) {
        File[] kids = d.listFiles();
        if (kids == null) return;
        boolean hasRules = false;
        for (File k : kids)
            if (k.isFile() && k.getName().equalsIgnoreCase("rules.txt")) hasRules = true;
        if (hasRules) rules.add(d);
        for (File k : kids) {
            if (!k.isDirectory()) continue;
            if (!hasRules && k.getName().equalsIgnoreCase("content")) contents.add(k);
            else find(k, rules, contents);
        }
    }

    static String install(android.content.Context ctx, File packs, File root, String name, String rules) throws IOException {
        File dest = new File(packs, name);
        deleteTree(dest);
        if (!root.renameTo(dest)) throw new IOException(ctx.getString(R.string.files_not_written));
        if (rules != null)
            try (OutputStream o = new FileOutputStream(new File(dest, "rules.txt"))) {
                o.write(rules.getBytes(StandardCharsets.UTF_8));
            }
        return name;
    }

    private static void listFiles(File d, String rel, List<String> out) {
        File[] kids = d.listFiles();
        if (kids == null) return;
        for (File k : kids) {
            String r = rel.isEmpty() ? k.getName() : rel + "/" + k.getName();
            if (k.isDirectory()) listFiles(k, r, out);
            else out.add(r);
        }
    }

    private static int placeByGameFiles(File from, File gameContent, File to) {
        List<String> game = new ArrayList<>(), files = new ArrayList<>();
        listFiles(gameContent, "", game);
        listFiles(from, "", files);
        Map<String, List<String>> byName = new java.util.HashMap<>();
        for (String g : game) {
            String n = g.substring(g.lastIndexOf('/') + 1).toLowerCase(java.util.Locale.ROOT);
            byName.computeIfAbsent(n, k -> new ArrayList<>()).add(g);
        }
        int placed = 0;
        for (String f : files) {
            String lf = f.toLowerCase(java.util.Locale.ROOT);
            List<String> same = byName.get(lf.substring(lf.lastIndexOf('/') + 1));
            if (same == null) continue;
            String match = null;
            for (String suffix = lf; match == null; ) {
                List<String> hits = new ArrayList<>();
                for (String g : same) {
                    String lg = g.toLowerCase(java.util.Locale.ROOT);
                    if (lg.equals(suffix) || lg.endsWith("/" + suffix)) hits.add(g);
                }
                if (hits.size() == 1) match = hits.get(0);
                else if (hits.size() > 1) break;
                int cut = suffix.indexOf('/');
                if (match == null && cut < 0) break;
                if (match == null) suffix = suffix.substring(cut + 1);
            }
            if (match == null) continue;
            File dest = new File(to, match);
            dest.getParentFile().mkdirs();
            if (new File(from, f).renameTo(dest)) placed++;
        }
        return placed;
    }
}
