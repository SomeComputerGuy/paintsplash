package io.github.somecomputerguy.paintsplash;

import java.io.Closeable;
import java.io.FilterInputStream;
import java.io.IOException;
import java.io.InputStream;
import java.nio.ByteBuffer;
import java.nio.ByteOrder;
import java.util.HashSet;
import java.util.Set;
import java.util.zip.ZipEntry;
import java.util.zip.ZipInputStream;

final class BackupZip implements Closeable {
    static final class Damaged extends IOException {
        Damaged(String why) { super(why); }
    }

    static final int MAX_ENTRIES = 2048;

    private static final class Tail extends FilterInputStream {
        private final byte[] last = new byte[22 + 0xFFFF];
        private long count;

        Tail(InputStream in) { super(in); }

        @Override public int read() throws IOException {
            byte[] one = new byte[1];
            return read(one, 0, 1) < 0 ? -1 : one[0] & 0xFF;
        }

        @Override public int read(byte[] b, int off, int len) throws IOException {
            int n = super.read(b, off, len);
            for (int i = Math.max(0, n - last.length); i < n; i++) last[(int) ((count + i) % last.length)] = b[off + i];
            if (n > 0) count += n;
            return n;
        }

        byte[] end() {
            byte[] b = new byte[(int) Math.min(count, last.length)];
            for (int i = 0; i < b.length; i++) b[i] = last[(int) ((count - b.length + i) % last.length)];
            return b;
        }
    }

    private final Tail file;
    private final ZipInputStream zip;
    private final Set<String> names = new HashSet<>();
    private final long max;
    private long unpacked;

    BackupZip(InputStream in, long max) {
        file = new Tail(in);
        zip = new ZipInputStream(file);
        this.max = max;
    }

    ZipEntry next() throws IOException {
        byte[] skip = new byte[64 * 1024];
        if (!names.isEmpty()) while (data.read(skip) > 0) { }
        ZipEntry e = zip.getNextEntry();
        if (e == null) {
            while (file.read(skip, 0, skip.length) > 0) { }
            if (!whole(file.end(), file.count, names.size())) throw new Damaged("the backup zip is cut off");
            return null;
        }
        if (!names.add(e.getName().toLowerCase(java.util.Locale.ROOT))) throw new Damaged("the backup zip has two entries " + e.getName());
        if (names.size() > MAX_ENTRIES) throw new Damaged("too many entries in the backup zip");
        return e;
    }

    final InputStream data = new InputStream() {
        @Override public int read() throws IOException {
            byte[] one = new byte[1];
            return read(one, 0, 1) < 0 ? -1 : one[0] & 0xFF;
        }

        @Override public int read(byte[] b, int off, int len) throws IOException {
            int n = zip.read(b, off, len);
            if (n > 0 && (unpacked += n) > max) throw new Damaged("the backup zip is too large");
            return n;
        }
    };

    boolean has(String name) { return names.contains(name.toLowerCase(java.util.Locale.ROOT)); }

    private static boolean whole(byte[] end, long size, int entries) {
        ByteBuffer b = ByteBuffer.wrap(end).order(ByteOrder.LITTLE_ENDIAN);
        for (int at = end.length - 22; at >= 0; at--) {
            if (b.getInt(at) != 0x06054B50 || at + 22 + (b.getShort(at + 20) & 0xFFFF) != end.length) continue;
            int count = b.getShort(at + 10) & 0xFFFF;
            long length = b.getInt(at + 12) & 0xFFFFFFFFL, start = b.getInt(at + 16) & 0xFFFFFFFFL;
            boolean zip64 = count == 0xFFFF || length == 0xFFFFFFFFL || start == 0xFFFFFFFFL;
            return zip64 || count == entries && start + length == size - end.length + at;
        }
        return false;
    }

    @Override public void close() throws IOException { zip.close(); }
}
