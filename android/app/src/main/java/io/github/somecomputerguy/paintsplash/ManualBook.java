package io.github.somecomputerguy.paintsplash;

import java.io.ByteArrayInputStream;
import java.io.ByteArrayOutputStream;
import java.io.File;
import java.io.IOException;
import java.io.RandomAccessFile;
import java.nio.ByteBuffer;
import java.nio.charset.StandardCharsets;
import java.util.HashMap;
import java.util.Map;
import java.util.zip.ZipEntry;
import java.util.zip.ZipInputStream;

/** The electronic manual in the player's game copy (meta/Manual.bfma: a SARC archive with an EPUB per language). */
final class ManualBook {
    private static final String LINK = ":manual:";
    private static final int MAX_TABLE = 1 << 20, MAX_BOOK = 64 << 20;

    private final Map<String, byte[]> files = new HashMap<>();

    private ManualBook() {}

    /** the page a link of the game's names (":manual:OEBPS/index.html"), null for another kind of address */
    static String page(String link) { return link.startsWith(LINK) ? link.substring(LINK.length()) : null; }

    /** the book in `language`, else in English, else the first one */
    static ManualBook open(File archive, String language) throws IOException {
        try (RandomAccessFile f = new RandomAccessFile(archive, "r")) {
            byte[] head = new byte[0x20];
            f.readFully(head);
            ByteBuffer h = ByteBuffer.wrap(head);
            int data = h.getInt(0x0C), count = h.getShort(0x1A) & 0xFFFF, names = 0x20 + count * 16 + 8;
            if (h.getInt(0) != 0x53415243 || data < names || data > MAX_TABLE) throw new IOException("not a SARC archive");
            byte[] table = new byte[data];
            f.seek(0);
            f.readFully(table);
            ByteBuffer t = ByteBuffer.wrap(table);
            int best = -1, rank = 0;
            for (int i = 0; i < count; i++) {
                int node = 0x20 + i * 16;
                String name = text(table, names + (t.getInt(node + 4) & 0xFFFFFF) * 4);
                int r = !name.endsWith(".epub") ? 0 : name.contains("_" + language + "_") ? 3 : name.contains("_en_") ? 2 : 1;
                if (r > rank) {
                    rank = r;
                    best = node;
                }
            }
            if (best < 0) throw new IOException("no book in the archive");
            long from = (long) data + t.getInt(best + 8), to = (long) data + t.getInt(best + 12);
            if (from < data || to < from || to > f.length() || to - from > MAX_BOOK) throw new IOException("damaged archive");
            byte[] epub = new byte[(int) (to - from)];
            f.seek(from);
            f.readFully(epub);
            return unpack(epub);
        }
    }

    private static String text(byte[] b, int at) throws IOException {
        int end = at;
        while (end < b.length && b[end] != 0) end++;
        if (end >= b.length) throw new IOException("damaged archive");
        return new String(b, at, end - at, StandardCharsets.UTF_8);
    }

    private static byte[] read(ZipInputStream z, int most) throws IOException {
        ByteArrayOutputStream out = new ByteArrayOutputStream();
        byte[] part = new byte[1 << 16];
        for (int n; out.size() < most && (n = z.read(part, 0, Math.min(part.length, most - out.size()))) > 0;) out.write(part, 0, n);
        return out.toByteArray();
    }

    private static ManualBook unpack(byte[] epub) throws IOException {
        ManualBook book = new ManualBook();
        int room = MAX_BOOK;
        try (ZipInputStream z = new ZipInputStream(new ByteArrayInputStream(epub))) {
            for (ZipEntry e; (e = z.getNextEntry()) != null;) {
                if (e.isDirectory()) continue;
                byte[] b = read(z, room + 1);
                if (b.length > room) throw new IOException("the book is too large");
                room -= b.length;
                book.files.put(e.getName(), b);
            }
        }
        if (book.files.isEmpty()) throw new IOException("the book is empty");
        return book;
    }

    /** a file of the book, null if it has none of that name */
    byte[] get(String path) { return files.get(path); }

    static String type(String path) {
        return switch (path.substring(path.lastIndexOf('.') + 1)) {
            case "html" -> "text/html";
            case "css" -> "text/css";
            case "js" -> "text/javascript";
            case "png" -> "image/png";
            case "jpg" -> "image/jpeg";
            case "gif" -> "image/gif";
            default -> "application/octet-stream";
        };
    }
}
