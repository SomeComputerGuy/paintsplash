package io.github.somecomputerguy.paintsplash;

import android.content.SharedPreferences;
import android.widget.Toast;

import org.json.JSONArray;
import org.json.JSONObject;

import java.io.ByteArrayOutputStream;
import java.io.File;
import java.io.FileOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.io.OutputStream;
import java.net.HttpURLConnection;
import java.net.URL;
import java.nio.charset.StandardCharsets;
import java.util.ArrayList;
import java.util.List;
import java.util.TreeSet;
import java.util.Enumeration;
import java.util.zip.ZipEntry;
import java.util.zip.ZipFile;
import java.nio.file.Files;
import java.nio.file.StandardCopyOption;
import java.util.function.IntConsumer;

final class GraphicPacks {
    private static final String LATEST = "https://api.github.com/repos/cemu-project/cemu_graphic_packs/releases/latest";
    private static final String ASKED = "graphic_packs_asked";
    static final String VERSION = "graphic_packs_version";
    private static final String FOLDERS = "graphic_packs_folders";

    private GraphicPacks() {}

    static boolean offer(MainActivity a, Runnable then) {
        if (a.prefs.getBoolean(ASKED, false)) return false;
        new GameDialog(a).title(R.string.packs_dl_title).message(R.string.packs_dl_text).cancelable(false)
                .button(R.string.st_no, () -> {
                    a.prefs.edit().putBoolean(ASKED, true).apply();
                    if (then != null) then.run();
                })
                .button(R.string.st_yes, () -> {
                    a.prefs.edit().putBoolean(ASKED, true).apply();
                    downloadNow(a, then);
                }).show();
        return true;
    }

    static void downloadNow(MainActivity a, Runnable done) {
        a.withProgressLines(a.getString(R.string.packs_dl_title), p -> {
            int n;
            try {
                n = fetchAndInstall(a, p);
            } catch (Exception e) {
                throw new RuntimeException(e.getMessage());
            }
            return n < 0 ? "" : String.valueOf(n);
        }, res -> {
            if (res.startsWith("!"))
                Toast.makeText(a, a.getString(R.string.packs_dl_error, res.substring(1)), Toast.LENGTH_LONG).show();
            else if (res.isEmpty())
                Toast.makeText(a, a.getString(R.string.packs_dl_uptodate, a.prefs.getString(VERSION, "")), Toast.LENGTH_LONG).show();
            else {
                int n = Integer.parseInt(res);
                Toast.makeText(a, a.getString(R.string.packs_dl_installed, n, a.prefs.getString(VERSION, "")), Toast.LENGTH_LONG).show();
            }
            if (done != null) done.run();
        });
    }

    private static int fetchAndInstall(MainActivity a, ModPacks.Progress progress) throws Exception {
        SharedPreferences prefs = a.prefs;
        File base = a.baseDir();
        String[] release = latestRelease();
        String stored = prefs.getString(FOLDERS, "");
        if (release[0].equalsIgnoreCase(prefs.getString(VERSION, ""))) {
            if (stored.isEmpty()) return -1;
            List<String> present = ModPacks.list(base);
            for (String f : stored.split(",")) if (present.contains(f)) return -1;
        }
        File zip = new File(base, "graphicpacks.zip");
        try {
            download(release[1], zip, pct -> {
                progress.at(a.getString(R.string.packs_dl_downloading, pct));
            });
            File packs = ModPacks.dir(base);
            File stage = new File(packs, ".download");
            try {
                ModPacks.deleteTree(stage);
                stage.mkdirs();
                List<String> installed = PackZip.extract(zip, stage);
                if (installed.isEmpty()) throw new IOException("no Color Splash graphic packs in the download");
                for (String folder : installed) ModPacks.install(packs, new File(stage, folder), folder, null);
                if (!stored.isEmpty()) for (String f : stored.split(",")) if (!installed.contains(f)) ModPacks.delete(base, prefs, f);
                prefs.edit().putString(VERSION, release[0]).putString(FOLDERS, String.join(",", installed)).commit();
                ModPacks.writeEnabled(base, prefs);
                return installed.size();
            } finally {
                ModPacks.deleteTree(stage);
            }
        } finally {
            zip.delete();
        }
    }

    private static String[] latestRelease() throws Exception {
        HttpURLConnection c = open(LATEST);
        try {
            if (c.getResponseCode() != HttpURLConnection.HTTP_OK)
                throw new IOException("HTTP " + c.getResponseCode());
            ByteArrayOutputStream out = new ByteArrayOutputStream();
            try (InputStream in = c.getInputStream()) {
                byte[] buf = new byte[16384];
                int read;
                while ((read = in.read(buf)) > 0) out.write(buf, 0, read);
            }
            JSONObject json = new JSONObject(new String(out.toByteArray(), StandardCharsets.UTF_8));
            String name = json.optString("name");
            JSONArray assets = json.optJSONArray("assets");
            String url = "";
            if (assets != null && assets.length() > 0) {
                JSONObject asset = assets.optJSONObject(0);
                if (asset != null) url = asset.optString("browser_download_url");
            }
            if (name.isEmpty() || url.isEmpty()) throw new IOException("no zip asset in the latest release");
            return new String[]{name, url};
        } finally {
            c.disconnect();
        }
    }

    private static void download(String url, File dest, IntConsumer percent) throws IOException {
        HttpURLConnection c = open(url);
        try {
            if (c.getResponseCode() != HttpURLConnection.HTTP_OK)
                throw new IOException("HTTP " + c.getResponseCode());
            long total = c.getContentLengthLong();
            long done = 0;
            try (InputStream in = c.getInputStream(); OutputStream out = new FileOutputStream(dest)) {
                byte[] buf = new byte[65536];
                int read;
                while ((read = in.read(buf)) > 0) {
                    out.write(buf, 0, read);
                    done += read;
                    if (total > 0) percent.accept((int) (done * 100 / total));
                }
            }
            if (total > 0 && done != total) throw new IOException("truncated download");
        } finally {
            c.disconnect();
        }
    }

    private static HttpURLConnection open(String url) throws IOException {
        HttpURLConnection c = (HttpURLConnection) new URL(url).openConnection();
        c.setConnectTimeout(15000);
        c.setReadTimeout(30000);
        c.setRequestProperty("User-Agent", "PaintSplash");
        return c;
    }

    static final class PackZip {
        private static final int MAX_ENTRY = 128 * 1024 * 1024;

        private PackZip() {}

        static boolean isPackFolder(String segment) {
            String s = segment.toLowerCase(java.util.Locale.ROOT);
            return s.startsWith("colorsplash_") && !s.equals("colorsplash_improveperformance");
        }

        static List<String> extract(File zipFile, File staging) throws IOException {
            TreeSet<String> packs = new TreeSet<>(String.CASE_INSENSITIVE_ORDER);
            java.util.HashMap<String, String> seen = new java.util.HashMap<>();
            byte[] buf = new byte[65536];
            try (ZipFile zin = new ZipFile(zipFile)) {
                Enumeration<? extends ZipEntry> entries = zin.entries();
                while (entries.hasMoreElements()) {
                    ZipEntry entry = entries.nextElement();
                    String name = entry.getName().replace('\\', '/');
                    if (name.contains("../")) continue;
                    String[] seg = name.split("/");
                    int at = -1;
                    for (int i = 0; i < seg.length; i++) {
                        if (isPackFolder(seg[i])) {
                            at = i;
                            break;
                        }
                    }
                    if (at < 0) continue;
                    String packKey = seg[at].toLowerCase(java.util.Locale.ROOT);
                    String packName = seen.get(packKey);
                    if (packName == null) { packName = seg[at]; seen.put(packKey, packName); }
                    File dest = staging;
                    String last = "";
                    int depth = 0;
                    boolean bad = false;
                    for (int i = at; i < seg.length; i++) {
                        if (seg[i].isEmpty() || seg[i].equals(".")) continue;
                        if (seg[i].equals("..")) {
                            bad = true;
                            break;
                        }
                        dest = new File(dest, i == at ? packName : seg[i]);
                        last = seg[i];
                        depth++;
                    }
                    if (bad) continue;
                    if (entry.isDirectory()) {
                        dest.mkdirs();
                        continue;
                    }
                    if (entry.getSize() == 0) continue;
                    if (entry.getSize() > MAX_ENTRY) continue;
                    File parent = dest.getParentFile();
                    if (parent != null) parent.mkdirs();
                    File part = new File(parent, dest.getName() + ".part");
                    long written = 0;
                    boolean failed = false;
                    java.util.zip.CRC32 crc = new java.util.zip.CRC32();
                    try (InputStream in = zin.getInputStream(entry); OutputStream out = new FileOutputStream(part)) {
                        int read;
                        while ((read = in.read(buf)) > 0) {
                            written += read;
                            if (written > MAX_ENTRY) {
                                failed = true;
                                break;
                            }
                            crc.update(buf, 0, read);
                            out.write(buf, 0, read);
                        }
                    } catch (IOException e) {
                        failed = true;
                    }
                    if (entry.getCrc() >= 0 && entry.getCrc() != crc.getValue()) failed = true;
                    if (failed) {
                        part.delete();
                        continue;
                    }
                    try {
                        Files.move(part.toPath(), dest.toPath(), StandardCopyOption.REPLACE_EXISTING);
                    } catch (IOException e) {
                        part.delete();
                        continue;
                    }
                    if (written > 0 && depth == 2 && last.equals("rules.txt")) packs.add(packName);
                }
            }
            return new ArrayList<>(packs);
        }
    }
}
