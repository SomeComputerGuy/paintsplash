package io.github.somecomputerguy.paintsplash;

import java.io.File;
import java.nio.ByteBuffer;
import java.nio.charset.StandardCharsets;
import java.util.Arrays;
import java.util.HashMap;
import java.util.Locale;
import java.util.Map;

final class LevelMap {
    static final int SPOT = 0, EXIT = 1, STAR = 2, THING = 3, SAVE = 4, BONUS = 5, HIDING = 6, STANDING = 7, DOOR = 8, SITE = 9, FIND = 10;
    static final int FLOOR = 0, OBSTACLE = 1, PATH = 2, WATER = 3, GRASS = 4, STAIRS = 5, BRIDGE = 6, LAVA = 7, POISON = 8, SPIKES = 9, DROP = 10, DEEP_SAND = 11;
    private static final float NOWHERE = -1000, REACH = 6;
    private static final String[] VARIANTS = {"", "_A_PM", "_PM", "_A"};

    static final class Mark extends Rules {
        int kind, flag;
        char colour;
        float x, y, z, angle;
    }

    static final class Healing extends Rules {
        String person;
        float x, y, z;

        boolean fixed() { return y > NOWHERE; }
    }

    static final class Pipe extends Rules { final float[] from = new float[3], to = new float[3]; }

    static final class Person extends Rules {
        char kind;
        Person next;
    }

    static final class Toad extends Rules {
        char kind;
        int many;
    }

    static class Rules {
        int[][] when;

        boolean matters(State s) {
            for (int[] all : when) {
                boolean yes = true;
                for (int i = 0; i < all.length; i += 3) {
                    int v = s.value(all[i]);
                    yes &= v >= all[i + 1] && v <= all[i + 2];
                }
                if (yes) return true;
            }
            return false;
        }
    }

    static final class Ground {
        final float[] lo = new float[3], hi = new float[3];
        float[] floor;
        byte[] kinds;
    }

    static final class Room {
        String id;
        int column, row, front;
        float[] lo, hi;
        Mark[] marks;
        final Map<String, Person> people = new HashMap<>();
        Healing[] healing;
        Pipe[] pipes, bars;
        int[] signs;
        float[] floor;
        byte[] kinds;
        Ground[] grounds;
        Rules[] changes, solids;
        float[][] blocks;
        int standing;
        boolean side;

        int ground(State s) {
            int n = 0, all = 0;
            while (n < changes.length && !changes[n].matters(s)) n++;
            for (int i = 0; i < solids.length; i++) if (solids[i].matters(s)) all |= 1 << i;
            return n + grounds.length * all;
        }

        void stand(int n) {
            standing = n;
            Ground g = grounds[n % grounds.length];
            lo = g.lo;
            hi = g.hi;
            floor = g.floor;
            kinds = g.kinds;
            for (int i = 0; i < solids.length; i++) {
                if ((n / grounds.length >> i & 1) == 0) continue;
                int at = floor.length;
                floor = Arrays.copyOf(floor, at + blocks[i].length);
                System.arraycopy(blocks[i], 0, floor, at, blocks[i].length);
                kinds = Arrays.copyOf(kinds, floor.length / 9);
                Arrays.fill(kinds, at / 9, kinds.length, (byte) OBSTACLE);
            }
        }

        boolean known() {
            int off = 0, all = 0;
            for (Mark m : marks) {
                if (m.y <= NOWHERE || m.kind >= SAVE) continue;
                all++;
                if (!near(m.x, m.z)) off++;
            }
            return floor.length > 0 && 2 * off <= all;
        }

        boolean near(float x, float z) {
            for (int i = 0; i < floor.length; i += 9) {
                float side = 0, edge = Float.MAX_VALUE;
                boolean in = true;
                for (int k = 0; k < 3; k++) {
                    int a = i + 3 * k, b = i + 3 * ((k + 1) % 3);
                    float ex = floor[b] - floor[a], ez = floor[b + 2] - floor[a + 2], px = x - floor[a], pz = z - floor[a + 2], turn = ex * pz - ez * px;
                    if (k == 0) side = turn;
                    in &= turn * side >= 0;
                    float t = Math.max(0, Math.min(1, (px * ex + pz * ez) / Math.max(1e-6f, ex * ex + ez * ez)));
                    edge = Math.min(edge, (px - t * ex) * (px - t * ex) + (pz - t * ez) * (pz - t * ez));
                }
                if (in || edge < REACH * REACH) return true;
            }
            return false;
        }
    }

    String name;
    int visited, bigStar;
    Toad[] toads;
    int[] cards;
    int[][] links;
    Room[] rooms;

    private LevelMap() {}

    static String language(String gameDir, String code) {
        String wanted = "_" + new Locale(code).getDisplayLanguage(Locale.ENGLISH);
        String[] all = new File(gameDir, "content/messages").list();
        if (all != null)
            for (String s : all) if (("_" + s).endsWith(wanted)) return s;
        return "";
    }

    static LevelMap load(String gameDir, String language, String course, float aspect) {
        byte[] b = Native.levelMap(gameDir, language(gameDir, language), course, aspect);
        return b == null ? null : read(ByteBuffer.wrap(b));
    }

    static LevelMap read(ByteBuffer b) {
        LevelMap m = new LevelMap();
        m.name = text(b);
        m.visited = b.getInt();
        m.bigStar = b.getInt();
        m.toads = new Toad[b.getInt()];
        for (int i = 0; i < m.toads.length; i++) {
            Toad t = m.toads[i] = new Toad();
            t.kind = (char) b.getInt();
            t.many = b.getInt();
            t.when = rules(b);
        }
        m.cards = ints(b);
        m.links = new int[b.getInt()][];
        for (int i = 0; i < m.links.length; i++) m.links[i] = new int[] {b.getInt(), b.getInt()};
        m.rooms = new Room[b.getInt()];
        for (int i = 0; i < m.rooms.length; i++) m.rooms[i] = room(b);
        return m;
    }

    private static Room room(ByteBuffer b) {
        Room r = new Room();
        r.id = text(b);
        r.column = b.getInt();
        r.row = b.getInt();
        r.front = b.getInt();
        r.marks = new Mark[b.getInt()];
        for (int i = 0; i < r.marks.length; i++) {
            Mark m = r.marks[i] = new Mark();
            m.kind = b.getInt();
            m.colour = (char) b.getInt();
            m.flag = b.getInt();
            m.x = b.getFloat();
            m.y = b.getFloat();
            m.z = b.getFloat();
            m.angle = b.getFloat();
            m.when = rules(b);
        }
        for (int n = b.getInt(); n > 0; n--) {
            Person p = new Person();
            p.next = r.people.put(text(b), p);
            p.kind = (char) b.getInt();
            p.when = rules(b);
        }
        r.healing = new Healing[b.getInt()];
        for (int i = 0; i < r.healing.length; i++) {
            Healing h = r.healing[i] = new Healing();
            h.person = text(b);
            h.x = b.getFloat();
            h.y = b.getFloat();
            h.z = b.getFloat();
            h.when = rules(b);
        }
        r.pipes = pipes(b);
        r.bars = pipes(b);
        r.side = b.getInt() != 0;
        r.signs = ints(b);
        r.solids = new Rules[b.getInt()];
        r.blocks = new float[r.solids.length][];
        for (int i = 0; i < r.solids.length; i++) {
            (r.solids[i] = new Rules()).when = rules(b);
            r.blocks[i] = floats(b);
        }
        Ground plain = ground(b, null);
        r.changes = new Rules[b.getInt()];
        for (int i = 0; i < r.changes.length; i++) (r.changes[i] = new Rules()).when = rules(b);
        r.grounds = new Ground[r.changes.length + 1];
        for (int i = 0; i < r.changes.length; i++) r.grounds[i] = ground(b, plain);
        r.grounds[r.changes.length] = plain;
        r.stand(r.changes.length);
        return r;
    }

    private static Pipe[] pipes(ByteBuffer b) {
        Pipe[] all = new Pipe[b.getInt()];
        for (int i = 0; i < all.length; i++) {
            Pipe p = all[i] = new Pipe();
            for (int k = 0; k < 3; k++) p.from[k] = b.getFloat();
            for (int k = 0; k < 3; k++) p.to[k] = b.getFloat();
            p.when = rules(b);
        }
        return all;
    }

    private static Ground ground(ByteBuffer b, Ground before) {
        Ground g = new Ground();
        for (int k = 0; k < 3; k++) g.lo[k] = b.getFloat();
        for (int k = 0; k < 3; k++) g.hi[k] = b.getFloat();
        int n = b.getInt();
        g.floor = n < 0 ? before.floor : floats(b, n);
        g.kinds = new byte[g.floor.length / 9];
        for (int i = 0; i < g.kinds.length; i++) g.kinds[i] = (byte) b.getInt();
        return g;
    }

    private static int[][] rules(ByteBuffer b) {
        int[][] when = new int[b.getInt()][];
        for (int i = 0; i < when.length; i++) {
            when[i] = new int[3 * b.getInt()];
            for (int k = 0; k < when[i].length; k++) when[i][k] = b.getInt();
        }
        return when;
    }

    private static String text(ByteBuffer b) {
        byte[] s = new byte[b.getInt()];
        b.get(s);
        return new String(s, StandardCharsets.UTF_8);
    }

    private static float[] floats(ByteBuffer b) { return floats(b, b.getInt()); }

    private static float[] floats(ByteBuffer b, int n) {
        float[] v = new float[n];
        for (int i = 0; i < v.length; i++) v[i] = b.getFloat();
        return v;
    }

    private static int[] ints(ByteBuffer b) {
        int[] v = new int[b.getInt()];
        for (int i = 0; i < v.length; i++) v[i] = b.getInt();
        return v;
    }

    boolean changed(State s) {
        for (Room r : rooms) if (r.ground(s) != r.standing) return true;
        return false;
    }

    Room room(String map) {
        for (String end : VARIANTS)
            for (Room r : rooms) if (map.equals(r.id + end)) return r;
        return null;
    }

    static final class State {
        static final int NAME = 48, POSITION = 52, COUNT = 64, FLAGS = 68, PEOPLE = FLAGS + 0xBDC, PERSON = 44, SCORES = PEOPLE + 96 * PERSON, SCORE_BYTES = 0x500, SIZE = SCORES + SCORE_BYTES, SCORE = 60000, RESCUE = 70000, VERSION = 80000, TEAMS = 792;
        final byte[] raw = new byte[SIZE];
        private final ByteBuffer b = ByteBuffer.wrap(raw);

        boolean poll() { return Native.levelState(raw); }

        private String text(int at, int room) {
            int n = 0;
            while (n < room && raw[at + n] != 0) n++;
            return new String(raw, at, n, StandardCharsets.ISO_8859_1);
        }

        String map() { return text(0, NAME); }

        boolean placed() { return raw[NAME] != 0; }

        boolean elsewhere() { return raw[NAME + 1] != 0; }

        float x() { return b.getFloat(POSITION); }

        float z() { return b.getFloat(POSITION + 8); }

        boolean flag(int n) {
            if (n < 0) return false;
            int bit = n < 20000 ? n : n < 40000 ? n - 20000 + 8 * 0xA18 : n - 40000 + 8 * 0xBBC;
            return bit < 8 * (PEOPLE - FLAGS) && (b.getInt(FLAGS + 4 * (bit >> 5)) >> (bit & 31) & 1) != 0;
        }

        int value(int n) {
            if (n == VERSION) return version();
            if (n >= RESCUE) return b.getInt(SCORES + TEAMS + 16 * ((n - RESCUE) / 64) + 4 * ((n - RESCUE) % 64 / 16)) >> 2 * ((n - RESCUE) % 16) & 3;
            if (n >= SCORE) return n - SCORE < SCORE_BYTES ? raw[SCORES + n - SCORE] & 255 : n - SCORE < SCORE_BYTES + PEOPLE - FLAGS ? raw[FLAGS + n - SCORE - SCORE_BYTES] & 255 : -1;
            return flag(n) ? 1 : 0;
        }

        private int version() {
            String m = map();
            return m.endsWith("_A_PM") ? 3 : m.endsWith("_PM") ? 2 : m.endsWith("_A") ? 1 : 0;
        }

        int people() { return b.getInt(COUNT); }

        boolean heart(int i) { return person(i).startsWith("IC_HEART"); }

        String person(int i) { return text(PEOPLE + i * PERSON, PERSON - 12); }

        float personX(int i) { return b.getFloat(PEOPLE + (i + 1) * PERSON - 12); }

        float personZ(int i) { return b.getFloat(PEOPLE + (i + 1) * PERSON - 4); }
    }
}
