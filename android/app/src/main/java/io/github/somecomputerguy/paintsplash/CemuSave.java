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
import java.util.LinkedHashMap;
import java.util.List;
import java.util.Locale;
import java.util.Map;
import java.util.Set;
import java.util.regex.Pattern;

/** The game's save in a folder of the Cemu emulator (mlc01/usr/save/00050000/TITLE/user/ACCOUNT); the same rules as cemu_save.cpp */
final class CemuSave {
    static final int NOTHING = 0, SAVE = 1, OTHER_REGION = 2, DAMAGED = 3;
    private static final int DEPTH = 9, MOST_FOLDERS = 4000, SAVE_FILE = 16 << 20, PROGRESS = 716, SETUP = 12, SUM = 8;
    private static final Pattern NAME = Pattern.compile("(cf|pr|data\\d\\d)\\.bin"), TITLE = Pattern.compile("1[0-9a-f]{7}");
    private static final Set<String> SKIPPED = Set.of("title", "sys", "content", "code", "shadercache", "graphicpacks", "gameprofiles", "resources", "screenshots");

    /** a file or a folder of what was chosen */
    interface Node {
        /** the names of the folders down to this one, as far as they are known */
        List<String> path();
        String name();
        boolean folder();
        long changed();
        Uri uri();
        List<Node> children() throws IOException;
        InputStream open() throws IOException;
    }

    int seen = NOTHING;
    String title = "";
    final Map<String, Uri> user = new LinkedHashMap<>(), common = new LinkedHashMap<>();

    private static final class Place {
        final Node folder;
        final Place in;
        final List<String> path;
        List<Node> children;
        long changed;

        Place(Node folder, Place in, List<String> path) {
            this.folder = folder;
            this.in = in;
            this.path = path;
        }
    }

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

    static CemuSave look(Node top, String title) {
        List<String> path = top.path();
        List<Place> all = new ArrayList<>();
        ArrayDeque<Place> open = new ArrayDeque<>();
        open.add(new Place(top, null, path));
        for (int seen = 0; !open.isEmpty() && seen < MOST_FOLDERS; seen++) {
            Place at = open.poll();
            try {
                at.children = at.folder.children();
            } catch (IOException | RuntimeException e) {
                continue;
            }
            for (Node c : at.children) {
                String name = c.name();
                if (!c.folder()) {
                    if (!name.equals("data00.bin") || otherGame(at.path)) continue;
                    at.changed = c.changed();
                    all.add(at);
                } else if (at.path.size() - path.size() < DEPTH && !name.startsWith(".") && !SKIPPED.contains(name.toLowerCase(Locale.ROOT))) {
                    List<String> p = new ArrayList<>(at.path);
                    p.add(name);
                    open.add(new Place(c, at, p));
                }
            }
        }
        CemuSave found = new CemuSave();
        Place best = null;
        int rank = -1;
        for (Place p : all) {
            String t = titleOf(p.path);
            int r = t.isEmpty() ? 1 : t.equals(title) ? 2 : 0;
            if (r < rank || r == rank && p.changed <= best.changed) continue;
            best = p;
            rank = r;
            found.title = t;
        }
        if (best == null) return found;
        found.seen = rank == 0 ? OTHER_REGION : SAVE;
        if (rank == 0) return found;
        for (Node f : best.children)
            if (!f.folder() && NAME.matcher(f.name()).matches()) {
                byte[] b = read(f);
                if (b == null || !whole(f.name(), b)) found.seen = DAMAGED;
                found.user.put(f.name(), f.uri());
            }
        if (found.title.isEmpty() || best.in == null || best.in.children == null) return found;
        for (Node c : best.in.children) {
            if (!c.folder() || !c.name().equalsIgnoreCase("common")) continue;
            try {
                for (Node f : c.children()) {
                    if (f.folder()) continue;
                    if (read(f) == null) found.seen = DAMAGED;
                    found.common.put(f.name(), f.uri());
                }
            } catch (IOException | RuntimeException e) {
                found.seen = DAMAGED;
            }
        }
        return found;
    }

    static final class Folder implements Node {
        private final File file;

        Folder(File file) { this.file = file; }

        @Override public List<String> path() {
            List<String> l = new ArrayList<>();
            for (File f = file; f != null && !f.getName().isEmpty(); f = f.getParentFile()) l.add(0, f.getName());
            return l;
        }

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
            for (File f : in) if (!java.nio.file.Files.isSymbolicLink(f.toPath())) l.add(new Folder(f));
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
        @Override public List<String> path() { return new ArrayList<>(Arrays.asList(id.split("[/:]"))); }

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
