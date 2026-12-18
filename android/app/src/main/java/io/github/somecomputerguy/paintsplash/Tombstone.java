package io.github.somecomputerguy.paintsplash;

import java.nio.charset.StandardCharsets;
import java.util.ArrayList;
import java.util.List;

final class Tombstone {
    private Tombstone() {}

    private static final class Reader {
        final byte[] b;
        int p;
        final int end;
        int field, wire;

        Reader(byte[] b, int from, int to) {
            this.b = b;
            p = from;
            end = to;
        }

        long varint() {
            long v = 0;
            for (int shift = 0; shift < 64; shift += 7) {
                if (p >= end) throw new IllegalArgumentException("cut off");
                int x = b[p++] & 0xFF;
                v |= (long) (x & 0x7F) << shift;
                if (x < 0x80) return v;
            }
            throw new IllegalArgumentException("varint");
        }

        boolean next() {
            if (p >= end) return false;
            long tag = varint();
            field = (int) (tag >>> 3);
            wire = (int) (tag & 7);
            return true;
        }

        Reader sub() {
            long n = varint();
            if (n < 0 || n > end - p) throw new IllegalArgumentException("length");
            Reader r = new Reader(b, p, p + (int) n);
            p += (int) n;
            return r;
        }

        String string() { Reader r = sub(); return new String(b, r.p, r.end - r.p, StandardCharsets.UTF_8); }

        long number() {
            if (wire == 0) return varint();
            skip();
            return 0;
        }

        void skip() {
            switch (wire) {
                case 0: varint(); break;
                case 1: p += 8; break;
                case 2: sub(); break;
                case 5: p += 4; break;
                default: throw new IllegalArgumentException("wire type " + wire);
            }
            if (p > end) throw new IllegalArgumentException("cut off");
        }
    }

    private static final class ThreadInfo {
        long id;
        String name = "";
        final List<String> frames = new ArrayList<>();
    }

    static String text(byte[] proto) {
        StringBuilder s = new StringBuilder();
        List<ThreadInfo> threads = new ArrayList<>();
        long tid = -1;
        try {
            Reader r = new Reader(proto, 0, proto.length);
            while (r.next()) {
                if (r.field == 6 && r.wire == 0) tid = r.varint();
                else if (r.field == 10 && r.wire == 2) s.append("    ").append(signal(r.sub())).append('\n');
                else if (r.field == 14 && r.wire == 2) s.append("    abort message: ").append(r.string().replace("\n", "; ")).append('\n');
                else if (r.field == 15 && r.wire == 2) {
                    Reader c = r.sub();
                    while (c.next())
                        if (c.field == 1 && c.wire == 2) s.append("    cause: ").append(c.string()).append('\n');
                        else c.skip();
                } else if (r.field == 16 && r.wire == 2) {
                    Reader e = r.sub();
                    while (e.next())
                        if (e.field == 2 && e.wire == 2) threads.add(thread(e.sub()));
                        else e.skip();
                } else r.skip();
            }
        } catch (IllegalArgumentException e) {
            s.append("    (the rest could not be read: ").append(e.getMessage()).append(")\n");
        }
        for (int pass = 0; pass < 2; pass++)
            for (ThreadInfo t : threads) {
                if ((t.id == tid) != (pass == 0)) continue;
                s.append("    thread ").append(t.id).append(" \"").append(t.name).append('"').append(t.id == tid ? " (crashed)" : "").append('\n');
                for (String f : t.frames) s.append("      ").append(f).append('\n');
            }
        return s.toString();
    }

    private static String signal(Reader r) {
        long number = 0, code = 0, fault = 0;
        boolean hasFault = false;
        String name = "", codeName = "";
        while (r.next()) {
            switch (r.field) {
                case 1: number = r.number(); break;
                case 2: if (r.wire == 2) name = r.string(); else r.skip(); break;
                case 3: code = (int) r.number(); break;
                case 4: if (r.wire == 2) codeName = r.string(); else r.skip(); break;
                case 8: hasFault = r.number() != 0; break;
                case 9: fault = r.number(); break;
                default: r.skip();
            }
        }
        return "signal " + number + " (" + name + "), code " + code + " (" + codeName + ")" + (hasFault ? ", fault address 0x" + Long.toHexString(fault) : "");
    }

    private static ThreadInfo thread(Reader r) {
        ThreadInfo t = new ThreadInfo();
        while (r.next()) {
            if (r.field == 1) t.id = r.number();
            else if (r.field == 2 && r.wire == 2) t.name = r.string();
            else if (r.field == 4 && r.wire == 2) t.frames.add(String.format(java.util.Locale.ROOT, "#%02d %s", t.frames.size(), frame(r.sub())));
            else r.skip();
        }
        return t;
    }

    private static String frame(Reader r) {
        long relPc = 0, offset = 0;
        String function = "", file = "", buildId = "";
        while (r.next()) {
            switch (r.field) {
                case 1: relPc = r.number(); break;
                case 4: if (r.wire == 2) function = r.string(); else r.skip(); break;
                case 5: offset = r.number(); break;
                case 6: if (r.wire == 2) file = r.string(); else r.skip(); break;
                case 8: if (r.wire == 2) buildId = r.string(); else r.skip(); break;
                default: r.skip();
            }
        }
        return String.format(java.util.Locale.ROOT, "pc %016x  %s", relPc, file) + (function.isEmpty() ? "" : " (" + function + "+" + offset + ")")
                + (buildId.isEmpty() ? "" : " BuildId: " + buildId);
    }
}
