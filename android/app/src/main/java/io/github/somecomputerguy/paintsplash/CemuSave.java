package io.github.somecomputerguy.paintsplash;

import android.content.ContentResolver;
import android.net.Uri;
import android.provider.DocumentsContract;

import java.io.File;
import java.io.FileInputStream;
import java.io.IOException;
import java.io.InputStream;
import java.util.ArrayDeque;
import java.util.ArrayList;
import java.util.Arrays;
import java.util.Comparator;
import java.util.HashSet;
import java.util.LinkedHashMap;
import java.util.List;
import java.util.Locale;
import java.util.Map;
import java.util.Set;
import java.util.function.BooleanSupplier;
import java.util.regex.Pattern;

/** A save of the game in a folder of the Cemu emulator (mlc01/usr/save/00050000/TITLE/user/ACCOUNT); the same rules as cemu_save.cpp */
final class CemuSave {
    private static final int DEPTH = 16, MOST_FOLDERS = 4000, SAVE_FILE = 16 << 20, PROGRESS = 716, SETUP = 12, SUM = 8;
    private static final Pattern NAME = Pattern.compile("(cf|pr|data\\d\\d)\\.bin"), TITLE = Pattern.compile("1[0-9a-f]{7}"),
            ACCOUNT = Pattern.compile("8[0-9a-fA-F]{7}"), SKIPPED_START = Pattern.compile("(?!\\.local$|\\.var$)\\..*|save-kept-.*|save-before-import.*");
    private static final Set<String> SKIPPED = Set.of("title", "sys", "content", "code", "shadercache", "graphicpacks", "gameprofiles", "resources", "screenshots",
            "save-latest", "save-restored", "save-importing");
    private static final Set<String> ON_THE_WAY = Set.of(".local", "share", ".var", "app", "info.cemu.cemu", "data", "appdata", "roaming", "local", "library", "application support",
            "emulation", "saves", "cemu", "mlc01", "usr", "save", "00050000", "user");

    /** a file or a folder of what was chosen */
    interface Node {
        /** the names of the folders down to this one, as far as they are known */
        List<String> path();
        /** its place without links */
        String real();
        String name();
        boolean folder();
        long changed();
        Uri uri();
        List<Node> children() throws IOException;
        InputStream open() throws IOException;
    }

    /** the title is empty and the account null where they are not known */
    String title = "", account, folder;
    long saved;
    boolean whole = true;
    final Map<String, Uri> user = new LinkedHashMap<>(), common = new LinkedHashMap<>();

    static final class Found {
        /** those of the title first, then the newest first */
        final List<CemuSave> saves = new ArrayList<>();
        /** there were more folders than it looks into */
        boolean cutShort;
    }

    private static final class Place {
        final Node folder;
        final Place in;
        final List<String> path;
        List<Node> children;

        Place(Node folder, Place in, List<String> path) {
            this.folder = folder;
            this.in = in;
            this.path = path;
        }
    }

    private static List<String> parts(String path) { return Arrays.asList(path.split("[/:]")); }

    private static String titleIn(String folder) {
        for (String id : GameCheck.TITLE_IDS) if (folder.equalsIgnoreCase(id.substring(8))) return id;
        return "";
    }

    private static String titleOf(List<String> path) {
        for (int i = path.size() - 1; i >= 0; i--) if (!titleIn(path.get(i)).isEmpty()) return titleIn(path.get(i));
        return "";
    }

    private static boolean otherGame(List<String> path) {
        int n = path.size();
        if (n < 3 || !path.get(n - 2).equalsIgnoreCase("user")) return false;
        String title = path.get(n - 3).toLowerCase(Locale.ROOT);
        return TITLE.matcher(title).matches() && titleIn(title).isEmpty();
    }

    /** save/user, with the files right in it: so this app and the computer versions keep a save, Cemu has a folder for each account there */
    private static boolean ours(List<String> path) {
        int n = path.size();
        return n > 1 && path.get(n - 1).equalsIgnoreCase("user") && path.get(n - 2).equalsIgnoreCase("save");
    }

    /** the game ends data00.bin with the CRC-32 of what stands before it, as text */
    static boolean whole(String name, byte[] bytes) {
        if (name.equals("pr.bin")) return bytes.length == PROGRESS;
        if (name.equals("cf.bin")) return bytes.length == SETUP;
        String start = new String(bytes, 0, Math.min(bytes.length, 7), java.nio.charset.StandardCharsets.ISO_8859_1);
        if (!name.startsWith("data") || bytes.length <= SUM || !start.equals("<Header")) return false;
        java.util.zip.CRC32 sum = new java.util.zip.CRC32();
        sum.update(bytes, 0, bytes.length - SUM);
        try {
            return Long.parseLong(new String(bytes, bytes.length - SUM, SUM, java.nio.charset.StandardCharsets.ISO_8859_1), 16) == sum.getValue();
        } catch (NumberFormatException e) {
            return false;
        }
    }

    private static byte[] read(Node file) {
        try (InputStream in = file.open()) {
            byte[] b = in == null ? null : in.readNBytes(SAVE_FILE + 1);
            return b == null || b.length > SAVE_FILE ? null : b;
        } catch (IOException | RuntimeException e) {
            return null;
        }
    }

    static Found look(Node top, String title, BooleanSupplier stop) {
        List<String> path = top.path();
        Found found = new Found();
        Set<String> known = new HashSet<>();
        known.add(top.real());
        ArrayDeque<Place> open = new ArrayDeque<>();
        open.add(new Place(top, null, path));
        for (int seen = 0; !open.isEmpty() && seen < MOST_FOLDERS; seen++) {
            if (stop.getAsBoolean()) return new Found();
            Place at = open.poll();
            try {
                at.children = at.folder.children();
            } catch (IOException | RuntimeException e) {
                continue;
            }
            List<Place> first = new ArrayList<>();
            for (Node c : at.children) {
                String name = c.name(), small = name.toLowerCase(Locale.ROOT);
                if (!c.folder()) {
                    List<String> real = parts(at.folder.real());
                    if (name.equals("data00.bin") && !otherGame(at.path) && !otherGame(real) && !ours(real)) found.saves.add(save(at, c.changed()));
                    continue;
                }
                if (at.path.size() - path.size() >= DEPTH || SKIPPED.contains(small) || SKIPPED_START.matcher(small).matches() || !known.add(c.real())) continue;
                List<String> p = new ArrayList<>(at.path);
                p.add(name);
                Place in = new Place(c, at, p);
                if (ON_THE_WAY.contains(small) || ACCOUNT.matcher(small).matches() || !titleIn(small).isEmpty()) first.add(in);
                else open.add(in);
            }
            for (int i = first.size() - 1; i >= 0; i--) open.addFirst(first.get(i));
        }
        found.cutShort = !open.isEmpty();
        found.saves.sort(Comparator.comparingInt((CemuSave s) -> s.title.equals(title) ? 0 : s.title.isEmpty() ? 1 : 2).thenComparing(s -> -s.saved).thenComparing(s -> s.folder));
        return found;
    }

    private static CemuSave save(Place at, long changed) {
        CemuSave s = new CemuSave();
        List<String> real = parts(at.folder.real());
        s.saved = changed;
        s.folder = String.join("/", at.path);
        s.title = titleOf(at.path).isEmpty() ? titleOf(real) : titleOf(at.path);
        for (List<String> p : Arrays.asList(real, at.path))
            if (!p.isEmpty() && ACCOUNT.matcher(p.get(p.size() - 1)).matches()) s.account = p.get(p.size() - 1);
        for (Node f : at.children)
            if (!f.folder() && NAME.matcher(f.name()).matches()) {
                byte[] b = read(f);
                s.whole &= b != null && whole(f.name(), b);
                s.user.put(f.name(), f.uri());
            }
        if (s.title.isEmpty() || at.in == null || at.in.children == null) return s;
        for (Node c : at.in.children) {
            if (!c.folder() || !c.name().equalsIgnoreCase("common")) continue;
            try {
                for (Node f : c.children()) {
                    if (f.folder()) continue;
                    s.whole &= read(f) != null;
                    s.common.put(f.name(), f.uri());
                }
            } catch (IOException | RuntimeException e) {
                s.whole = false;
            }
        }
        return s;
    }

    static final class Folder implements Node {
        private final File file;
        private final String real;

        Folder(File file) { this(file, null); }

        private Folder(File file, String in) {
            this.file = file;
            String at = in + "/" + file.getName();
            if (in == null || java.nio.file.Files.isSymbolicLink(file.toPath()))
                try {
                    at = file.getCanonicalPath();
                } catch (IOException e) {
                    at = file.getAbsolutePath();
                }
            real = at;
        }

        @Override public List<String> path() {
            List<String> l = new ArrayList<>();
            for (File f = file; f != null && !f.getName().isEmpty(); f = f.getParentFile()) l.add(0, f.getName());
            return l;
        }

        @Override public String real() { return real; }
        @Override public String name() { return file.getName(); }
        @Override public boolean folder() { return file.isDirectory(); }
        @Override public long changed() { return file.lastModified(); }
        @Override public Uri uri() { return Uri.fromFile(file); }
        @Override public InputStream open() throws IOException { return new FileInputStream(file); }

        @Override
        public List<Node> children() throws IOException {
            File[] in = file.listFiles();
            if (in == null) throw new IOException("cannot read " + file);
            Arrays.sort(in);
            List<Node> l = new ArrayList<>();
            for (File f : in) l.add(new Folder(f, real));
            return l;
        }
    }

    static final class Document implements Node {
        private final ContentResolver cr;
        private final Uri tree;
        private final String id, name;
        private final boolean folder;
        private final long changed;

        Document(ContentResolver cr, Uri tree) { this(cr, tree, DocumentsContract.getTreeDocumentId(tree), "", true, 0); }

        private Document(ContentResolver cr, Uri tree, String id, String name, boolean folder, long changed) {
            this.cr = cr;
            this.tree = tree;
            this.id = id;
            this.name = name;
            this.folder = folder;
            this.changed = changed;
        }

        // the identity of a document of the device's storage is its path: primary:Cemu/mlc01
        @Override public List<String> path() { return new ArrayList<>(parts(id)); }

        @Override public String real() { return id; }
        @Override public String name() { return name; }
        @Override public boolean folder() { return folder; }
        @Override public long changed() { return changed; }
        @Override public Uri uri() { return DocumentsContract.buildDocumentUriUsingTree(tree, id); }
        @Override public InputStream open() throws IOException { return cr.openInputStream(uri()); }

        @Override
        public List<Node> children() throws IOException {
            String[] what = {DocumentsContract.Document.COLUMN_DOCUMENT_ID, DocumentsContract.Document.COLUMN_DISPLAY_NAME,
                    DocumentsContract.Document.COLUMN_MIME_TYPE, DocumentsContract.Document.COLUMN_LAST_MODIFIED};
            List<Node> l = new ArrayList<>();
            try (android.database.Cursor c = cr.query(DocumentsContract.buildChildDocumentsUriUsingTree(tree, id), what, null, null, null)) {
                if (c == null) throw new IOException("cannot read " + id);
                while (c.moveToNext())
                    if (c.getString(0) != null && c.getString(1) != null)
                        l.add(new Document(cr, tree, c.getString(0), c.getString(1), DocumentsContract.Document.MIME_TYPE_DIR.equals(c.getString(2)), c.getLong(3)));
            }
            return l;
        }
    }
}
