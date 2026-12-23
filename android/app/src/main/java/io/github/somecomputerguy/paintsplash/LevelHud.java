package io.github.somecomputerguy.paintsplash;

import android.graphics.Bitmap;
import android.graphics.Canvas;
import android.graphics.ColorMatrix;
import android.graphics.ColorMatrixColorFilter;
import android.graphics.Paint;
import android.graphics.Path;
import android.graphics.Rect;
import android.graphics.RectF;
import android.os.Handler;
import android.os.Looper;
import java.io.File;
import java.nio.ByteBuffer;
import java.util.ArrayList;
import java.util.HashMap;
import java.util.HashSet;
import java.util.LinkedHashMap;
import java.util.LinkedHashSet;
import java.util.List;
import java.util.Map;
import java.util.Set;
import java.util.TreeMap;
import java.util.concurrent.ExecutorService;
import java.util.concurrent.Executors;

final class LevelHud {
    private static final int VERSION = 1, STEPS = 9, KEPT = 3;
    private static final String UI = "Graphics/UI/", AREAS = "RBOYGV", STARS = "ROYGBV";
    private static final long LOOK = 250_000_000, SURE = 2_000_000_000, REST = 3_000_000_000L, UNCOVER = 200_000_000;
    private static final String SPOT = "Bln", FRAME = "IconFrm", MARIO = "Player", EXIT = "Cur_RT", CARD = "PnlBack_Default", NEW = "lg_UI_Fld_Item_Check.00", UNKNOWN = "Bln.30", NOTE = "ItemIcon.25", BOOK = "ItemIcon.03", HEART = "Sheet", CARDS = "Cards", CUTTER = "CutTool", MUSHROOM = "PnlImgC_Knk2", SAVE = "SavePin_Head", BONUS = "Bln.19";
    private static final String FIGURE_KINDS = "gyspwmlridoxbtqhaukefjvznSP";
    private static final String[][] FIGURES = {{"Character/Enemy/HEI.Green", "Pera_Albedo.0019"}, {"Character/Enemy/HEI.Yellow", "Pera_Albedo.0019"}, {"Character/Enemy/MUC.Blue", "Pera_Albedo.0062"}, {"Character/Npc/PKY.Default", "Pera_Albedo.0004"}, {"Character/Npc/SQKNP.Default", "Pera_Albedo.0001"}, {"Character/Npc/KNP_Town.Default", "Pera_Albedo.0013"},
            {"Character/Npc/LUG_Drive.Default", "Pera_Albedo.0005"}, {"Character/Npc/KNP_Town.Default", "Pera_Albedo.0006"}, {"Character/Npc/KNP_Town.Default", "Pera_Albedo.0046"}, {"Character/Npc/KNP_Town.Violet", "Pera_Albedo.0001"}, {"Character/Npc/LTKNP.Default", "Pera_Albedo.0027"}, {"Paperyze/PeraCutTool", CUTTER}, {"Panel/panel_tex", MUSHROOM},
            {"WorldMap/Bln_TN", "Bln.7"}, {"WorldMap/Bln_TN", "Bln.23"}, {"Town/ThmbArt", "ThmbArt.04"}, {"Town/ThmbArt", "ThmbArt.20"}, {"Town/ThmbSnd", "ThmbSnd.03"}, {"Panel/panel_tex", "PnlImgC_Hmm1"}, {"Panel/panel_tex", "PnlImgC_KUR"}, {"Town/IconROBJ", "lg_UI_Town_Twist_IconROBJ.09"},
            {"DisposObject/MOBJ/MOBJ_Cmn_Block_Tenkai", "Block_Lightmap.01"}, {"DisposObject/MOBJ/MOBJ_Cmn_Block_Tenkai", "Block_Lightmap.01"}, {"DisposObject/MOBJ/MOBJ_Cmn_Block_KakureB", "HatenaBlock_Lightmap.01"}, {"DisposObject/ITEM/ITEM_Super_Star", "Star_Lightmap"}, {"Cmn/WdwStar", SPOT}, {"Fld/StatusPaintStar", "PaintStar.07"}};
    private static final String[][] ITEMS = new String[59][];
    static { for (int i = 0; i < ITEMS.length; i++) ITEMS[i] = new String[] {"ItemIcon/ItemIcon", String.format(java.util.Locale.ROOT, "ItemIcon.%02d", i)}; }
    private static final String[] LAYERS = {"U_B", "D_B", "U_M", "D_M", "U_F", "D_F"};
    private static final int[][] FLOOR = {
            {0xCE5C60, 0xFACEC8, 0x8C282E}, {0x4A7AD6, 0xBED4FA, 0x1E3C8C}, {0xE2823E, 0xFCD6B0, 0x964614},
            {0xCEAC42, 0xFAECAA, 0x826414}, {0x68A448, 0xCEF0B4, 0x32641E}, {0x8E70D4, 0xDED0FA, 0x503296}};
    private static final int PAPER = 0xE6D9B4, BROWN = 0x46301C, PATH = 0xFF826446, NIGHT = 0x323C5A;
    private static final float MARGIN = 26, TITLE_H = 150, ROOM_Y = 184, ROOM_H = 560, LEVEL_Y = 752, COUNTERS = 158;
    private static final float NEAREST = 3, SCROLLS = 1.6f, NARROW = 17, BAND = 110, LARGEST_SCALE = 14.3f, FADE_EDGE = 60, PIN = 34, LOST = -1000, MARIO_TALL = 76, HEAD_UP = 46, HEAD = 25, FLAT = .05f, STEEP = 3, PEOPLE_EVERY = .1f, HEART_TALL = 54, CLEAR = 8, SIGN_TALL = 54, SMALL_SIGN = 36, SIGN_GAP = 4;
    private static final int GROUPS = 6, PAPER_GREEN = 135;
    private static final int SLOTS = 10, LARGEST = 4096, PIXELS = 3_000_000;
    private static final float STOREY_FADE = .35f, STOREY_WAIT = .25f, STOREY_AGAIN = 5, FAINT = .35f, CROWDED = .15f, IN_AIR = 12;
    private static final float SOFT = 3, CONTRAST = .5f, LIGHT = .12f;
    private static final int CROWD = 20, MARIO_Y = 56, PEOPLE_AT = 68 + 0xBDC, PERSON = 44;

    static final String MAP = "level_map", ALL = "level_map_all";

    static boolean on(android.content.SharedPreferences p) {
        String test = System.getenv("PAINTSPLASH_LEVEL_MAP");
        return test == null ? p.getBoolean(MAP, true) : !"0".equals(test);
    }

    static boolean all(android.content.SharedPreferences p) {
        String test = System.getenv("PAINTSPLASH_LEVEL_MAP");
        return test == null ? p.getBoolean(ALL, false) : "all".equals(test);
    }

    private static final class Plan {
        LevelMap.Room of;
        Bitmap image;
        Bitmap[] edges;
        byte[] fate;
        int storey;
        float scale, x, z;
        final Map<LevelMap.Room, float[]> corners = new HashMap<>();
        float[] beyond;

        float px(float wx) { return (wx - x) * scale; }

        float py(float wz) { return (wz - z) * scale; }
    }

    private static final class Scene {
        int course, area, w, h, usual;
        boolean counts;
        LevelMap map;
        Bitmap back;
        final Map<String, Bitmap> art = new HashMap<>();
        Round note, book;
        final Map<LevelMap.Room, RectF> extent = new HashMap<>();
        final Map<LevelMap.Room, Storeys> storeys = new HashMap<>();
        Plan room, level;
        String roomKey = "", levelKey = "";
        int storey;
    }

    private static final class Page {
        final int w, h;
        Scene scene;
        boolean failed;
        volatile boolean gone;

        Page(int w, int h) {
            this.w = w;
            this.h = h;
        }

        boolean fits(int w, int h) { return this.w == w && this.h == h; }
    }

    private static final class Stamp {
        Bitmap image;
        Rect from;
        RectF at;
        Paint paint;
        float turn;
    }

    private static final class Marker {
        Bitmap icon, count;
        Paint paint;
        boolean spot, exit, heart, faint;
        float x, y, tall, reach, turn, shownX = LOST, shownY, strength;
        int n, storey;
        LevelMap.Mark door;

        float wide() { return tall * icon.getWidth() / icon.getHeight(); }

        float nowX() { return exit && shownX != LOST ? shownX : x; }

        float nowY() { return exit && shownX != LOST ? shownY : y; }

        float outX() { return (float) Math.cos(Math.toRadians(turn - 45)); }

        float outY() { return (float) Math.sin(Math.toRadians(turn - 45)); }

        float back(float px, float py, float gap) {
            float dx = px - nowX(), dy = py - nowY(), far = dx * dx + dy * dy, along = dx * outX() + dy * outY();
            return far >= gap * gap ? 0 : along + (float) Math.sqrt(along * along - far + gap * gap);
        }
    }

    private final MainActivity activity;
    private final Runnable changed;
    private final boolean spoilers;
    private final ExecutorService work = Executors.newSingleThreadExecutor(r -> {
        Thread t = new Thread(r, "level-map");
        t.setPriority(Thread.MIN_PRIORITY);
        return t;
    });
    private final LevelMap.State state = new LevelMap.State();
    private final ByteBuffer raw = ByteBuffer.wrap(state.raw);
    private final Paint paint = new Paint(Paint.FILTER_BITMAP_FLAG), grey = new Paint(Paint.FILTER_BITMAP_FLAG), dark = new Paint(Paint.FILTER_BITMAP_FLAG);
    private final RectF at = new RectF(), panel = new RectF();
    final RectF game = new RectF(), settings = new RectF(), free = new RectF();
    private final RectF spot = new RectF();
    private Round note, book;
    private final RectF[] filters = {new RectF(), new RectF(), new RectF()};
    private final boolean[] shown = {true, true, true}, offered = new boolean[3];
    private final List<Stamp> stamps = new ArrayList<>();
    private final Paint lit = new Paint(Paint.FILTER_BITMAP_FLAG);
    private final Paint dotted = new Paint(Paint.ANTI_ALIAS_FLAG);
    private float[] ends = {}, dots = {}, bars = {};
    private final List<Marker> markers = new ArrayList<>(), people = new ArrayList<>();
    private Page page, aside;
    private Scene scene;
    private Plan room, level, stampedRoom, stampedLevel, before, other;
    private LevelMap.Room here, marked;
    private boolean known, astray, bridged, away = true, healing;
    private float gather = 1;
    private long looked, turned;
    private String map = "", place = "", roomKey = "", levelKey = "";
    private int wanted;
    private int pressed = -1, crowd, storey, building = -1;
    private long stamped;
    private float unit, mx = LOST, mz, peopleIn, fade = 1, waited;
    private volatile boolean closed;
    private Bitmap still;
    private final RectF stillGame = new RectF(), stillSettings = new RectF();
    private long stillSince, bare = System.nanoTime() - UNCOVER;
    private Set<String> seen;

    private static final class Round {
        final Bitmap ring, picture;
        final Rect solid;
        final float share;

        Round(Bitmap ring, Bitmap picture, boolean full) {
            this.ring = ring;
            this.picture = picture;
            share = full ? (float) solid(ring, 200).height() / ring.getHeight() : 0;
            solid = full ? new Rect(0, 0, picture.getWidth(), picture.getHeight()) : solid(picture, 200);
        }
    }

    LevelHud(MainActivity a, Runnable changed) {
        activity = a;
        spoilers = all(a.prefs);
        this.changed = changed;
        ColorMatrix m = new ColorMatrix();
        m.setSaturation(0);
        grey.setColorFilter(new ColorMatrixColorFilter(m));
        grey.setAlpha(150);
        dark.setColorFilter(SHADE);
        lit.setColorFilter(new ColorMatrixColorFilter(new float[] {1.6f, 0, 0, 0, 0, 0, 1.6f, 0, 0, 0, 0, 0, 1.6f, 0, 0, 0, 0, 0, 1, 0}));
    }

    void close() {
        closed = true;
        work.shutdown();
        leave();
        scene = null;
        still = null;
        note = book = null;
        forget();
    }

    private void forget() {
        room = level = stampedRoom = stampedLevel = before = other = null;
        here = marked = null;
        building = -1;
        fade = 1;
        map = roomKey = levelKey = "";
        stamps.clear();
        markers.clear();
        people.clear();
        crowd = 0;
        mx = LOST;
        game.setEmpty();
        settings.setEmpty();
        free.setEmpty();
        for (RectF r : filters) r.setEmpty();
    }

    private void run(Page of, Runnable r) { run(of, r, () -> of.failed = true); }

    private void run(Page of, Runnable r, Runnable failed) {
        work.execute(() -> {
            if (closed || of.gone) return;
            try {
                r.run();
            } catch (RuntimeException | OutOfMemoryError e) {
                android.util.Log.w("paintsplash", "level map: cannot build", e);
                done(failed);
            }
        });
    }

    private void done(Runnable r) {
        new Handler(Looper.getMainLooper()).post(() -> {
            if (closed) return;
            r.run();
            changed.run();
        });
    }

    boolean loading(int w, int h) { return !ready(w, h) && !closed && !away && Native.levelCourse() != 0 && busy(); }

    boolean away() { return away; }

    private boolean busy() { return (page == null || !page.failed) && (scene == null || map.isEmpty() || known && !drawn()); }

    private boolean drawn() { return scene != null && room != null && (level != null || page.failed); }

    boolean whole() { return still != null || drawn(); }

    float unit() { return unit; }

    boolean drawable() { return still != null || drawn() || busy(); }

    boolean ready(int w, int h) {
        if (closed) return false;
        int course = Native.levelCourse();
        boolean named = state.poll();
        if (state.elsewhere()) away = true;
        else if (state.placed()) away = false;
        if (away) {
            still = null;
            bridged = false;
            spare();
            return false;
        }
        if (course != 0 && named) {
            boolean same = page != null && course == wanted;
            if (!same || scene != null && (scene.map.changed(state) || scene.counts != counts(scene.map, state, spoilers))) restart(course, same, w, h);
            else fit(w, h);
            String m = state.map();
            if (scene != null && !m.equals(map) && !m.isEmpty()) follow(m);
        } else if (page != null) fit(w, h);
        if (still != null && (shows() && drawn() || !busy() && System.nanoTime() - stillSince > REST)) release();
        if (still != null) {
            for (RectF r : filters) r.setEmpty();
            game.set(stillGame);
            settings.set(stillSettings);
            return true;
        }
        if (shows() && drawn() || !busy()) bridged = false;
        if (shows() && drawn()) ahead();
        return bridged || shows() && drawn();
    }

    static boolean memoryToSpare;

    private void ahead() {
        if (building >= 0 || fade < 1 || page.w == page.h || aside == null && !memoryToSpare) return;
        if (aside == null) make(aside = new Page(page.h, page.w), scene);
        Scene s = aside.scene;
        if (s == null || aside.failed) return;
        LevelMap.Room r = s.map.room(map);
        if (r == null) return;
        if (!r.id.equals(s.roomKey) || s.storey != storey) picture(aside, s, r, storey);
        if (!levelKey.equals(s.levelKey)) {
            s.level = null;
            overview(aside, s, r, levelKey);
        }
    }

    void spare() {
        if (aside != null) aside.gone = true;
        aside = null;
    }

    private void restart(int course, boolean same, int w, int h) {
        if (!same) {
            still = null;
            seen = null;
            bridged = false;
            place = "";
        } else if (page.fits(w, h)) keep();
        else {
            bridged |= still != null || shows();
            still = null;
        }
        leave();
        wanted = course;
        astray = false;
        begin(w, h);
    }

    private void leave() {
        if (page != null) page.gone = true;
        page = null;
        spare();
    }

    private void fit(int w, int h) {
        if (page.fits(w, h)) return;
        bridged |= still != null || shows();
        still = null;
        if (scene != null) {
            scene.room = room;
            scene.level = level;
            scene.roomKey = roomKey;
            scene.levelKey = levelKey;
            scene.storey = storey;
        }
        Page was = page, back = aside;
        aside = was;
        if (back == null || !back.fits(w, h) || back.failed) {
            if (back != null) back.gone = true;
            begin(w, h);
            return;
        }
        page = back;
        scene = null;
        forget();
        if (back.scene != null) enter(back.scene);
    }

    private void begin(int w, int h) {
        scene = null;
        forget();
        make(page = new Page(w, h), null);
    }

    private void make(Page p, Scene like) {
        int course = wanted;
        String files = activity.getFilesDir().getPath(), game = activity.gameDir(), language = activity.gameLanguage();
        run(p, () -> {
            Scene s;
            synchronized (FOLDERS) {
                s = build(files, game, language, course, p.w, p.h, spoilers, like);
            }
            done(() -> {
                p.scene = s;
                p.failed = s == null;
                if (s != null && p == page) enter(s);
            });
            if (like == null) tidy(files);
        });
    }

    private static final String PICTURES = "level_map";
    private static final Object FOLDERS = new Object();
    private static String latest = "";

    private static void tidy(String files) {
        Thread t = new Thread(() -> {
            synchronized (LevelHud.class) {
                File all = new File(files, PICTURES), now = new File(all, "v" + VERSION);
                for (int i = 0; ; i++) {
                    File out = new File(all, "old" + i);
                    synchronized (FOLDERS) {
                        File[] levels = now.listFiles();
                        if (levels == null || levels.length <= KEPT) break;
                        File oldest = null;
                        for (File f : levels) if (!f.getName().equals(latest) && (oldest == null || f.lastModified() < oldest.lastModified())) oldest = f;
                        if (oldest == null || !out.exists() && !oldest.renameTo(out)) break;
                    }
                    Backup.deleteTree(out);
                }
                Backup.deleteOtherVersions(now);
            }
        }, "level-map-old");
        t.setPriority(Thread.MIN_PRIORITY);
        t.start();
    }

    private void follow(String m) {
        map = place = m;
        LevelMap.Room now = scene.map.room(m);
        if (now != null && now == here) return;
        here = now;
        known = now != null && now.known();
        astray = false;
        gather = 1;
        looked = 0;
        turned = System.nanoTime();
        mx = LOST;
        if (now != null && seen.add(now.id)) remember();
        plans();
    }

    private void keep() {
        if (still != null || !shows() || !drawn()) return;
        Bitmap b = Bitmap.createBitmap(scene.w, scene.h, Bitmap.Config.ARGB_8888);
        bare -= UNCOVER;
        draw(new Canvas(b), 0);
        still = b;
        stillGame.set(game);
        stillSettings.set(settings);
        stillSince = System.nanoTime();
    }

    private void release() {
        still = null;
        if (scene != null) layout();
    }

    private boolean shows() { return known && room != null && !astray(); }

    private boolean astray() {
        long now = System.nanoTime();
        if (now - looked < LOOK) return astray;
        looked = now;
        boolean off = state.placed() && !here.near(state.x(), marioZ(here));
        if (off == astray) turned = now;
        else if (now - turned > SURE) astray = off;
        return astray;
    }

    private void enter(Scene s) {
        forget();
        scene = s;
        note = s.note;
        book = s.book;
        unit = unit(s);
        if (seen == null) {
            Set<String> kept = activity.prefs.getStringSet(seenKey(), null);
            seen = kept == null || !state.flag(s.map.visited) ? new HashSet<>() : new HashSet<>(kept);
        }
        layout();
        if (place.isEmpty()) return;
        boolean off = astray;
        long since = turned;
        follow(place);
        astray = off;
        turned = since;
    }

    private String seenKey() { return "level_rooms_" + (char) (scene.course >> 8) + (char) (scene.course & 255); }

    private void remember() { activity.prefs.edit().putStringSet(seenKey(), new HashSet<>(seen)).apply(); }

    private boolean open(LevelMap.Room r) {
        if (spoilers || seen.contains(r.id)) return true;
        for (int f : r.signs) if (state.flag(f)) return true;
        return finished();
    }

    private boolean finished() {
        LevelMap m = scene.map;
        for (LevelMap.Room r : m.rooms)
            for (LevelMap.Mark k : r.marks) if (k.kind == LevelMap.STAR && !state.flag(k.flag)) return false;
        return m.bigStar < 0 ? stars() > 0 : state.flag(m.bigStar);
    }

    private float right() { return right(scene); }

    private static float unit(Scene s) { return Math.min(s.h / 1080f, s.w / 1240f); }

    private static float right(Scene s) { return s.w / unit(s) - MARGIN; }

    private static float bottom(Scene s) { return s.h / unit(s) - MARGIN; }

    private static boolean narrow(float wide) { return wide < 1512; }

    private static float side(float wide) { return narrow(wide) ? 360 : 440; }

    private static float title(float wide) { return narrow(wide) ? 440 : 560; }

    private float side() { return side(scene, unit); }

    private static float side(Scene s, float u) { return s.counts || s.note == null ? side(s.w / u) : round(s.w / u, s.h / u) + 12; }

    private static boolean counts(LevelMap m, LevelMap.State now, boolean spoilers) {
        if (m.toads.length > 0) return true;
        for (LevelMap.Room r : m.rooms)
            for (LevelMap.Mark k : r.marks) if (k.kind == LevelMap.SPOT && k.colour != 'S' || k.kind == LevelMap.THING && spoilers) return true;
        for (int f : m.cards) if (spoilers && !now.flag(f)) return true;
        return false;
    }

    private float bottom() { return bottom(scene); }

    private int stars() {
        int n = 0;
        for (LevelMap.Room r : scene.map.rooms)
            for (LevelMap.Mark m : r.marks) if (m.kind == LevelMap.STAR) n++;
        return n;
    }

    private void layout() {
        LevelMap m = scene.map;
        java.util.Arrays.fill(offered, false);
        for (LevelMap.Room r : m.rooms) {
            offered[0] |= sought(r);
            for (LevelMap.Mark k : r.marks) {
                if (state.flag(k.flag)) continue;
                offered[0] |= (k.kind == LevelMap.HIDING && spoilers || k.kind == LevelMap.STANDING && sign(k.colour) != null) && k.matters(state);
                offered[1] |= k.kind == LevelMap.SPOT || k.kind == LevelMap.FIND && k.colour == 'S' && spoilers;
                offered[2] |= (k.kind == LevelMap.THING || k.kind == LevelMap.FIND && k.colour != 'S' && k.matters(state)) && spoilers;
            }
        }
        boolean narrow = narrow(scene.w / unit);
        float size = narrow ? 90 : 96, step = narrow ? 96 : 112, x = MARGIN + title(scene.w / unit) + (narrow ? 12 : 22);
        for (int i = 0; i < 3; i++) {
            filters[i].setEmpty();
            if (!offered[i]) continue;
            set(filters[i], x, MARGIN + 66 - size / 2, size, size);
            x += step;
        }
        if (note != null) {
            float tall = round(scene.w / unit, scene.h / unit), half = side() / 2, y = bottom() - tall;
            if (!scene.counts) {
                float middle = (LEVEL_Y + bottom()) / 2;
                set(game, right() - tall, middle - tall - 6, tall, tall);
                set(settings, right() - tall, middle + 6, tall, tall);
                return;
            }
            set(game, right() - 1.5f * half - tall / 2, y, tall, tall);
            set(settings, right() - .5f * half - tall / 2, y, tall, tall);
            return;
        }
        float end = right() - 40 - (m.bigStar >= 0 ? 104 : 0) - 72 * stars() + 24;
        set(settings, Math.max(x + 4, end - 250), MARGIN + 27, Math.min(250, end - x - 4), 78);
        set(game, right() - side() + 4, bottom() - 81, side() - 8, 78);
    }

    private static float round(float wide, float high) { return Math.min(side(wide) / 2 - 24, .42f * (high - MARGIN - LEVEL_Y)); }

    private static float foot(Scene s, float u) { return s.note == null ? 92 : round(s.w / u, s.h / u); }

    boolean drawButton(Canvas c, RectF at, boolean down, Paint p) {
        Round b = at == game ? note : at == settings ? book : null;
        if (b == null) return false;
        float x = at.centerX(), y = at.centerY(), tall = at.height() * (down ? .92f : 1), wide = tall * b.ring.getWidth() / b.ring.getHeight();
        spot.set(x - wide / 2, y - tall / 2, x + wide / 2, y + tall / 2);
        c.drawBitmap(b.ring, null, spot, p);
        float k = b.share > 0 ? b.share * tall / b.solid.height() : Math.min(.52f * tall / b.solid.height(), .54f * tall / b.solid.width());
        x -= b.solid.exactCenterX() * k;
        y -= b.solid.exactCenterY() * k + (b.share > 0 ? 0 : tall / 90);
        spot.set(x, y, x + b.picture.getWidth() * k, y + b.picture.getHeight() * k);
        c.drawBitmap(b.picture, null, spot, p);
        return true;
    }

    private void set(RectF r, float x, float y, float w, float h) { r.set(x * unit, y * unit, (x + w) * unit, (y + h) * unit); }

    private void plans() {
        Scene s = scene;
        LevelMap.Room r = here;
        if (r != null && !roomKey.equals(r.id)) {
            roomKey = r.id;
            building = -1;
            if (roomKey.equals(s.roomKey)) {
                storey = s.storey;
                if (s.room != null) stand(s.room);
            } else {
                storey = s.storeys.get(r).storey(state.x(), marioY(r), marioZ(r), 0, 0);
                picture(page, s, r, storey);
            }
        }
        StringBuilder k = new StringBuilder(r == null ? "" : r.id);
        for (LevelMap.Room o : s.map.rooms) k.append(open(o) ? '1' : '0');
        if (!levelKey.contentEquals(k)) {
            levelKey = k.toString();
            if (levelKey.equals(s.levelKey)) {
                level = s.level;
                return;
            }
            overview(page, s, r, levelKey);
        }
    }

    private void overview(Page of, Scene s, LevelMap.Room r, String key) {
        s.levelKey = key;
        Set<String> known = new HashSet<>();
        for (LevelMap.Room o : s.map.rooms) if (open(o)) known.add(o.id);
        float u = unit(s), w = (right(s) - MARGIN - side(s, u) - 58) * u, h = (bottom(s) - LEVEL_Y - 64) * u;
        run(of, () -> {
            Plan p = overview(s, r, known, w, h, u);
            done(() -> {
                if (!key.equals(s.levelKey)) return;
                s.level = p;
                if (scene == s) level = p;
            });
        });
    }

    private void picture(Page of, Scene s, LevelMap.Room r, int storey) {
        s.room = null;
        s.roomKey = r.id;
        s.storey = storey;
        picture(of, s, r, storey, p -> {
            if (scene == s) stand(p);
            else if (s.storey == storey) s.room = p;
        }, () -> {
            of.failed = true;
            if (scene == s && roomKey.equals(r.id)) stand(null);
        });
    }

    private void stand(Plan p) {
        room = p;
        before = other = null;
        fade = 1;
        mx = LOST;
        peopleIn = 0;
        crowd = 0;
    }

    private void picture(Page of, Scene s, LevelMap.Room r, int storey, java.util.function.Consumer<Plan> take, Runnable failed) {
        String key = r.id;
        float u = unit(s), w = (right(s) - MARGIN - 44) * u, h = (ROOM_H - 64) * u;
        run(of, () -> {
            Plan p = plan(r, s.extent.get(r), FLOOR[s.area], w, h, 15 * u, 36 * u, NEAREST * u, LARGEST_SCALE * u + 1, STEPS, u, s.usual, s.storeys.get(r), storey);
            if (p.image.getWidth() > w + 1 || p.image.getHeight() > h + 1) p.edges = edges(s.back, (MARGIN + 22) * u, (ROOM_Y + 20) * u, w, h, FADE_EDGE * u);
            p.image.prepareToDraw();
            done(() -> { if (key.equals(scene == s ? roomKey : s.roomKey)) take.accept(p); });
        }, failed);
    }

    private static Bitmap[] edges(Bitmap back, float x, float y, float w, float h, float wide) {
        int left = Math.round(x), top = Math.round(y), iw = Math.round(w), ih = Math.round(h), n = Math.round(wide);
        int[][] at = {{left, top, n, ih}, {left + iw - n, top, n, ih}, {left, top, iw, n}, {left, top + ih - n, iw, n}};
        Bitmap[] out = new Bitmap[4];
        for (int k = 0; k < 4; k++) {
            int bw = at[k][2], bh = at[k][3];
            int[] px = new int[bw * bh];
            back.getPixels(px, 0, bw, at[k][0], at[k][1], bw, bh);
            for (int i = 0; i < px.length; i++) {
                int from = k == 0 ? i % bw : k == 1 ? bw - 1 - i % bw : k == 2 ? i / bw : bh - 1 - i / bw;
                float t = 1 - (from + .5f) / n;
                px[i] = px[i] & 0xFFFFFF | Math.round(255 * t * t * (3 - 2 * t)) << 24;
            }
            out[k] = Bitmap.createBitmap(px, bw, bh, Bitmap.Config.ARGB_8888);
        }
        return out;
    }

    private float marioY() { return raw.getFloat(MARIO_Y); }

    private float marioY(LevelMap.Room r) { return r.side ? 0 : marioY(); }

    private float marioZ(LevelMap.Room r) { return r.side ? -marioY() : state.z(); }

    private float personY(int i) { return raw.getFloat(PEOPLE_AT + (i + 1) * PERSON - 8); }

    private void climb(Scene s, float dt) {
        if (here == null || room == null || room.of != here) return;
        if (fade < 1) {
            fade = Math.min(1, fade + dt / STOREY_FADE);
            if (fade == 1) {
                other = before;
                before = null;
            }
        }
        Storeys g = s.storeys.get(here);
        if (g.cuts.length == 0 || !state.placed()) return;
        int now = g.storey(state.x(), marioY(here), marioZ(here), storey, Storeys.SLACK);
        waited = now == storey ? 0 : waited + dt;
        if (waited >= STOREY_WAIT) {
            storey = now;
            waited = 0;
        }
        if (fade < 1 || storey == room.storey) return;
        if (other != null && other.of == here && other.storey == storey) {
            before = room;
            room = other;
            other = null;
            fade = 0;
        } else if (building < 0) {
            other = null;
            building = storey;
            picture(page, s, here, storey, p -> {
                if (scene != s) return;
                building = -1;
                other = p;
            }, () -> {
                if (scene != s || room == null || room.of != here) return;
                building = -1;
                storey = room.storey;
                waited = -STOREY_AGAIN;
            });
        }
    }

    private static Scene build(String files, String gameDir, String language, int course, int w, int h, boolean spoilers, Scene like) {
        Scene s = new Scene();
        String code = "" + (char) (course >> 8) + (char) (course & 255);
        float u = Math.min(h / 1080f, w / 1240f);
        s.course = course;
        s.w = w;
        s.h = h;
        s.area = Math.max(0, AREAS.indexOf(code.charAt(0)));
        s.map = LevelMap.load(gameDir, language, code, (w / u - 440) / 238);
        if (s.map == null) return null;
        LevelMap.State now = new LevelMap.State();
        if (now.poll()) for (LevelMap.Room r : s.map.rooms) r.stand(r.ground(now));
        s.counts = counts(s.map, now, spoilers);
        double[] size = new double[LevelMap.DEEP_SAND + 1];
        for (LevelMap.Room r : s.map.rooms) {
            Storeys g = new Storeys(r);
            g.top(size);
            s.extent.put(r, extent(r));
            s.storeys.put(r, g);
        }
        s.usual = usual(size);
        String paper = AREAS.indexOf(code.charAt(0)) >= 0 ? code.charAt(0) + "1_Bg" : code + "_Bg";
        File dir = new File(files, PICTURES + "/v" + VERSION + "/" + code);
        latest = code;
        dir.setLastModified(System.currentTimeMillis());
        if (like != null) {
            s.art.putAll(like.art);
            s.note = like.note;
            s.book = like.book;
            s.back = back(s, dir, code, paper, pattern(DrcExtend.space(new File(files), gameDir), course, u), w, h, u);
            return s;
        }
        List<String[]> want = new ArrayList<>();
        want.add(new String[] {"WorldMapUI/MapName", "MapName." + s.area});
        want.add(new String[] {"Cmn/WdwStar", SPOT});
        for (String b : new String[] {"Bln.0", "Bln.1", "Bln.2", "Bln.3", "Bln.8", UNKNOWN, BONUS}) want.add(new String[] {"WorldMap/Bln", b});
        for (int i = 0; i < 7; i++) want.add(new String[] {"Fld/StatusGoalStar", "GoalStar.0" + i});
        want.add(new String[] {"Fld/StatusPaintStar", "PaintStar.0" + s.area});
        want.add(new String[] {"Fld/StatusPaintStar", "PaintStar.07"});
        want.add(new String[] {"Fld/StatusBg", MARIO});
        want.add(new String[] {"Fld/StatusBg", HEART});
        want.add(new String[] {"Cmn/SelectCur", EXIT});
        want.add(new String[] {"WorldMap/GoalIcon", SAVE});
        want.add(new String[] {"Cmn/IconInfo", FRAME});
        for (String t : new String[] {NOTE, BOOK}) want.add(new String[] {"ItemIcon/ItemIcon", t});
        want.add(new String[] {"Pnl/PNL_Fld", CARD});
        want.add(new String[] {"Fld/" + spoken(gameDir, UI + "Fld", "CheckIcon", language), NEW});
        for (String l : LAYERS) want.add(new String[] {"WorldTran/" + code + "_" + l, code + "_" + l});
        Set<String[]> figures = new LinkedHashSet<>();
        for (LevelMap.Room r : s.map.rooms) {
            for (LevelMap.Person p : r.people.values()) for (; p != null; p = p.next) figures.add(figure(p.kind));
            for (LevelMap.Mark k : r.marks) if (k.kind == LevelMap.STANDING || k.kind == LevelMap.DOOR || k.kind == LevelMap.SITE || k.kind == LevelMap.FIND && spoilers) figures.add(figure(k.colour));
        }
        figures.remove(null);
        want.addAll(figures);
        Set<String> places = new HashSet<>();
        for (String[] f : figures) places.add(named(f));
        want.add(new String[] {"WorldTran/" + paper, paper});
        String[] file = new String[want.size()], texture = new String[file.length], paths = new String[file.length];
        for (int i = 0; i < file.length; i++) {
            String f = want.get(i)[0];
            int cut = f.lastIndexOf('/');
            file[i] = f.startsWith("Panel/") ? "Graphics/Panel/" + spoken(gameDir, "Graphics/Panel", f.substring(6), language) : f.endsWith("/IconROBJ") ? UI + f.substring(0, cut + 1) + spoken(gameDir, UI + f.substring(0, cut), f.substring(cut + 1), language) : (f.startsWith("Character/") || f.startsWith("DisposObject/") ? "Graphics/" : UI) + f;
            texture[i] = named(want.get(i));
            paths[i] = gameDir + "/content/" + file[i] + ".bfres.lz";
        }
        String source = GameIcons.sourceKey(paths);
        if (!source.equals(GameIcons.marker(dir)) || !whole(dir, paths, texture)) {
            Backup.deleteTree(dir);
            if (!dir.mkdirs() || !extract(gameDir, dir, file, texture)) return null;
            if (whole(dir, paths, texture)) GameIcons.mark(dir, source);
        }
        for (String t : texture)
            if (!t.startsWith(code + "_") && !t.equals(paper)) {
                Bitmap b = GameIcons.loadRgba(new File(dir, t + ".rgba"));
                if (b == null && (places.contains(t) || t.equals(CARD) || t.equals(NOTE) || t.equals(BOOK) || t.equals(HEART) || t.equals(SAVE) || t.equals(BONUS))) continue;
                if (b == null) return null;
                s.art.put(t, t.contains("_Lightmap") ? b : trim(t.equals(HEART) ? heart(b) : t.equals(CUTTER) ? edged(cutter(b), b.getWidth() / 20f) : t.startsWith("PnlImg") || t.startsWith("Thmb") ? edged(b, b.getHeight() / 22f) : b));
            }
        for (char kind : "jvzn".toCharArray())
            if (s.art.containsKey(named(figure(kind)))) s.art.put("" + kind, painted(kind, s.art.get(named(figure(kind)))));
        if (s.art.containsKey(CARD)) s.art.put(CARDS, trim(fan(s.art.get(CARD), 2)));
        boolean cards = s.art.containsKey(CARD);
        if ((cards || s.art.containsKey(NOTE)) && s.art.containsKey(BOOK)) {
            s.note = new Round(s.art.get(FRAME), cards ? shaded(fan(s.art.get(CARD), 3)) : s.art.get(NOTE), cards);
            s.book = new Round(s.art.get(FRAME), s.art.get(BOOK), false);
        }
        s.back = back(s, dir, code, paper, pattern(DrcExtend.space(new File(files), gameDir), course, u), w, h, u);
        return s;
    }

    private static boolean whole(File dir, String[] paths, String[] texture) {
        for (int i = 0; i < paths.length; i++) if (new File(paths[i]).isFile() && !new File(dir, texture[i] + ".rgba").isFile()) return false;
        return true;
    }

    private static String named(String[] figure) {
        String file = figure[0];
        return file.startsWith("Character/") ? file.substring(file.lastIndexOf('/') + 1) + "/" + figure[1] : figure[1];
    }

    private static boolean extract(String gameDir, File dir, String[] file, String[] texture) {
        Map<File, List<Integer>> folders = new LinkedHashMap<>();
        for (int i = 0; i < file.length; i++) folders.computeIfAbsent(new File(dir, texture[i]).getParentFile(), k -> new ArrayList<>()).add(i);
        int n = 0;
        for (Map.Entry<File, List<Integer>> f : folders.entrySet()) {
            f.getKey().mkdirs();
            List<String> from = new ArrayList<>(), name = new ArrayList<>();
            for (int i : f.getValue()) {
                from.add(file[i]);
                name.add(texture[i].substring(texture[i].indexOf('/') + 1));
            }
            n += Native.extractUiTextures(gameDir, f.getKey().getAbsolutePath(), from.toArray(new String[0]), name.toArray(new String[0]));
        }
        return n > 0;
    }

    private static String spoken(String gameDir, String folder, String name, String language) {
        String[] all = new File(gameDir, "content/" + folder).list();
        String any = name;
        if (all != null)
            for (String f : all) {
                if (!f.startsWith(name + ".")) continue;
                any = f.substring(0, f.length() - ".bfres.lz".length());
                if (any.endsWith("_" + language)) return any;
            }
        return any;
    }

    private static Bitmap fan(Bitmap card, int n) {
        float k = card.getHeight() / 96f;
        int size = Math.round(110 * k) - 2 * (int) Math.ceil(2.5f * k);
        Bitmap b = Bitmap.createBitmap(size, size, Bitmap.Config.ARGB_8888), clear = Bitmap.createBitmap(card.getWidth() + 2, card.getHeight() + 2, Bitmap.Config.ARGB_8888);
        new Canvas(clear).drawBitmap(card, 1, 1, null);
        Canvas c = new Canvas(b);
        Paint p = new Paint(Paint.ANTI_ALIAS_FLAG | Paint.FILTER_BITMAP_FLAG);
        RectF at = new RectF();
        for (int i = 0; i < n; i++) {
            float t = i - (n - 1) / 2f, x = size / 2f + 13 * t * k, y = size / 2f + (4 * Math.abs(t) - 2) * k;
            c.save();
            c.rotate(20 * t, x, y);
            image(c, clear, x, y, clear.getHeight() / 2f, .5f, .5f, p, at);
            c.restore();
        }
        return edged(b, 2.5f * k);
    }

    private static Bitmap shaded(Bitmap b) {
        int size = b.getWidth(), few = size * 32 / 110;
        float k = size / 110f;
        Bitmap small = Bitmap.createBitmap(few, few, Bitmap.Config.ARGB_8888), out = Bitmap.createBitmap(size, size, Bitmap.Config.ARGB_8888);
        Paint p = new Paint(Paint.ANTI_ALIAS_FLAG | Paint.FILTER_BITMAP_FLAG);
        p.setColorFilter(new android.graphics.PorterDuffColorFilter(0xFF000000, android.graphics.PorterDuff.Mode.SRC_ATOP));
        new Canvas(small).drawBitmap(b, null, new RectF(0, 0, few, few), p);
        Canvas c = new Canvas(out);
        p.setAlpha(102);
        c.drawBitmap(small, null, new RectF(1.5f * k, 2 * k, size + 1.5f * k, size + 2 * k), p);
        c.drawBitmap(b, 0, 0, null);
        return out;
    }

    private static Bitmap cutter(Bitmap halves) {
        int w = halves.getWidth(), h = halves.getHeight() / 2, size = 3 * w / 2;
        float k = w / 128f, m = size / 2f;
        Bitmap b = Bitmap.createBitmap(size, size, Bitmap.Config.ARGB_8888);
        Canvas c = new Canvas(b);
        Paint p = new Paint(Paint.ANTI_ALIAS_FLAG | Paint.FILTER_BITMAP_FLAG);
        for (int i = 1; i >= 0; i--) {
            c.save();
            c.rotate(i == 1 ? -85 : -45, m, m);
            c.drawBitmap(halves, new Rect(0, h * i, w, h * (i + 1)), new RectF(m - 76 * k, m + (18 * i - 41) * k, m + 52 * k, m + (18 * i + 23) * k), p);
            c.restore();
        }
        return b;
    }

    private static Bitmap painted(char kind, Bitmap sheet) {
        float k = sheet.getWidth() / (kind == 'n' ? 256f : kind == 'z' ? 307f : 514f);
        int left = Math.round((kind == 'n' ? 0 : kind == 'z' ? 5 : 8) * k), top = Math.round((kind == 'n' ? 171 : kind == 'z' ? 23 : 40) * k), w = Math.round((kind == 'n' ? 88 : kind == 'z' ? 68 : 113) * k), h = Math.round((kind == 'n' ? 85 : kind == 'z' ? 66 : 111) * k);
        int light = kind == 'n' ? 0xFFC23C : kind == 'z' ? 0xE8A21C : kind == 'j' ? 0xE2242A : 0xFFFFFF, dark = kind == 'n' ? 0x2A1A00 : kind == 'v' ? 0xD8141C : 0xFFFFFF;
        int[] px = new int[w * h], out = new int[w * h];
        sheet.getPixels(px, 0, w, left, top, w, h);
        for (int y = 0; y < h; y++)
            for (int x = 0; x < w; x++) {
                int p = px[y * w + x], g = (p >>> 24) * (p & 255) / 255, c = 0;
                for (int i = 0; i < 24; i += 8) c |= ((light >> i & 255) * g + (dark >> i & 255) * (255 - g)) / 255 << i;
                if (kind == 'n') out[y * w + x] = g < 30 || x > 52 * k && y < 28 * k ? 0 : c | 0xFF000000;
                else out[(w - 1 - x) * h + y] = c | (kind == 'z' ? 255 - g * 2 / 5 : 255) << 24;
            }
        Bitmap b = kind == 'n' ? Bitmap.createBitmap(out, w, h, Bitmap.Config.ARGB_8888) : Bitmap.createBitmap(out, h, w, Bitmap.Config.ARGB_8888);
        return kind == 'z' ? b : edged(b, w / 20f);
    }

    private static Bitmap edged(Bitmap b, float edge) {
        int pad = (int) Math.ceil(edge);
        Bitmap out = Bitmap.createBitmap(b.getWidth() + 2 * pad, b.getHeight() + 2 * pad, Bitmap.Config.ARGB_8888);
        Canvas c = new Canvas(out);
        Paint p = new Paint(Paint.FILTER_BITMAP_FLAG);
        p.setColorFilter(new android.graphics.PorterDuffColorFilter(0xFFFFFFFF, android.graphics.PorterDuff.Mode.SRC_ATOP));
        for (int i = 0; i < 9; i++) c.drawBitmap(b, pad + (i % 3 - 1) * edge, pad + (i / 3 - 1) * edge, p);
        p.setColorFilter(null);
        c.drawBitmap(b, pad, pad, p);
        return out;
    }

    private static Bitmap heart(Bitmap sheet) {
        int w = sheet.getWidth() * 62 / 614, h = sheet.getHeight() * 62 / 260, n = 0;
        int[] px = new int[w * h], next = new int[4 * w * h + 2 * (w + h)];
        sheet.getPixels(px, 0, w, sheet.getWidth() * 192 / 614, sheet.getHeight() * 44 / 260, w, h);
        for (int i = 0; i < w; i++) {
            next[n++] = i;
            next[n++] = w * h - 1 - i;
        }
        for (int i = 0; i < h; i++) {
            next[n++] = i * w;
            next[n++] = i * w + w - 1;
        }
        while (n > 0) {
            int i = next[--n];
            if (px[i] >>> 24 == 0 || (px[i] >> 8 & 255) >= PAPER_GREEN) continue;
            px[i] = 0;
            if (i % w > 0) next[n++] = i - 1;
            if (i % w < w - 1) next[n++] = i + 1;
            if (i >= w) next[n++] = i - w;
            if (i < w * h - w) next[n++] = i + w;
        }
        return Bitmap.createBitmap(px, w, h, Bitmap.Config.ARGB_8888);
    }

    private static Bitmap trim(Bitmap b) {
        Rect r = solid(b, 8);
        return Bitmap.createBitmap(b, r.left, r.top, r.width(), r.height());
    }

    private static Rect solid(Bitmap b, int least) {
        int w = b.getWidth(), h = b.getHeight(), x0 = w, y0 = h, x1 = -1, y1 = -1;
        int[] px = new int[w * h];
        b.getPixels(px, 0, w, 0, 0, w, h);
        for (int i = 0; i < px.length; i++) {
            if (px[i] >>> 24 < least) continue;
            x0 = Math.min(x0, i % w);
            x1 = Math.max(x1, i % w);
            y0 = Math.min(y0, i / w);
            y1 = i / w;
        }
        return x1 < 0 ? new Rect(0, 0, w, h) : new Rect(x0, y0, x1 + 1, y1 + 1);
    }

    private static Bitmap pattern(MenuArt.Space from, int course, float u) {
        float[] tones = from == null ? null : LevelColour.of(course, null);
        if (tones == null) return null;
        if (course >> 8 == 'K') for (int i = 0; i < 6; i += 3) tones[i] = tones[i + 1] = tones[i + 2] = (tones[i] + tones[i + 1] + tones[i + 2]) / 3;
        float[] c = new float[6];
        for (int i = 0; i < 6; i++) c[i] = DrcExtend.lerp(tones[i], tones[(i + 3) % 6], (1 - CONTRAST) / 2);
        int w = from.tint.getWidth(), h = from.tint.getHeight(), n = Math.max(1, Math.round(DrcExtend.TILE * u));
        if (from.mask.getWidth() != w || from.mask.getHeight() != h) return null;
        int[] tint = new int[w * h], mask = new int[w * h];
        from.tint.getPixels(tint, 0, w, 0, 0, w, h);
        from.mask.getPixels(mask, 0, w, 0, 0, w, h);
        for (int i = 0; i < tint.length; i++) {
            int rgb = 0xFF;
            for (int k = 0; k < 3; k++) {
                float own = DrcExtend.lerp(c[k], c[k + 3], (mask[i] >> 16 & 255) / 255f) * (float) Math.pow((tint[i] >> 16 - 8 * k & 255) / 255f, 2.2);
                rgb = rgb << 8 | Math.round(255 * DrcExtend.lerp((float) Math.pow(Math.min(1, own), 1 / 2.2), 1, LIGHT));
            }
            tint[i] = rgb;
        }
        Bitmap one = Bitmap.createBitmap(tint, w, h, Bitmap.Config.ARGB_8888), nine = Bitmap.createBitmap(3 * w, 3 * h, Bitmap.Config.ARGB_8888), out = Bitmap.createBitmap(n, n, Bitmap.Config.ARGB_8888);
        Canvas all = new Canvas(nine);
        for (int i = 0; i < 9; i++) all.drawBitmap(one, i % 3 * w, i / 3 * h, null);
        new Canvas(out).drawBitmap(nine, null, new RectF(-n, -n, 2 * n, 2 * n), new Paint(Paint.FILTER_BITMAP_FLAG));
        return out;
    }

    private static Bitmap back(Scene s, File dir, String code, String paper, Bitmap pattern, int w, int h, float u) {
        Bitmap out = Bitmap.createBitmap(w, h, Bitmap.Config.ARGB_8888);
        Canvas c = new Canvas(out);
        Paint p = new Paint(Paint.FILTER_BITMAP_FLAG);
        for (String t : new String[] {paper, code + "_" + LAYERS[0], code + "_" + LAYERS[1], code + "_" + LAYERS[2], code + "_" + LAYERS[3], code + "_" + LAYERS[4], code + "_" + LAYERS[5]}) {
            if (pattern != null && t.equals(paper)) {
                for (int y = 0; y < h; y += pattern.getHeight()) for (int x = 0; x < w; x += pattern.getWidth()) c.drawBitmap(pattern, x, y, null);
                continue;
            }
            Bitmap b = GameIcons.loadRgba(new File(dir, t + ".rgba"));
            if (b == null) continue;
            float k = Math.max((float) h / b.getHeight(), t.equals(paper) ? (float) w / b.getWidth() : 0);
            c.drawBitmap(b, null, new RectF(0, 0, b.getWidth() * k, b.getHeight() * k), p);
        }
        Bitmap frame = s.art.get("MapName." + s.area);
        float right = w / u - MARGIN, bottom = h / u - MARGIN, side = side(s, u), title = title(w / u), level = right - MARGIN - side - 14;
        nine(c, frame, MARGIN * u, MARGIN * u, title * u, TITLE_H * u, .5f * u, p);
        nine(c, frame, MARGIN * u, ROOM_Y * u, (right - MARGIN) * u, ROOM_H * u, .6f * u, p);
        nine(c, frame, MARGIN * u, LEVEL_Y * u, level * u, (bottom - LEVEL_Y) * u, .6f * u, p);
        if (s.counts) nine(c, frame, (right - side) * u, LEVEL_Y * u, side * u, (bottom - LEVEL_Y - foot(s, u)) * u, .45f * u, p);
        GameFont.Font f = GameFont.pick(GameFont.get(GameFont.POP_L), s.map.name);
        if (f != null) name(c, f, s.map.name, (MARGIN + title / 2) * u, (MARGIN + TITLE_H / 2 - 9) * u, (title - 74) * u, u, p);
        return out;
    }

    private static float tall(float most, float room, Bitmap... lines) {
        for (Bitmap b : lines) most = Math.min(most, room * b.getHeight() / b.getWidth());
        return most;
    }

    private static void name(Canvas c, GameFont.Font f, String name, float x, float y, float room, float u, Paint p) {
        String first = null, second = null;
        float one = tall(62 * u, room, f, name), two = one * 1.15f;
        for (int i = 1; i < name.length() - 1; i++) {
            if (name.charAt(i) != ' ' && name.charAt(i) != '\u3000') continue;
            String a = name.substring(0, i), b = name.substring(i + 1);
            float t = tall(50 * u, room, f, a, b);
            if (t <= two) continue;
            two = t;
            first = a;
            second = b;
        }
        float inset = GameFont.box(f, name, 0)[2] / 2f / f.cellH;
        if (first == null) {
            words(c, f, name, x - inset * one, y, one, p);
            return;
        }
        words(c, f, first, x - inset * two, y - two * .42f, two, p);
        words(c, f, second, x - inset * two, y + two * .42f, two, p);
    }

    private static float tall(float most, float room, GameFont.Font f, String... lines) {
        for (String s : lines) most = Math.min(most, room * f.cellH / GameFont.box(f, s, 0)[0]);
        return most;
    }

    private static void words(Canvas c, GameFont.Font f, String s, float x, float y, float tall, Paint p) {
        Bitmap b = GameFont.render(f, s, BROWN, BROWN, 0, tall / f.cellH);
        GameFont.draw(c, b, x - b.getWidth() / 2f, y - tall / 2, p);
    }

    private static final int[] EDGE = {70, 70, 70, 100};

    private static void nine(Canvas c, Bitmap b, float x, float y, float w, float h, float k, Paint p) {
        int[] sx = {0, EDGE[0], b.getWidth() - EDGE[2], b.getWidth()}, sy = {0, EDGE[1], b.getHeight() - EDGE[3], b.getHeight()};
        float[] dx = {x, x + EDGE[0] * k, x + w - EDGE[2] * k, x + w}, dy = {y, y + EDGE[1] * k, y + h - EDGE[3] * k, y + h};
        Rect from = new Rect();
        for (int j = 0; j < 3; j++)
            for (int i = 0; i < 3; i++) {
                float tw = (sx[i + 1] - sx[i]) * k, th = (sy[j + 1] - sy[j]) * k;
                from.set(sx[i], sy[j], sx[i + 1], sy[j + 1]);
                c.save();
                c.clipRect(dx[i], dy[j], dx[i + 1], dy[j + 1]);
                for (int n = 0; dy[j] + n * th < dy[j + 1]; n++)
                    for (int m = 0; dx[i] + m * tw < dx[i + 1]; m++) {
                        c.save();
                        c.translate(dx[i] + (m + m % 2) * tw, dy[j] + (n + n % 2) * th);
                        c.scale(m % 2 == 0 ? 1 : -1, n % 2 == 0 ? 1 : -1);
                        c.drawBitmap(b, from, new RectF(0, 0, tw, th), p);
                        c.restore();
                    }
                c.restore();
            }
    }

    private static void image(Canvas c, Bitmap b, float x, float y, float tall, float ax, float ay, Paint p) {
        if (b == null) return;
        float wide = tall * b.getWidth() / b.getHeight();
        c.drawBitmap(b, null, new RectF(x - wide * ax, y - tall * ay, x + wide * (1 - ax), y + tall * (1 - ay)), p);
    }

    private static boolean liquid(int kind) { return kind == LevelMap.WATER || kind == LevelMap.LAVA || kind == LevelMap.POISON || kind == LevelMap.SPIKES || kind == LevelMap.DROP || kind == LevelMap.DEEP_SAND; }

    private static RectF extent(LevelMap.Room r) {
        RectF e = new RectF(Float.MAX_VALUE, Float.MAX_VALUE, -Float.MAX_VALUE, -Float.MAX_VALUE);
        for (int i = 0; i + 2 < r.floor.length; i += 3) {
            int kind = r.kinds[i / 9];
            if (!liquid(kind) && kind != LevelMap.OBSTACLE) reach(e, r.floor[i], r.floor[i + 2], 0);
        }
        for (LevelMap.Mark m : r.marks) if (m.y > LOST && m.x > r.lo[0] && m.x < r.hi[0] && m.z > r.lo[2] && m.z < r.hi[2]) reach(e, m.x, m.z, 2);
        if (e.left > e.right) e.set(r.lo[0], r.lo[2], r.hi[0], r.hi[2]);
        return e;
    }

    private static void reach(RectF e, float x, float z, float more) {
        e.set(Math.min(e.left, x - more), Math.min(e.top, z - more), Math.max(e.right, x + more), Math.max(e.bottom, z + more));
    }

    private static Plan plan(LevelMap.Room r, RectF e, int[] tones, float w, float h, float pad, float top, float least, float most, int steps, float u, int usual, Storeys g, int storey) {
        Plan p = new Plan();
        p.of = r;
        float dx = Math.max(1, e.width()), dz = Math.max(1, e.height());
        float fit = Math.min(Math.min((w - 2 * pad) / dx, (h - pad - top) / dz), most);
        float limit = Math.min(Math.min((LARGEST - 2 * pad) / dx, (LARGEST - pad - top) / dz), (float) Math.sqrt(PIXELS / dx / dz));
        if (least > 0 && Math.min(dx, dz) < NARROW) least = Math.max(least, Math.min(most, BAND * u / Math.min(dx, dz)));
        p.scale = least > fit * SCROLLS ? Math.max(fit, Math.min(least, limit)) : fit;
        float bw = Math.max(w, dx * p.scale + 2 * pad), bh = Math.max(h, dz * p.scale + pad + top);
        p.x = e.left - (bw / p.scale - dx) / 2;
        p.z = e.top - (top + (bh - pad - top - dz * p.scale) / 2) / p.scale;
        p.image = Bitmap.createBitmap(Math.max(1, (int) bw), Math.max(1, (int) bh), Bitmap.Config.ARGB_8888);
        p.storey = storey;
        Canvas c = new Canvas(p.image);
        if (g == null || storey == g.cuts.length) {
            floor(c, r, p, tones, steps, u, usual, null, 0);
            return p;
        }
        p.fate = g.fate(storey);
        floor(c, r, p, tones, steps, u, usual, p.fate, 1 << Storeys.OTHER);
        floor(c, r, p, tones, steps, u, usual, p.fate, 1 << Storeys.OWN | 1 << Storeys.HIGH | 1 << Storeys.OVER);
        Path over = null, below = new Path();
        for (int i = 0; i < p.fate.length; i++) {
            if (p.fate[i] == Storeys.OVER) triangle(over = over == null ? new Path() : over, p, r.floor, 9 * i);
            if (p.fate[i] == Storeys.OWN && ground(r.kinds[i])) triangle(below, p, r.floor, 9 * i);
        }
        if (over == null) return p;
        c.save();
        c.clipPath(over);
        c.clipPath(below);
        floor(c, r, p, tones, steps, u, usual, p.fate, 1 << Storeys.OWN);
        Paint veil = new Paint(Paint.ANTI_ALIAS_FLAG);
        veil.setColor(PAPER | 0x40000000);
        c.drawPath(below, veil);
        c.restore();
        return p;
    }

    private static int tone(int kind, int floor, int[] tones, int usual) {
        switch (kind) {
            case LevelMap.PATH: return mix(floor, mix(tones[1], 0xFFFAEB, .6f), usual == LevelMap.FLOOR ? .36f : .5f);
            case LevelMap.WATER: return 0x7CC4E4;
            case LevelMap.LAVA: return 0xF07020;
            case LevelMap.POISON: return 0xA848A0;
            case LevelMap.SPIKES: return 0x8C857C;
            case LevelMap.DEEP_SAND: return 0xB98A56;
            case LevelMap.DROP: return mix(mix(tones[0], tones[2], .5f), PAPER, .68f);
            case LevelMap.GRASS: return mix(floor, tones[2], usual == LevelMap.PATH ? .2f : .1f);
            case LevelMap.STAIRS: return mix(floor, 0xFFFFFF, .3f);
            case LevelMap.BRIDGE: return mix(floor, 0xD8AE78, .7f);
            default: return floor;
        }
    }

    private static float top(float[] f, int i) { return Math.max(f[i + 1], Math.max(f[i + 4], f[i + 7])); }

    private static float[] heights(LevelMap.Room r, float lo, float high, int steps) {
        double[] size = new double[steps * SLOTS];
        float[] f = r.floor, from = new float[steps];
        for (int i = 0; i + 9 <= f.length; i += 9)
            if (ground(r.kinds[i / 9])) size[Math.max(0, Math.min(size.length - 1, (int) ((top(f, i) - lo) / high * size.length)))] += area(f, i);
        from[0] = -Float.MAX_VALUE;
        for (int s = 1; s < steps; s++) {
            int best = s * SLOTS;
            for (int d = 1; d <= SLOTS / 2 - 1; d++) {
                if (size[s * SLOTS - d] < size[best]) best = s * SLOTS - d;
                if (size[s * SLOTS + d] < size[best]) best = s * SLOTS + d;
            }
            float at = lo + high * (best + .5f) / size.length, cut = Math.round(2 * at - .84f) / 2f + .42f;
            double between = 0;
            for (int i = 0; i + 9 <= f.length; i += 9)
                if (ground(r.kinds[i / 9]) && slope(f, i) < FLAT && top(f, i) >= Math.min(at, cut) && top(f, i) < Math.max(at, cut)) between += area(f, i);
            from[s] = between < 2 ? cut : at;
        }
        return from;
    }

    private static int step(float[] from, float y) {
        int s = from.length - 1;
        while (s > 0 && y < from[s]) s--;
        return s;
    }

    private static boolean ground(int kind) { return kind != LevelMap.OBSTACLE && !liquid(kind); }

    private static double area(float[] f, int i) { return Math.abs((f[i + 3] - f[i]) * (f[i + 8] - f[i + 2]) - (f[i + 5] - f[i + 2]) * (f[i + 6] - f[i])); }

    private static void floor(Canvas c, LevelMap.Room r, Plan p, int[] tones, int steps, float u, int usual, byte[] fate, int which) {
        boolean pale = which == 1 << Storeys.OTHER, plain = fate != null && Integer.bitCount(which) == 1;
        Path[] ground = new Path[steps], blocks = new Path[steps], bridges = new Path[steps], stairs = new Path[steps], ramps = new Path[steps];
        List<TreeMap<Integer, Path>> treads = new ArrayList<>();
        for (int s = 0; s < steps; s++) treads.add(new TreeMap<>());
        float lo = Float.MAX_VALUE, hi = -Float.MAX_VALUE;
        float[] f = r.floor;
        int n = f.length / 9;
        for (int i = 0; i < n; i++) {
            if (!ground(r.kinds[i])) continue;
            lo = Math.min(lo, top(f, 9 * i));
            hi = Math.max(hi, top(f, 9 * i));
        }
        float[] from = heights(r, lo, Math.max(3, hi - lo), steps);
        int[] step = new int[n];
        for (int i = 0; i < n; i++) {
            int s = step[i] = step(from, top(f, 9 * i)), kind = r.kinds[i];
            if (fate != null && (which >> fate[i] & 1) == 0) {
                step[i] = -1;
                continue;
            }
            if (kind == LevelMap.OBSTACLE) triangle(blocks[s] = blocks[s] == null ? new Path() : blocks[s], p, f, 9 * i);
            if (!ground(kind)) continue;
            triangle(ground[s] = ground[s] == null ? new Path() : ground[s], p, f, 9 * i);
            if (kind == LevelMap.BRIDGE) triangle(bridges[s] = bridges[s] == null ? new Path() : bridges[s], p, f, 9 * i);
            if (kind != LevelMap.STAIRS && slope(f, 9 * i) >= FLAT) for (int k = s; k < Math.min(steps, s + 2); k++) triangle(ramps[k] = ramps[k] == null ? new Path() : ramps[k], p, f, 9 * i);
            if (kind != LevelMap.STAIRS) continue;
            triangle(stairs[s] = stairs[s] == null ? new Path() : stairs[s], p, f, 9 * i);
            if (steps == STEPS && slope(f, 9 * i) < FLAT) triangle(treads.get(s).computeIfAbsent(Math.round(top(f, 9 * i) * 10), k -> new Path()), p, f, 9 * i);
        }
        Path slopes = steps == STEPS ? slopes(r, p, 8 * u, step) : null;
        Paint q = new Paint(Paint.ANTI_ALIAS_FLAG), line = new Paint(Paint.ANTI_ALIAS_FLAG);
        q.setStyle(Paint.Style.FILL_AND_STROKE);
        q.setStrokeJoin(Paint.Join.ROUND);
        line.setStyle(Paint.Style.STROKE);
        line.setStrokeWidth(1.6f * u);
        if (pale) {
            q.setColorFilter(OTHER_STOREY);
            line.setColorFilter(OTHER_STOREY);
        }
        int block = mix(tones[2], PAPER, .3f), side = mix(tones[2], 0, .35f), rim = mix(block, PAPER, .55f);
        for (int s = 0; s < steps; s++) {
            int floor = mix(tones[0], tones[1], s / (float) (steps - 1)), edge = mix(floor, tones[2], .55f);
            layers(c, r, p, step, s, true, usual, floor, tones, q, 0);
            if (ground[s] != null) {
                c.save();
                if (ramps[s] != null) c.clipOutPath(ramps[s]);
                fill(c, ground[s], q, tones[2], 3, !plain);
                c.restore();
                fill(c, ground[s], q, floor, 1, false);
                c.save();
                c.clipPath(ground[s]);
                if (bridges[s] != null) fill(c, bridges[s], q, tones[2], 3, false);
                layers(c, r, p, step, s, false, usual, floor, tones, q, steps == STEPS ? SOFT * u : 0);
                c.restore();
            }
            if (stairs[s] != null && slopes != null) {
                for (Path tread : treads.get(s).values()) {
                    fill(c, tread, q, edge, 3 * u, false);
                    fill(c, tread, q, tone(LevelMap.STAIRS, floor, tones, usual), 1, false);
                }
                line.setColor(0xFF000000 | edge);
                c.save();
                c.clipPath(stairs[s]);
                c.drawPath(slopes, line);
                c.restore();
            }
            if (blocks[s] != null) {
                fill(c, blocks[s], q, side, 3, !plain && steps == STEPS);
                if (steps == STEPS) for (float down = 6 * u; down > 0; down--) {
                    c.translate(0, down);
                    fill(c, blocks[s], q, side, 3, false);
                    c.translate(0, -down);
                }
                fill(c, blocks[s], q, steps == STEPS ? rim : block, 1, false);
                if (steps != STEPS) continue;
                c.save();
                c.clipPath(blocks[s]);
                c.translate(0, 2.5f * u);
                fill(c, blocks[s], q, block, 1, false);
                c.restore();
            }
        }
    }

    private static void layers(Canvas c, LevelMap.Room r, Plan p, int[] step, int s, boolean under, int usual, int floor, int[] tones, Paint q, float soft) {
        boolean toned = false;
        double detail = 0;
        for (int i = 0; i < step.length && soft > 0; i++) {
            if (step[i] != s) continue;
            toned |= r.kinds[i] != usual && (r.kinds[i] == LevelMap.PATH || r.kinds[i] == LevelMap.GRASS);
            if (r.kinds[i] == LevelMap.PATH) detail += area(r.floor, 9 * i);
            if (r.kinds[i] == LevelMap.FLOOR) detail -= area(r.floor, 9 * i);
        }
        boolean crisp = usual == LevelMap.FLOOR && detail > 0;
        Bitmap smooth = toned ? smooth(r, p, step, s, usual, floor, tones, q, soft, crisp) : null;
        Path run = null, calm = null;
        int last = -1;
        for (int i = 0; i <= step.length; i++) {
            if (i < step.length && (step[i] != s || r.kinds[i] == LevelMap.OBSTACLE || (under ? !liquid(r.kinds[i]) : r.kinds[i] == LevelMap.DROP))) continue;
            int kind = i == step.length ? -1 : r.kinds[i] == usual ? LevelMap.FLOOR : r.kinds[i];
            if (kind != last && run != null) {
                fill(c, run, q, tone(last, floor, tones, usual), calm == null ? 1 : 0, false);
                if (calm != null && !calm(kind, crisp)) {
                    c.save();
                    c.clipPath(calm);
                    c.drawBitmap(smooth, null, new RectF(0, 0, smooth.getWidth() * soft, smooth.getHeight() * soft), new Paint(Paint.FILTER_BITMAP_FLAG));
                    c.restore();
                    calm = null;
                }
                run = null;
            }
            last = kind;
            if (kind < 0) break;
            if (run == null) run = new Path();
            triangle(run, p, r.floor, 9 * i);
            if (smooth == null || !calm(kind, crisp)) continue;
            if (calm == null) calm = new Path();
            triangle(calm, p, r.floor, 9 * i);
        }
    }

    private static boolean calm(int kind, boolean crisp) { return kind == LevelMap.FLOOR && !crisp || kind == LevelMap.PATH || kind == LevelMap.GRASS; }

    private static Bitmap smooth(LevelMap.Room r, Plan p, int[] step, int s, int usual, int floor, int[] tones, Paint q, float soft, boolean crisp) {
        int w = (int) (p.image.getWidth() / soft) + 1, h = (int) (p.image.getHeight() / soft) + 1, last = -1;
        Bitmap small = Bitmap.createBitmap(w, h, Bitmap.Config.ARGB_8888);
        Canvas c = new Canvas(small);
        c.scale(1 / soft, 1 / soft);
        Path run = null;
        for (int i = 0; i <= step.length; i++) {
            int kind = i == step.length ? -1 : r.kinds[i] == usual ? LevelMap.FLOOR : r.kinds[i];
            if (kind >= 0 && (step[i] != s || !calm(kind, crisp))) continue;
            if (kind != last && run != null) {
                fill(c, run, q, tone(last, floor, tones, usual), 1, false);
                run = null;
            }
            last = kind;
            if (kind < 0) break;
            if (run == null) run = new Path();
            triangle(run, p, r.floor, 9 * i);
        }
        int[] px = pixels(small), out = new int[px.length];
        for (int pass = 0; pass < 2; pass++) {
            for (int i = 0; i < px.length; i++) {
                int n = 0, red = 0, green = 0, blue = 0;
                for (int y = Math.max(0, i / w - 1); y <= Math.min(h - 1, i / w + 1); y++)
                    for (int x = Math.max(0, i % w - 1); x <= Math.min(w - 1, i % w + 1); x++) {
                        int v = px[y * w + x];
                        if (v >>> 24 < 128) continue;
                        n++;
                        red += v >> 16 & 255;
                        green += v >> 8 & 255;
                        blue += v & 255;
                    }
                out[i] = n == 0 ? 0 : 0xFF000000 | red / n << 16 | green / n << 8 | blue / n;
            }
            int[] was = px;
            px = out;
            out = was;
        }
        return Bitmap.createBitmap(px, w, h, Bitmap.Config.ARGB_8888);
    }

    private static void fill(Canvas c, Path path, Paint q, int colour, float edge, boolean raised) {
        q.setColor(0xFF000000 | colour);
        q.setStrokeWidth(edge);
        if (raised) q.setShadowLayer(4, 2, 4, 0x80281408);
        c.drawPath(path, q);
        q.clearShadowLayer();
    }

    private static void triangle(Path path, Plan p, float[] f, int i) {
        float ax = p.px(f[i]), ay = p.py(f[i + 2]), bx = p.px(f[i + 3]), by = p.py(f[i + 5]), cx = p.px(f[i + 6]), cy = p.py(f[i + 8]);
        boolean swap = (bx - ax) * (cy - ay) < (by - ay) * (cx - ax);
        path.moveTo(ax, ay);
        path.lineTo(swap ? cx : bx, swap ? cy : by);
        path.lineTo(swap ? bx : cx, swap ? by : cy);
        path.close();
    }

    private static float slope(float[] f, int i) {
        float ux = f[i + 3] - f[i], uy = f[i + 4] - f[i + 1], uz = f[i + 5] - f[i + 2], vx = f[i + 6] - f[i], vy = f[i + 7] - f[i + 1], vz = f[i + 8] - f[i + 2];
        float up = Math.abs(uz * vx - ux * vz);
        return up == 0 ? Float.MAX_VALUE : (float) Math.hypot(uy * vz - uz * vy, ux * vy - uy * vx) / up;
    }

    private static int usual(double[] size) {
        double all = 0;
        for (double v : size) all += v;
        return size[LevelMap.PATH] > all / 2 ? LevelMap.PATH : size[LevelMap.GRASS] > all / 2 ? LevelMap.GRASS : LevelMap.FLOOR;
    }

    private static Path slopes(LevelMap.Room r, Plan p, float gap, int[] step) {
        Path out = new Path();
        float[] f = r.floor;
        for (int i = 0; i + 9 <= f.length; i += 9) {
            float slope = step[i / 9] >= 0 && r.kinds[i / 9] == LevelMap.STAIRS ? slope(f, i) : 0;
            if (slope < FLAT || slope > STEEP) continue;
            float rise = (float) Math.pow(2, Math.round(2 * Math.log(gap / p.scale * slope) / Math.log(2)) / 2f);
            float low = Math.min(f[i + 1], Math.min(f[i + 4], f[i + 7])), high = top(f, i);
            for (int n = (int) Math.ceil(low / rise); n * rise < high; n++) {
                boolean started = false;
                for (int k = 0; k < 9; k += 3) {
                    int a = i + k, b = i + (k + 3) % 9;
                    float y = n * rise;
                    if (f[a + 1] < y == f[b + 1] < y) continue;
                    float t = (y - f[a + 1]) / (f[b + 1] - f[a + 1]), x = p.px(DrcExtend.lerp(f[a], f[b], t)), z = p.py(DrcExtend.lerp(f[a + 2], f[b + 2], t));
                    if (started) out.lineTo(x, z);
                    else out.moveTo(x, z);
                    started = true;
                }
            }
        }
        return out;
    }

    private static final class Storeys {
        static final int OWN = 0, HIGH = 1, OVER = 2, OTHER = 3;
        static final float SLACK = 1;
        private static final float GAP = 6, CLEAR = 1.5f, STEP = 2.6f, OBSTACLE_UP = 3.4f, SHARE = .3f, FINE = .5f;
        private static final int LEAST = 25, MOST = 6;
        private final LevelMap.Room r;
        private final float x0, z0;
        private final int w, d;
        private final int[] first, face;
        private final float[] high, base;
        float[] cuts = {};
        int floors;

        Storeys(LevelMap.Room room) {
            r = room;
            float[] f = r.floor;
            base = new float[f.length / 9];
            RectF e = new RectF(Float.MAX_VALUE, Float.MAX_VALUE, -Float.MAX_VALUE, -Float.MAX_VALUE);
            for (int i = 0; i < base.length; i++) {
                base[i] = Math.min(f[9 * i + 1], Math.min(f[9 * i + 4], f[9 * i + 7])) - (r.kinds[i] == LevelMap.OBSTACLE ? OBSTACLE_UP : 0);
                if (!liquid(r.kinds[i])) for (int k = 0; k < 9; k += 3) reach(e, f[9 * i + k], f[9 * i + k + 2], 0);
            }
            x0 = e.left;
            z0 = e.top;
            w = e.left > e.right ? 0 : (int) e.width() + 1;
            d = e.left > e.right ? 0 : (int) e.height() + 1;
            first = new int[w * d + 1];
            int[] cell = new int[1024], by = new int[1024];
            float[] y = new float[1024];
            int n = 0;
            for (int i = 0; i < base.length; i++) {
                if (liquid(r.kinds[i])) continue;
                int a = 9 * i;
                float ax = f[a] - x0, az = f[a + 2] - z0, bx = f[a + 3] - x0, bz = f[a + 5] - z0, cx = f[a + 6] - x0, cz = f[a + 8] - z0;
                float all = (bx - ax) * (cz - az) - (bz - az) * (cx - ax);
                int left = (int) Math.min(ax, Math.min(bx, cx)), right = (int) Math.max(ax, Math.max(bx, cx)), up = (int) Math.min(az, Math.min(bz, cz)), down = (int) Math.max(az, Math.max(bz, cz));
                boolean hit = false;
                for (int j = up; j <= down && all != 0; j++)
                    for (int k = left; k <= right; k++) {
                        float px = k + .5f - ax, pz = j + .5f - az, v = (px * (cz - az) - pz * (cx - ax)) / all, t = ((bx - ax) * pz - (bz - az) * px) / all;
                        if (v < 0 || t < 0 || v + t > 1) continue;
                        hit = true;
                        if (n == cell.length) {
                            cell = java.util.Arrays.copyOf(cell, 2 * n);
                            by = java.util.Arrays.copyOf(by, 2 * n);
                            y = java.util.Arrays.copyOf(y, 2 * n);
                        }
                        cell[n] = j * w + k;
                        by[n] = i;
                        y[n++] = f[a + 1] + v * (f[a + 4] - f[a + 1]) + t * (f[a + 7] - f[a + 1]) - (r.kinds[i] == LevelMap.OBSTACLE ? OBSTACLE_UP : 0);
                    }
                if (hit) continue;
                if (n == cell.length) {
                    cell = java.util.Arrays.copyOf(cell, 2 * n);
                    by = java.util.Arrays.copyOf(by, 2 * n);
                    y = java.util.Arrays.copyOf(y, 2 * n);
                }
                cell[n] = (int) ((az + bz + cz) / 3) * w + (int) ((ax + bx + cx) / 3);
                by[n] = i;
                y[n++] = base[i];
            }
            for (int i = 0; i < n; i++) first[cell[i] + 1]++;
            for (int c = 0; c < w * d; c++) first[c + 1] += first[c];
            face = new int[n];
            high = new float[n];
            int[] used = new int[w * d];
            for (int i = 0; i < n; i++) {
                int c = cell[i], at = first[c] + used[c]++;
                while (at > first[c] && high[at - 1] > y[i]) {
                    high[at] = high[at - 1];
                    face[at] = face[--at];
                }
                high[at] = y[i];
                face[at] = by[i];
            }
            for (int c = 0; c < w * d; c++) if (next(c, first[c]) < first[c + 1]) floors++;
            divide();
        }

        private int next(int c, int e) {
            while (e < first[c + 1] && !ground(r.kinds[face[e]])) e++;
            return e;
        }

        void top(double[] size) {
            for (int c = 0; c < w * d; c++) {
                int best = -1;
                for (int e = next(c, first[c]); e < first[c + 1]; e = next(c, e + 1)) if (best < 0 || high[e] > high[best] + .3f || face[e] > face[best]) best = e;
                if (best >= 0) size[r.kinds[face[best]]]++;
            }
        }

        private void divide() {
            if (high.length == 0) return;
            float lo = Float.MAX_VALUE, hi = -Float.MAX_VALUE;
            for (float y : high) {
                lo = Math.min(lo, y);
                hi = Math.max(hi, y);
            }
            int bins = (int) ((hi - lo) / FINE) + 2;
            float[] level = new float[bins];
            for (int e = 0; e < high.length; e++)
                for (int b = Math.max(0, (int) ((high[e] - lo - SLACK) / FINE)); b <= Math.min(bins - 1, (high[e] - lo + SLACK) / FINE); b++) level[b] += .25f;
            while (cuts.length < MOST) {
                int[] over = new int[bins + 1];
                for (int c = 0; c < w * d; c++)
                    for (int e = next(c, first[c]), o; (o = next(c, Math.min(e + 1, first[c + 1]))) < first[c + 1]; e = o) {
                        if (high[o] - high[e] <= GAP) continue;
                        boolean cut = false;
                        for (float y : cuts) cut |= y > high[e] && y < high[o];
                        if (cut) continue;
                        over[(int) Math.ceil((high[e] + CLEAR - lo) / FINE)]++;
                        over[(int) ((high[o] - CLEAR - lo) / FINE) + 1]--;
                    }
                int from = -1, to = -1;
                float best = -Float.MAX_VALUE;
                for (int b = 0, now = 0; b < bins; b++) {
                    now += over[b];
                    float worth = now - level[b];
                    if (now < LEAST || worth < best) continue;
                    if (worth > best) from = b;
                    else if (to != b - 1) continue;
                    best = worth;
                    to = b;
                }
                if (from < 0) return;
                cuts = java.util.Arrays.copyOf(cuts, cuts.length + 1);
                cuts[cuts.length - 1] = lo + (from + to) / 2f * FINE;
                java.util.Arrays.sort(cuts);
            }
        }

        private int under(float x, float y, float z) {
            int cx = (int) Math.floor(x - x0), cz = (int) Math.floor(z - z0);
            for (int far = 0; far < 3; far++) {
                int best = -1;
                for (int j = Math.max(0, cz - far); j <= Math.min(d - 1, cz + far); j++)
                    for (int k = Math.max(0, cx - far); k <= Math.min(w - 1, cx + far); k++) {
                        if (Math.max(Math.abs(j - cz), Math.abs(k - cx)) != far) continue;
                        int c = j * w + k;
                        for (int e = next(c, first[c]); e < first[c + 1] && high[e] <= y + CLEAR; e = next(c, e + 1)) if (best < 0 || high[e] > high[best]) best = e;
                    }
                if (best >= 0) return best;
            }
            return -1;
        }

        int storey(float x, float y, float z, int was, float slack) {
            if (cuts.length == 0) return 0;
            int e = under(x, y, z), k = Math.min(was, cuts.length);
            float at = e < 0 || y - high[e] > IN_AIR ? y : high[e];
            while (k < cuts.length && at > cuts[k] + slack) k++;
            while (k > 0 && at < cuts[k - 1] - slack) k--;
            return k;
        }

        boolean hides(Plan p, float x, float y, float z) {
            if (cuts.length == 0) return false;
            int e = under(x, y, z);
            if (e < 0) return false;
            if (p.fate != null && p.fate[face[e]] != OWN) return p.fate[face[e]] != HIGH;
            int c = java.util.Arrays.binarySearch(first, e);
            if (c < 0) c = -c - 2;
            while (first[c + 1] <= e) c++;
            for (int o = next(c, e + 1); o < first[c + 1]; o = next(c, o + 1)) if (high[o] - high[e] > GAP && (p.fate == null || p.fate[face[o]] == OWN)) return true;
            return false;
        }

        byte[] fate(int k) {
            int n = base.length;
            int[] part = new int[n], size = new int[n], over = new int[n];
            byte[] fate = new byte[n];
            boolean[] covers = new boolean[n];
            for (int i = 0; i < n; i++) part[i] = i;
            for (int j = 0; j < d; j++)
                for (int i = 0; i < w; i++) {
                    int c = j * w + i;
                    for (int e = first[c]; e < first[c + 1]; e++) {
                        if (base[face[e]] <= cuts[k]) continue;
                        for (int near = 0; near < 3; near++) {
                            if (near == 1 && i + 1 == w || near == 2 && j + 1 == d) continue;
                            int o = near == 0 ? c : near == 1 ? c + 1 : c + w;
                            for (int q = first[o]; q < first[o + 1]; q++)
                                if (base[face[q]] > cuts[k] && Math.abs(high[q] - high[e]) < STEP) part[root(part, face[q])] = root(part, face[e]);
                        }
                    }
                }
            for (int c = 0; c < w * d; c++) {
                float under = Float.MAX_VALUE;
                for (int e = next(c, first[c]); e < first[c + 1]; e = next(c, e + 1)) {
                    int t = face[e];
                    if (base[t] <= cuts[k]) {
                        under = Math.min(under, high[e]);
                        continue;
                    }
                    int all = root(part, t);
                    size[all]++;
                    if (high[e] - under <= GAP) continue;
                    over[all]++;
                    covers[t] = true;
                }
            }
            for (int i = 0; i < n; i++) {
                if (base[i] <= cuts[k] || liquid(r.kinds[i])) continue;
                int all = root(part, i);
                fate[i] = (byte) (over[all] > SHARE * size[all] ? OTHER : covers[i] ? OVER : HIGH);
            }
            return fate;
        }

        private static int root(int[] part, int i) {
            while (part[i] != i) i = part[i] = part[part[i]];
            return i;
        }
    }

    private static int mix(int a, int b, float t) {
        int out = 0;
        for (int k = 0; k < 24; k += 8) out |= Math.round(DrcExtend.lerp(a >> k & 255, b >> k & 255, t)) << k;
        return out;
    }

    private static float cellW(LevelMap m, float w, float u) {
        int n = 1;
        for (LevelMap.Room r : m.rooms) n = Math.max(n, r.column + 1);
        return Math.min(w / n, 300 * u);
    }

    private static float cellH(LevelMap m, float h, float u) {
        int n = 1;
        for (LevelMap.Room r : m.rooms) n = Math.max(n, r.row + 1);
        return Math.min(h / n, 200 * u);
    }

    private static float middleX(LevelMap m, LevelMap.Room r, float w, float u) {
        int n = 1;
        for (LevelMap.Room o : m.rooms) n = Math.max(n, o.column + 1);
        return w / 2 + (r.column + .5f - n / 2f) * cellW(m, w, u);
    }

    private static float middleY(LevelMap m, LevelMap.Room r, float h, float u) {
        int n = 1;
        for (LevelMap.Room o : m.rooms) n = Math.max(n, o.row + 1);
        return h / 2 + (r.row + .5f - n / 2f) * cellH(m, h, u);
    }

    private Plan overview(Scene s, LevelMap.Room current, Set<String> known, float w, float h, float u) {
        Plan p = new Plan();
        p.image = Bitmap.createBitmap(Math.max(1, (int) w), Math.max(1, (int) h), Bitmap.Config.ARGB_8888);
        Canvas c = new Canvas(p.image);
        Paint dot = new Paint(Paint.ANTI_ALIAS_FLAG), q = new Paint(Paint.FILTER_BITMAP_FLAG);
        dot.setColor(PATH);
        LevelMap m = s.map;
        float cw = cellW(m, w, u) * .84f, ch = cellH(m, h, u) * .8f;
        int[] own = FLOOR[s.area], pale = {mix(own[0], 0xFFFFFF, .4f), own[1], mix(own[2], 0xFFFFFF, .3f)};
        Map<LevelMap.Room, Bitmap> images = new HashMap<>();
        Map<LevelMap.Room, int[]> pixels = new HashMap<>();
        boolean back = behind(current);
        for (LevelMap.Room r : m.rooms) {
            if (behind(r) != back || !spoilers && !known.contains(r.id)) continue;
            int[] tones = r == current ? own : pale;
            Bitmap b = plan(r, s.extent.get(r), tones, cw, ch, 5 * u, 5 * u, 0, u, 5, u, s.usual, null, 0).image;
            int[] px = pixels(b);
            int n = 0;
            for (int v : px) if (v >>> 24 > 128) n++;
            if (n < 80 * u * u) {
                Paint place = new Paint(Paint.ANTI_ALIAS_FLAG);
                Canvas o = new Canvas(b);
                place.setColor(0xFF000000 | tones[2]);
                o.drawCircle(b.getWidth() / 2f, b.getHeight() / 2f, 11 * u, place);
                place.setColor(0xFF000000 | mix(tones[0], tones[1], .5f));
                o.drawCircle(b.getWidth() / 2f, b.getHeight() / 2f, 9.5f * u, place);
                px = pixels(b);
            }
            images.put(r, b);
            pixels.put(r, px);
            float x = middleX(m, r, w, u) - cw / 2, y = middleY(m, r, h, u) - ch / 2;
            float[] corner = {x + cw / 2, y + ch / 2, x + cw / 2, y + ch / 2};
            float right = -Float.MAX_VALUE, left = -Float.MAX_VALUE;
            for (int i = 0; i < px.length; i++) {
                if (px[i] >>> 24 <= 128) continue;
                int i0 = i % b.getWidth(), i1 = i / b.getWidth();
                if (i0 - i1 > right) {
                    right = i0 - i1;
                    corner[0] = x + i0;
                    corner[1] = y + i1;
                }
                if (-i0 - i1 > left) {
                    left = -i0 - i1;
                    corner[2] = x + i0;
                    corner[3] = y + i1;
                }
            }
            p.corners.put(r, corner);
        }
        Set<LevelMap.Room> hinted = new HashSet<>();
        LevelMap.Room[] pipe = null;
        for (int[] l : m.links) {
            LevelMap.Room a = m.rooms[l[0]], b = m.rooms[l[1]];
            if (behind(a) != behind(b)) {
                pipe = behind(a) == back ? new LevelMap.Room[] {a, b} : new LevelMap.Room[] {b, a};
                continue;
            }
            if (behind(a) != back) continue;
            if (!images.containsKey(a) && !images.containsKey(b)) continue;
            if (!images.containsKey(a)) hinted.add(a);
            if (!images.containsKey(b)) hinted.add(b);
            float[] from = {middleX(m, a, w, u), middleY(m, a, h, u)}, to = {middleX(m, b, w, u), middleY(m, b, h, u)};
            float[] start = end(images.get(a), pixels.get(a), from, to, u), stop = end(images.get(b), pixels.get(b), to, from, u);
            int n = Math.max(1, (int) (Math.hypot(start[0] - stop[0], start[1] - stop[1]) / (11 * u)));
            for (int i = 0; i <= n; i++) c.drawCircle(DrcExtend.lerp(start[0], stop[0], i / (float) n), DrcExtend.lerp(start[1], stop[1], i / (float) n), 2.6f * u, dot);
        }
        for (LevelMap.Room r : m.rooms) {
            float x = middleX(m, r, w, u), y = middleY(m, r, h, u);
            Bitmap b = images.get(r);
            if (b == null) {
                if (hinted.contains(r) && GameFont.covers("?")) image(c, text("?", 44 * u, 0xFFFFFF, 0), x, y, 44 * u, .5f, .5f, q);
                continue;
            }
            if (r == current) {
                Paint halo = new Paint();
                halo.setColorFilter(new android.graphics.PorterDuffColorFilter(0xFFFFFAEB, android.graphics.PorterDuff.Mode.SRC_ATOP));
                for (int i = 0; i < 12; i++) c.drawBitmap(b, x - cw / 2 + 3 * u * (float) Math.cos(i * Math.PI / 6), y - ch / 2 + 3 * u * (float) Math.sin(i * Math.PI / 6), halo);
            }
            c.drawBitmap(b, x - cw / 2, y - ch / 2, q);
        }
        if (pipe != null && images.containsKey(pipe[0])) {
            boolean seen = spoilers || known.contains(pipe[1].id);
            int[] far = {mix(own[0], PAPER, .6f), mix(own[1], PAPER, .5f), mix(own[2], PAPER, .5f)};
            if (seen) beyond(p, c, plan(pipe[1], s.extent.get(pipe[1]), far, cw * .5f, ch * .55f, 5 * u, 5 * u, 0, u, 5, u, s.usual, null, 0).image, true, images.get(pipe[0]), pixels.get(pipe[0]), middleX(m, pipe[0], w, u), middleY(m, pipe[0], h, u), u, dot, q);
            else if (GameFont.covers("?")) beyond(p, c, text("?", 40 * u, 0xFFFFFF, 0), false, images.get(pipe[0]), pixels.get(pipe[0]), middleX(m, pipe[0], w, u), middleY(m, pipe[0], h, u), u, dot, q);
        }
        return p;
    }

    private static boolean behind(LevelMap.Room r) { return r != null && r.front >= 0; }

    private static void beyond(Plan p, Canvas c, Bitmap b, boolean seen, Bitmap from, int[] shape, float x, float y, float u, Paint dot, Paint q) {
        Rect solid = solid(b, 128);
        float k = seen ? 1 : 40 * u / b.getHeight(), wide = solid.width() * k, high = solid.height() * k, best = Float.MAX_VALUE;
        int[] taken = pixels(p.image);
        float[] start = null, at = null;
        for (int turn = 0; turn < 16; turn++) {
            float dx = (float) Math.cos(turn * Math.PI / 8), dy = (float) Math.sin(turn * Math.PI / 8);
            float[] edge = end(from, shape, new float[] {x, y}, new float[] {x + 1000 * dx, y + 1000 * dy}, u);
            float away = 30 * u + Math.min(wide / 2 / Math.max(.01f, Math.abs(dx)), high / 2 / Math.max(.01f, Math.abs(dy)));
            float mx = edge[0] + dx * away, my = edge[1] + dy * away, cost = 0;
            for (float j = my - high / 2 - 8 * u; j <= my + high / 2 + 8 * u; j += 4 * u)
                for (float i = mx - wide / 2 - 8 * u; i <= mx + wide / 2 + 8 * u; i += 4 * u) {
                    if (i < 0 || j < 0 || i >= p.image.getWidth() || j >= p.image.getHeight()) cost += 5;
                    else if (taken[(int) j * p.image.getWidth() + (int) i] >>> 24 > 0) cost++;
                    for (float[] o : p.corners.values()) if (Math.min(Math.hypot(i - o[0], j - o[1]), Math.hypot(i - o[2], j - o[3])) < 14 * u) cost++;
                }
            if (cost >= best) continue;
            best = cost;
            start = edge;
            at = new float[] {mx, my, dx, dy};
        }
        for (int i = 0; i < 3; i++) c.drawCircle(start[0] + at[2] * i * 10 * u, start[1] + at[3] * i * 10 * u, 2.6f * u, dot);
        RectF to = new RectF(at[0] - wide / 2 - solid.left * k, at[1] - high / 2 - solid.top * k, 0, 0);
        to.right = to.left + b.getWidth() * k;
        to.bottom = to.top + b.getHeight() * k;
        c.drawBitmap(b, null, to, q);
        if (seen) p.beyond = new float[] {at[0] + wide / 2, at[1] - high / 2};
    }

    private static int[] pixels(Bitmap b) {
        int[] px = new int[b.getWidth() * b.getHeight()];
        b.getPixels(px, 0, b.getWidth(), 0, 0, b.getWidth(), b.getHeight());
        return px;
    }

    private static float[] end(Bitmap b, int[] px, float[] from, float[] to, float u) {
        float far = Math.max(1, (float) Math.hypot(to[0] - from[0], to[1] - from[1])), dx = (to[0] - from[0]) / far, dy = (to[1] - from[1]) / far, last = 18 * u;
        if (b != null) {
            int w = b.getWidth(), h = b.getHeight();
            last = -1;
            for (int t = 0; t < far; t++) {
                int x = (int) (w / 2f + dx * t), y = (int) (h / 2f + dy * t);
                if (x < 0 || y < 0 || x >= w || y >= h) break;
                if (px[y * w + x] >>> 24 > 128) last = t;
            }
            if (last < 0) {
                float best = Float.MAX_VALUE;
                int at = 0;
                for (int i = 0; i < px.length; i++) {
                    float d = (float) Math.hypot(i % w - w / 2f, i / w - h / 2f);
                    if (px[i] >>> 24 <= 128 || d >= best) continue;
                    best = d;
                    at = i;
                }
                return new float[] {from[0] + at % w - w / 2f, from[1] + at / w - h / 2f};
            }
        }
        last = Math.min(far / 2, last + 7 * u);
        return new float[] {from[0] + dx * last, from[1] + dy * last};
    }

    void draw(Canvas c, float dt) {
        if (page != null) fit(c.getWidth(), c.getHeight());
        if (still != null) {
            c.drawBitmap(still, 0, 0, null);
            return;
        }
        if (!drawn()) {
            c.drawColor(0xFF000000 | PAPER);
            bare = System.nanoTime();
            return;
        }
        Scene s = scene;
        float u = unit;
        c.drawBitmap(s.back, 0, 0, null);
        climb(s, dt);
        long now = now();
        if (now != stamped) plans();
        if (now != stamped || room != stampedRoom || level != stampedLevel) {
            stamped = now;
            stampedRoom = room;
            stampedLevel = level;
            stamps.clear();
            layout();
            if (room != null) mark(s, u);
            if (level != null) stampLevel(s, u);
            stampTop(s, u);
            stampCounters(s, u);
        }
        drawRoom(c, s, u, dt);
        if (level != null) {
            open(c, MARGIN, LEVEL_Y, right() - MARGIN - side() - 14, bottom() - LEVEL_Y);
            c.drawBitmap(level.image, 0, 0, paint);
            c.restore();
        }
        for (int i = 0; i < stamps.size(); i++) {
            Stamp t = stamps.get(i);
            if (t.turn != 0) {
                c.save();
                c.rotate(t.turn, t.at.centerX(), t.at.centerY());
            }
            c.drawBitmap(t.image, t.from, t.at, t.paint);
            if (t.turn != 0) c.restore();
        }
        long since = System.nanoTime() - bare;
        if (since < UNCOVER) c.drawColor((int) (255 * (UNCOVER - since) / UNCOVER) << 24 | PAPER);
    }

    private long now() {
        LevelMap m = scene.map;
        long k = pressed + 2;
        for (boolean b : shown) k = 31 * k + (b ? 1 : 0);
        for (LevelMap.Room r : m.rooms) {
            for (LevelMap.Mark o : r.marks) k = 31 * k + (state.flag(o.flag) ? 1 : 0) + (o.matters(state) ? 2 : 0);
            for (LevelMap.Pipe o : r.pipes) k = 31 * k + (o.matters(state) ? 1 : 0);
            for (LevelMap.Pipe o : r.bars) k = 31 * k + (o.matters(state) ? 1 : 0);
            k = 31 * k + (sought(r) ? 1 : 0);
            k = 31 * k + (heals(r) ? 1 : 0);
        }
        for (LevelMap.Toad t : m.toads) k = 31 * k + (t.matters(state) ? 1 : 0);
        for (int f : m.cards) k = 31 * k + (state.flag(f) ? 1 : 0);
        return 31 * k + (state.flag(m.bigStar) ? 1 : 0);
    }

    private void open(Canvas c, float x, float y, float w, float h) {
        set(panel, x + 22, y + 20, w - 44, h - 64);
        c.save();
        c.clipRect(panel);
        c.translate(panel.left, panel.top);
    }

    private static String toad(char kind) {
        int i = "NRBVYG".indexOf(kind);
        return i < 0 ? null : "Bln." + "001238".charAt(i);
    }

    private static String[] figure(char kind) {
        int i = FIGURE_KINDS.indexOf(kind);
        return i >= 0 ? FIGURES[i] : kind > 0 && kind <= ITEMS.length ? ITEMS[kind - 1] : null;
    }

    private void drawRoom(Canvas c, Scene s, float u, float dt) {
        Plan p = room;
        open(c, MARGIN, ROOM_Y, right() - MARGIN, ROOM_H);
        float w = panel.width(), h = panel.height();
        if (state.placed() && p.of == here) {
            float x = Math.max(20 * u, Math.min(p.image.getWidth() - 20 * u, p.px(state.x()))), y = Math.max(60 * u, Math.min(p.image.getHeight() - 10 * u, p.py(marioZ(p.of)))), k = mx == LOST ? 1 : Math.min(1, dt * 12);
            mx = mx == LOST ? x : DrcExtend.lerp(mx, x, k);
            mz = k == 1 ? y : DrcExtend.lerp(mz, y, k);
        }
        float seenX = mx == LOST ? p.image.getWidth() / 2f : mx, seenY = mx == LOST ? p.image.getHeight() / 2f : mz;
        float left = -slide(seenX - w / 2, p.image.getWidth() - w), top = -slide(seenY - h * .55f, p.image.getHeight() - h);
        c.translate(left, top);
        if (before != null) c.drawBitmap(before.image, 0, 0, paint);
        paint.setAlpha(before == null ? 255 : Math.round(255 * fade));
        c.drawBitmap(p.image, 0, 0, paint);
        paint.setAlpha(255);
        c.restore();
        c.save();
        c.translate(panel.left + left, panel.top + top);
        bars(c, 11 * u, 0xFFFFFFFF);
        bars(c, 6 * u, PATH);
        c.restore();
        if (mx != LOST) {
            c.save();
            c.translate(panel.left + left, panel.top + top);
            image(c, s.art.get(MARIO), mx, mz, MARIO_TALL * u, .5f, .9f, paint, at);
            c.restore();
        }
        if ((peopleIn -= dt) <= 0) {
            peopleIn = PEOPLE_EVERY;
            for (crowd(s, p, u); crowd > GROUPS && gather < 10; crowd(s, p, u)) gather *= 1.3f;
        }
        open(c, MARGIN, ROOM_Y, right() - MARGIN, ROOM_H);
        c.translate(left, top);
        place(p, u, dt);
        points(c, ends, 20 * u, 0xFFFFFFFF);
        points(c, ends, 14 * u, PATH);
        points(c, dots, 9 * u, 0xFFFFFFFF);
        points(c, dots, 5.2f * u, PATH);
        for (int i = 0; i < markers.size(); i++) show(c, markers.get(i), u);
        for (int i = 0; i < crowd; i++) show(c, people.get(i), u);
        if (p.edges != null) {
            c.translate(-left, -top);
            float pad = 15 * u;
            edge(c, p.edges[0], 0, 0, -left - pad, u);
            edge(c, p.edges[1], w - p.edges[1].getWidth(), 0, p.image.getWidth() + left - w - pad, u);
            edge(c, p.edges[2], 0, 0, -top - pad, u);
            edge(c, p.edges[3], 0, h - p.edges[3].getHeight(), p.image.getHeight() + top - h - pad, u);
        }
        c.restore();
    }

    private void bars(Canvas c, float wide, int colour) {
        if (bars.length == 0) return;
        dotted.setStrokeCap(Paint.Cap.SQUARE);
        dotted.setStrokeWidth(wide);
        dotted.setColor(colour);
        for (int i = 0; i < bars.length; i += 4) c.drawLine(bars[i], bars[i + 1], bars[i + 2], bars[i + 3], dotted);
    }

    private void points(Canvas c, float[] at, float wide, int colour) {
        if (at.length == 0) return;
        dotted.setStrokeCap(Paint.Cap.ROUND);
        dotted.setStrokeWidth(wide);
        dotted.setColor(colour);
        c.drawPoints(at, dotted);
    }

    private void edge(Canvas c, Bitmap b, float x, float y, float hidden, float u) {
        if (hidden <= 0) return;
        paint.setAlpha(Math.round(255 * Math.min(1, hidden / (40 * u))));
        c.drawBitmap(b, x, y, paint);
        paint.setAlpha(255);
    }

    private static float slide(float at, float room) { return room <= 0 ? room / 2 : Math.max(0, Math.min(room, at)); }

    private void mark(Scene s, float u) {
        Plan p = room;
        Storeys g = s.storeys.get(p.of);
        List<Marker> old = p.of == marked ? new ArrayList<>(markers) : new ArrayList<>();
        marked = p.of;
        float reach = PIN * u, floor = g.floors * p.scale * p.scale;
        while (reach < 3 * PIN * u) {
            markers.clear();
            int n = spots(s, p, g, reach, u);
            if (n <= CROWD || n * .785f * PIN * PIN * u * u <= CROWDED * floor) break;
            reach *= 1.2f;
        }
        for (LevelMap.Mark m : p.of.marks) {
            if (m.y <= LOST || !m.matters(state)) continue;
            float x = p.px(m.x), y = p.py(m.z);
            boolean got = state.flag(m.flag);
            int n = markers.size();
            if (m.kind == LevelMap.EXIT) {
                Marker k = marker(s.art.get(EXIT), x, y, 26 * u, .5f, .5f);
                k.turn = 135 - Math.round(m.angle / 45) * 45;
                k.exit = true;
                k.door = m;
                markers.add(k);
            }
            if (m.kind == LevelMap.THING && shown[2] && spoilers && !got) markers.add(marker(s.art.get(UNKNOWN), x, y, 54 * u, .6f, .95f));
            if (m.kind == LevelMap.STAR && (spoilers || got)) markers.add(marker(star(s, m, got), x, y, 44 * u, .5f, .5f));
            if (m.kind == LevelMap.SAVE && s.art.containsKey(SAVE)) {
                Marker k = marker(s.art.get(SAVE), x, y, 32 * u, .5f, .5f);
                k.heart = true;
                k.paint = lit;
                markers.add(k);
            }
            if (m.kind == LevelMap.BONUS && !got && s.art.containsKey(BONUS)) markers.add(marker(s.art.get(BONUS), x, y, 54 * u, .6f, .95f));
            if (m.kind == LevelMap.HIDING && shown[0] && spoilers) markers.add(marker(s.art.get(toad(m.colour)), x, y, 60 * u, .6f, .95f));
            if (markers.size() > n) markers.get(n).faint = g.hides(p, m.x, m.y, m.z);
        }
        int gates = 0;
        for (LevelMap.Pipe k : p.of.bars) if (k.matters(state)) gates++;
        bars = new float[4 * gates];
        for (LevelMap.Pipe k : p.of.bars) {
            if (!k.matters(state)) continue;
            int i = 4 * --gates;
            bars[i] = p.px(k.from[0]);
            bars[i + 1] = p.py(k.from[2]);
            bars[i + 2] = p.px(k.to[0]);
            bars[i + 3] = p.py(k.to[2]);
        }
        int pipes = 0;
        for (LevelMap.Pipe k : p.of.pipes) if (k.matters(state)) pipes++;
        ends = new float[4 * pipes];
        List<Float> way = new ArrayList<>();
        for (LevelMap.Pipe k : p.of.pipes) {
            if (!k.matters(state)) continue;
            int i = 4 * --pipes;
            float x = ends[i] = p.px(k.from[0]), y = ends[i + 1] = p.py(k.from[2]), dx = (ends[i + 2] = p.px(k.to[0])) - x, dy = (ends[i + 3] = p.py(k.to[2])) - y;
            int n = (int) (Math.hypot(dx, dy) / (11 * u));
            for (int j = 1; j < n; j++) {
                way.add(x + dx * j / n);
                way.add(y + dy * j / n);
            }
        }
        dots = new float[way.size()];
        for (int i = 0; i < dots.length; i++) dots[i] = way.get(i);
        for (Marker k : markers) {
            float x = Math.max(PIN * u, Math.min(p.image.getWidth() - PIN * u, k.x)), y = Math.max(PIN * u, Math.min(p.image.getHeight() - PIN * u, k.y));
            if (Math.hypot(x - k.x, y - k.y) > PIN * u) {
                k.x = x;
                k.y = y;
                k.faint = true;
            }
            for (int i = 0; i < markers.size() && k.exit; i++) {
                Marker o = markers.get(i);
                float gap = (k.tall + o.tall) / 2, edge = k.tall / 2;
                if (!o.spot || Math.hypot(o.x - k.x, o.y - k.y) >= gap) continue;
                float ahead = (k.x - o.x) * k.outX() + (k.y - o.y) * k.outY(), besideX = k.x - o.x - ahead * k.outX(), besideY = k.y - o.y - ahead * k.outY();
                float out = (float) Math.sqrt(Math.max(0, gap * gap - besideX * besideX - besideY * besideY));
                k.x = Math.max(edge, Math.min(p.image.getWidth() - edge, o.x + besideX + k.outX() * out));
                k.y = Math.max(edge, Math.min(p.image.getHeight() - edge, o.y + besideY + k.outY() * out));
                float back = k.back(o.x, o.y, gap);
                o.x -= k.outX() * back;
                o.y -= k.outY() * back;
            }
            if (k.spot && k.n > 1) {
                k.tall *= 1.25f;
                k.count = text(Integer.toString(k.n), k.tall * .85f, NIGHT, 0xFFFFFF);
            }
        }
        signs(s, p, u);
        for (Marker k : markers) {
            k.reach = k.tall / 2;
            k.strength = k.faint ? FAINT : 1;
            for (Marker o : old)
                if (o.icon == k.icon && Math.hypot(o.x - k.x, o.y - k.y) < PIN * u) {
                    k.shownX = o.shownX;
                    k.shownY = o.shownY;
                    k.strength = o.strength;
                }
        }
    }

    private void signs(Scene s, Plan p, float u) {
        float tall = SIGN_TALL * u, apart = SIGN_GAP * u;
        List<Marker> doors = new ArrayList<>(), row = new ArrayList<>();
        for (Marker k : markers) if (k.exit) doors.add(k);
        for (Marker k : doors) {
            row.clear();
            float wide = -apart;
            for (LevelMap.Mark m : p.of.marks) {
                if (m.kind != LevelMap.DOOR || m.x != k.door.x || m.y != k.door.y || m.z != k.door.z || !m.matters(state) || sign(m.colour) == null) continue;
                Marker o = marker(s.art.get(sign(m.colour)), 0, 0, tall, .5f, .5f);
                o.faint = k.faint;
                row.add(o);
                wide += o.wide() + apart;
            }
            if (row.isEmpty()) continue;
            float w = p.image.getWidth(), h = p.image.getHeight(), least = Float.MAX_VALUE, bestX = 0, bestY = 0;
            for (int turn = 0; turn < 3; turn++) {
                float dx = turn == 0 ? k.outX() : turn == 1 ? k.outY() : -k.outY(), dy = turn == 0 ? k.outY() : turn == 1 ? -k.outX() : k.outX();
                float away = Math.min(((k.tall + wide) / 2 + apart) / Math.max(.01f, Math.abs(dx)), ((k.tall + tall) / 2 + apart) / Math.max(.01f, Math.abs(dy)));
                float x = Math.max(wide / 2, Math.min(w - wide / 2, k.x + dx * away)), y = Math.max(tall / 2, Math.min(h - tall / 2, k.y + dy * away));
                float cost = turn;
                if (turn > 0) cost += covered(k, x, y, wide, tall);
                for (Marker o : markers) if (o != k) cost += covered(o, x, y, wide, tall);
                if (cost >= least) continue;
                least = cost;
                bestX = x;
                bestY = y;
            }
            float back = Math.max(0, k.tall / 2 + apart / 2 - Math.max(Math.abs(bestX - k.x) - wide / 2, Math.abs(bestY - k.y) - tall / 2));
            k.x -= k.outX() * back;
            k.y -= k.outY() * back;
            float x = bestX - wide / 2;
            for (Marker o : row) {
                o.x = x + o.wide() / 2;
                o.y = bestY;
                x += o.wide() + apart;
            }
            markers.addAll(row);
        }
        for (LevelMap.Mark m : p.of.marks) {
            boolean find = m.kind == LevelMap.FIND && spoilers && shown[m.colour == 'S' ? 1 : 2] && !state.flag(m.flag);
            if (!find && m.kind != LevelMap.SITE || m.y <= LOST || !m.matters(state) || sign(m.colour) == null) continue;
            Marker k = marker(s.art.get(sign(m.colour)), p.px(m.x), p.py(m.z), m.colour == 'S' ? PIN * u : tall, .5f, .5f);
            if (find && again(k, u)) continue;
            float least = Float.MAX_VALUE, x = Math.max(tall / 2, Math.min(p.image.getWidth() - tall / 2, k.x)), y = Math.max(tall / 2, Math.min(p.image.getHeight() - tall / 2, k.y));
            for (int turn = 0; turn < 5; turn++) {
                float tryX = x + (turn == 3 ? -tall : turn == 4 ? tall : 0), tryY = y + (turn == 1 ? -tall : turn == 2 ? tall : 0), cost = turn;
                if (tryX < tall / 2 || tryY < tall / 2 || tryX > p.image.getWidth() - tall / 2 || tryY > p.image.getHeight() - tall / 2) continue;
                for (Marker o : markers) cost += covered(o, tryX, tryY, k.wide(), tall);
                if (cost >= least) continue;
                least = cost;
                k.x = tryX;
                k.y = tryY;
            }
            k.faint = s.storeys.get(p.of).hides(p, m.x, m.y, m.z);
            markers.add(k);
        }
    }

    private boolean again(Marker k, float u) {
        for (Marker o : markers)
            if (o.icon == k.icon && Math.hypot(o.x - k.x, o.y - k.y) < k.tall) {
                o.count = text(Integer.toString(++o.n), 34 * u, 0xFFFFFF, 0);
                return true;
            }
        return false;
    }

    private static float covered(Marker o, float x, float y, float wide, float tall) {
        float w = Math.min(o.x + o.wide() / 2, x + wide / 2) - Math.max(o.x - o.wide() / 2, x - wide / 2), h = Math.min(o.y + o.tall / 2, y + tall / 2) - Math.max(o.y - o.tall / 2, y - tall / 2);
        return w <= 0 || h <= 0 ? 0 : 100 * w * h / Math.min(wide * tall, o.wide() * o.tall);
    }

    private int spots(Scene s, Plan p, Storeys g, float reach, float u) {
        int n = 0;
        for (LevelMap.Mark m : p.of.marks) {
            if (m.kind != LevelMap.SPOT || m.y <= LOST || state.flag(m.flag) || !m.matters(state) || !shown[1]) continue;
            float x = p.px(m.x), y = p.py(m.z);
            int storey = g.storey(m.x, m.y, m.z, 0, 0);
            boolean faint = g.hides(p, m.x, m.y, m.z);
            Marker k = joined(markers, n, s.art.get(SPOT), x, y, reach, storey);
            if (k == null) {
                k = marker(s.art.get(SPOT), x, y, PIN * u, .5f, .5f);
                k.spot = k.faint = true;
                k.storey = storey;
                markers.add(n++, k);
            }
            k.faint &= faint;
        }
        return n;
    }

    private Marker marker(Bitmap icon, float x, float y, float tall, float ax, float ay) {
        Marker k = new Marker();
        k.n = 1;
        k.icon = icon;
        k.paint = paint;
        k.tall = tall;
        k.x = x + (.5f - ax) * tall * icon.getWidth() / icon.getHeight();
        k.y = y + (.5f - ay) * tall;
        return k;
    }

    private static Marker joined(List<Marker> all, int count, Bitmap icon, float x, float y, float reach, int storey) {
        for (int i = 0; i < count; i++) {
            Marker k = all.get(i);
            if (k.icon != icon || k.storey != storey || Math.hypot(k.x - x, k.y - y) >= reach) continue;
            k.n++;
            k.x += (x - k.x) / k.n;
            k.y += (y - k.y) / k.n;
            return k;
        }
        return null;
    }

    private String sign(LevelMap.Person who) {
        while (who != null && !who.matters(state)) who = who.next;
        return who == null ? null : sign(who.kind);
    }

    private String sign(char kind) {
        String[] figure = figure(kind);
        String icon = kind == 'c' ? CARDS : figure == null ? toad(kind) : figure[0].startsWith("DisposObject/") ? "" + kind : named(figure);
        return scene.art.containsKey(icon) ? icon : null;
    }

    private boolean sought(LevelMap.Room r) {
        if (r != here) {
            for (LevelMap.Person p : r.people.values()) if (sign(p) != null) return true;
            return false;
        }
        for (int i = 0; i < state.people(); i++) if (personY(i) > LOST && sign(r.people.get(state.person(i))) != null) return true;
        return false;
    }

    private void crowd(Scene s, Plan p, float u) {
        int was = crowd;
        crowd = 0;
        healing = false;
        if (p.of != here) return;
        Storeys g = s.storeys.get(here);
        for (int i = 0; i < state.people(); i++) {
            float x = state.personX(i), y = personY(i), z = state.personZ(i);
            if (here.side && y > LOST) {
                z = -y;
                y = 0;
            }
            String icon = shown[0] ? sign(here.people.get(state.person(i))) : null;
            if (icon != null && y > LOST) stand(p, g, s.art.get(icon), x, y, z, 60 * u, .1f, .45f, was, u);
            if (healer(i)) heal(s, p, g, x, y, z, was, u);
        }
        for (LevelMap.Mark m : here.marks) {
            String icon = shown[0] && m.kind == LevelMap.STANDING && m.matters(state) ? sign(m.colour) : null;
            if (icon != null) stand(p, g, s.art.get(icon), m.x, m.y, m.z, 60 * u, .1f, .45f, was, u);
        }
        for (LevelMap.Healing h : here.healing) if (h.fixed() && h.matters(state)) heal(s, p, g, h.x, h.y, h.z, was, u);
        for (int i = 0; i < crowd; i++) {
            Marker k = people.get(i);
            k.count = k.n > 1 ? text(Integer.toString(k.n), 34 * u, 0xFFFFFF, 0) : null;
        }
    }

    private boolean healer(int i) {
        if (state.heart(i)) return true;
        for (LevelMap.Healing h : here.healing) if (h.person.equals(state.person(i)) && h.matters(state)) return true;
        return false;
    }

    private boolean heals(LevelMap.Room r) {
        if (r == here) return healing;
        for (LevelMap.Healing h : r.healing) if (h.matters(state)) return true;
        return false;
    }

    private void heal(Scene s, Plan p, Storeys g, float x, float y, float z, int was, float u) {
        healing = true;
        if (s.art.containsKey(HEART)) stand(p, g, s.art.get(HEART), x, y, z, HEART_TALL * u, 0, 0, was, u);
    }

    private void stand(Plan p, Storeys g, Bitmap icon, float wx, float wy, float wz, float tall, float left, float up, int was, float u) {
        float px = p.px(wx), py = p.py(wz), w = p.image.getWidth(), h = p.image.getHeight(), edge = .6f * tall;
        float x = Math.max(edge, Math.min(w - edge, px - left * tall)), y = Math.max(edge, Math.min(h - edge, py - up * tall));
        int storey = g.storey(wx, wy, wz, 0, 0);
        boolean faint = px < 0 || px > w || py < 0 || py > h || g.hides(p, wx, wy, wz);
        Marker same = joined(people, crowd, icon, x, y, 50 * u * gather, storey);
        if (same != null) {
            same.faint &= faint;
            return;
        }
        if (crowd == people.size()) people.add(new Marker());
        Marker k = people.get(crowd++);
        if (crowd > was || Math.hypot(k.x - x, k.y - y) > 80 * u) {
            k.shownX = LOST;
            k.strength = faint ? FAINT : 1;
        }
        k.storey = storey;
        k.faint = faint;
        k.icon = icon;
        k.heart = icon == scene.art.get(HEART);
        k.paint = paint;
        k.tall = tall;
        k.reach = tall * .45f;
        k.x = x;
        k.y = y;
        k.n = 1;
    }

    private Marker any(int i) { return i < markers.size() ? markers.get(i) : people.get(i - markers.size()); }

    private void place(Plan p, float u, float dt) {
        int all = markers.size() + crowd;
        float hx = mx, hy = mz - HEAD_UP * u;
        for (int i = 0; i < all; i++) {
            Marker k = any(i);
            k.strength = DrcExtend.lerp(k.strength, k.faint ? FAINT : 1, Math.min(1, dt / STOREY_FADE * 2));
            float x = k.x, y = k.y, room = HEAD * u + k.reach;
            boolean near = mx != LOST && Math.hypot(x - hx, y - hy) < room;
            if (near || i >= markers.size()) {
                float edge = i < markers.size() ? k.reach : .6f * k.tall;
                for (int turn = 0; turn < 6; turn++) {
                    float far = (float) Math.hypot(x - hx, y - hy);
                    if (mx != LOST && far < room) {
                        x = far < 1 ? hx : hx + (x - hx) * room / far;
                        y = far < 1 ? hy + room : hy + (y - hy) * room / far;
                    }
                    for (int j = 0; j < all; j++) {
                        Marker o = any(j);
                        if (o == k || (k.exit ? o.exit : turn > 3 && !o.exit)) continue;
                        if (o.exit && turn < 2) {
                            float back = o.back(x, y, (k.tall + o.tall) / 2);
                            x -= o.outX() * back;
                            y -= o.outY() * back;
                            continue;
                        }
                        float gap = o.exit ? (k.tall + o.tall) / 2 : .85f * (k.reach + o.reach), d = (float) Math.hypot(x - o.nowX(), y - o.nowY());
                        if (d >= gap || d < 1) continue;
                        x += (x - o.nowX()) * (gap - d) / d;
                        y += (y - o.nowY()) * (gap - d) / d;
                    }
                    x = Math.max(edge, Math.min(p.image.getWidth() - edge, x));
                    y = Math.max(edge, Math.min(p.image.getHeight() - edge, y));
                }
            }
            if (k.shownX == LOST) {
                k.shownX = x;
                k.shownY = y;
                continue;
            }
            float dx = x - k.shownX, dy = y - k.shownY, far = (float) Math.hypot(dx, dy);
            float share = far < .1f ? 1 : Math.min(Math.min(1, dt * 10), 360 * u * dt / far);
            k.shownX += dx * share;
            k.shownY += dy * share;
        }
    }

    private void show(Canvas c, Marker k, float u) {
        paint.setAlpha(Math.round(255 * k.strength));
        dark.setAlpha(Math.round(255 * k.strength * k.strength));
        if (k.turn != 0) {
            c.save();
            c.rotate(k.turn, k.shownX, k.shownY);
        }
        if (k.spot || k.heart) image(c, k.icon, k.shownX, k.shownY, k.tall + PIN * .22f * u, .5f, .5f, dark, at);
        image(c, k.icon, k.shownX, k.shownY, k.tall, .5f, .5f, k.paint, at);
        if (k.turn != 0) c.restore();
        if (k.count != null && k.spot) image(c, k.count, k.shownX, k.shownY, k.tall * .85f, .5f, .5f, paint, at);
        else if (k.count != null) image(c, k.count, k.shownX + 20 * u, k.shownY + 17 * u, 34 * u, .5f, .5f, paint, at);
        paint.setAlpha(255);
        dark.setAlpha(255);
    }

    private static void image(Canvas c, Bitmap b, float x, float y, float tall, float ax, float ay, Paint p, RectF to) {
        float wide = tall * b.getWidth() / b.getHeight();
        to.set(x - wide * ax, y - tall * ay, x + wide * (1 - ax), y + tall * (1 - ay));
        c.drawBitmap(b, null, to, p);
    }

    private static final ColorMatrixColorFilter SHADE = new ColorMatrixColorFilter(new float[] {0, 0, 0, 0, 70, 0, 0, 0, 0, 60, 0, 0, 0, 0, 60, 0, 0, 0, 1, 0});

    private static final android.graphics.PorterDuffColorFilter OTHER_STOREY = new android.graphics.PorterDuffColorFilter(PAPER | 0xA0000000, android.graphics.PorterDuff.Mode.SRC_ATOP);

    private static Bitmap star(Scene s, LevelMap.Mark m, boolean got) { return s.art.get("GoalStar.0" + (got ? Math.max(0, STARS.indexOf(m.colour)) : 6)); }

    private static Bitmap text(String text, float tall, int fill, int edge) { return GameFont.covers(text) ? GameFont.label(text, fill, edge, tall / GameFont.cellHeight()) : null; }

    private Stamp stamp(Bitmap b, float x, float y, float tall, float ax, Paint p) {
        Stamp t = new Stamp();
        if (b == null) return t;
        float wide = tall * b.getWidth() / b.getHeight();
        t.image = b;
        t.at = new RectF(x - wide * ax, y - tall / 2, x + wide * (1 - ax), y + tall / 2);
        t.paint = p;
        stamps.add(t);
        return t;
    }

    private void stampSpot(Scene s, float x, float y, float tall) { stampRimmed(s.art.get(SPOT), x, y, tall); }

    private void stampRimmed(Bitmap icon, float x, float y, float tall) {
        stamp(icon, x, y, tall * 1.22f, .5f, dark);
        stamp(icon, x, y, tall, .5f, paint);
    }

    private void stampLevel(Scene s, float u) {
        set(panel, MARGIN + 22, LEVEL_Y + 20, right() - MARGIN - side() - 58, bottom() - LEVEL_Y - 64);
        float w = panel.width(), h = panel.height();
        for (LevelMap.Room r : s.map.rooms) {
            float[] corner = level.corners.get(r);
            if (corner == null) continue;
            float x = panel.left + middleX(s.map, r, w, u), y = panel.top + middleY(s.map, r, h, u), apart = r == here ? 32 * u : Math.max(12 * u, stampSites(s, r, x, y, u) / 2 + 12 * u);
            float spotX = Math.max(x + apart, panel.left + corner[0]), spotY = Math.max(panel.top + 14 * u, panel.top + corner[1]);
            boolean left = false;
            for (LevelMap.Mark m : r.marks) left |= m.kind == LevelMap.SPOT && m.colour != 'S' && !state.flag(m.flag);
            if (r == here) {
                Bitmap b = s.art.get(MARIO);
                Stamp t = stamp(b, x, y + 2 * u, 38 * u, .5f, paint);
                t.from = new Rect(0, 0, b.getWidth(), Math.round(b.getHeight() * .52f));
                float wide = 38 * u * b.getWidth() / t.from.height();
                t.at.left = x - wide / 2;
                t.at.right = x + wide / 2;
            }
            float at = Math.min(x - apart, panel.left + corner[2]), starY = Math.max(panel.top + 14 * u, panel.top + corner[3]);
            for (LevelMap.Mark m : r.marks) {
                boolean got = state.flag(m.flag);
                if (m.kind != LevelMap.STAR || !got && !spoilers) continue;
                stamp(star(s, m, got), at, starY, 28 * u, .5f, paint);
                at -= 24 * u;
            }
            if (heals(r) && s.art.containsKey(HEART)) stampRimmed(s.art.get(HEART), at, starY, 28 * u);
            if (left && shown[1]) stampSpot(s, spotX, spotY, 24 * u);
        }
        if (level.beyond == null || !shown[1]) return;
        boolean left = false;
        for (LevelMap.Room r : s.map.rooms)
            for (LevelMap.Mark m : r.marks) left |= behind(r) != behind(here) && open(r) && m.kind == LevelMap.SPOT && m.colour != 'S' && !state.flag(m.flag);
        if (left) stampSpot(s, panel.left + level.beyond[0], Math.max(panel.top + 14 * u, panel.top + level.beyond[1]), 20 * u);
    }

    private float stampSites(Scene s, LevelMap.Room r, float x, float y, float u) {
        List<Bitmap> row = new ArrayList<>();
        float tall = SMALL_SIGN * u, wide = -SIGN_GAP * u;
        for (LevelMap.Mark m : r.marks) {
            String icon = m.kind == LevelMap.SITE && m.matters(state) ? sign(m.colour) : null;
            if (icon == null) continue;
            if (row.contains(s.art.get(icon))) continue;
            row.add(s.art.get(icon));
            wide += tall * s.art.get(icon).getWidth() / s.art.get(icon).getHeight() + SIGN_GAP * u;
        }
        x -= wide / 2;
        for (Bitmap b : row) {
            stamp(b, x, y, tall, 0, paint);
            x += tall * b.getWidth() / b.getHeight() + SIGN_GAP * u;
        }
        return row.isEmpty() ? 0 : wide;
    }

    private void stampTop(Scene s, float u) {
        String[] icon = {"Bln.0", SPOT, UNKNOWN};
        float from = (MARGIN + title(s.w / u)) * u, to = note == null ? settings.left : right() * u;
        for (int i = 0; i < 3; i++) {
            if (!offered[i]) continue;
            Paint p = shown[i] ? paint : grey;
            float size = filters[i].height() * (pressed == i ? .92f : 1);
            from = Math.max(from, filters[i].right);
            stamp(s.art.get(FRAME), filters[i].centerX(), filters[i].centerY(), size, .5f, p);
            stamp(s.art.get(icon[i]), filters[i].centerX(), filters[i].centerY() - u, size * (i == 1 ? .36f : .56f), .5f, p);
        }
        float x = right() - 40, y = MARGIN + 66;
        if (s.map.bigStar >= 0) {
            to = Math.min(to, stamp(s.art.get(state.flag(s.map.bigStar) ? "PaintStar.0" + s.area : "PaintStar.07"), (x - 10) * u, y * u, 88 * u, .5f, paint).at.left);
            x -= 94;
        }
        for (int i = s.map.rooms.length - 1; i >= 0; i--)
            for (LevelMap.Mark m : s.map.rooms[i].marks)
                if (m.kind == LevelMap.STAR) {
                    to = Math.min(to, stamp(star(s, m, state.flag(m.flag)), x * u, y * u, 64 * u, .5f, paint).at.left);
                    x -= 72;
                }
        free.set(from + CLEAR * u, 0, Math.max(from, to) - CLEAR * u, (ROOM_Y - CLEAR) * u);
    }

    private void stampCounters(Scene s, float u) {
        int[] spots = new int[2], things = new int[2];
        Map<String, int[]> all = new LinkedHashMap<>();
        all.put(SPOT, spots);
        for (LevelMap.Room r : s.map.rooms) {
            for (LevelMap.Mark m : r.marks) {
                int[] n = m.kind == LevelMap.SPOT && m.colour != 'S' ? spots : m.kind == LevelMap.THING ? things : null;
                if (n == null || n == things && !spoilers) continue;
                n[1]++;
                if (state.flag(m.flag)) n[0]++;
            }
        }
        for (LevelMap.Toad t : s.map.toads) {
            int[] n = all.computeIfAbsent(toad(t.kind), k -> new int[2]);
            n[1] += t.many;
            if (t.matters(state)) n[0] += t.many;
        }
        all.put(UNKNOWN, things);
        boolean card = false;
        for (int f : s.map.cards) card |= spoilers && !state.flag(f);
        all.values().removeIf(n -> n[1] == 0);
        int rows = all.size();
        float left = right() - side(), room = bottom() - LEVEL_Y - foot(s, u) - 52, small = Math.min(1, room / COUNTERS), gap = Math.min(COUNTERS / 3, room / Math.max(rows, 1)), middle = LEVEL_Y + 14 + room / 2, y = middle - gap * (rows - 1) / 2, wide = (card ? side() - 140 : side() - 24) - 82;
        for (Map.Entry<String, int[]> k : all.entrySet()) {
            int[] n = k.getValue();
            if (n == spots) stampSpot(s, (left + 48) * u, y * u, gap * .62f * u);
            else stamp(s.art.get(k.getKey()), (left + 48) * u, y * u, gap * .95f * u, .5f, paint);
            String words = n[0] + "/" + n[1];
            float most = Math.min(50, .95f * gap) * u;
            Bitmap b = text(words, most, 0xFFFFFF, 0);
            if (b != null) {
                float high = tall(most, wide * u, b);
                stamp(text(words, high, 0xFFFFFF, 0), (left + 82) * u, y * u, high, 0, paint);
            }
            y += gap;
        }
        if (!card) return;
        stamp(s.art.get(CARD), (right() - 76) * u, (middle - 9 * small) * u, 112 * small * u, .5f, paint).turn = -6;
        stamp(s.art.get(NEW), (right() - 80) * u, (middle + 43 * small) * u, tall(40 * small * u, 100 * small * u, s.art.get(NEW)), .5f, paint);
    }

    boolean down(float x, float y) {
        pressed = -1;
        for (int i = 0; i < 3; i++) if (filters[i].contains(x, y)) pressed = i;
        return pressed >= 0;
    }

    void up(float x, float y) {
        if (filters[pressed].contains(x, y)) shown[pressed] = !shown[pressed];
        peopleIn = 0;
        drop();
    }

    void drop() { pressed = -1; }

    boolean held() { return pressed >= 0; }
}
