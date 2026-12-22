package io.github.somecomputerguy.paintsplash;

import android.graphics.Bitmap;
import android.graphics.Canvas;
import android.graphics.Paint;
import android.graphics.Path;
import android.graphics.PathMeasure;
import android.graphics.RectF;

import java.util.ArrayList;
import java.util.Arrays;
import java.util.Collections;
import java.util.List;

final class SetupCorners {
    static final int LEFT = 0, RIGHT = 1, UPPER_ROW = 22, SMALLEST = 6;
    static final List<Integer> WALKS_BELOW = Arrays.asList(1, 2, 8, 19, 20);
    static final float IN = 0.6f, HOLD = 2.6f, PEEK = 2 * IN + HOLD, REST = 0.5f;
    private static final float STAR = 120, STAR_SHARE = 0.34f, SPEED = 65, APART = 1.5f, EDGE = 6, CLEAR = 16;
    private static final float LOGO_GAP = 25, TOP_GAP = 24, GAP = 14, SCALE = 1.49f, OUT = 0.8f, TILT = 10, LEAST = 0.6f;

    private final MenuLineup.Lineup lineup;
    private final Bitmap[] stars = new Bitmap[GameIcons.STARS.length];
    private final List<MenuLineup.Figure> peekers;
    private final float logoHalf;
    private final Paint paint = new Paint(Paint.FILTER_BITMAP_FLAG | Paint.ANTI_ALIAS_FLAG);
    private final RectF to = new RectF();
    private final float[] at = new float[2];
    private Room room;
    private List<Object> laidOut;
    private MenuLineup.Figure who;
    private int chosen = -1;

    static final class Room {
        float w, k, reach, size, tall, pass;
        final PathMeasure[] path = new PathMeasure[2];
        final float[] mid = new float[2];
    }

    private SetupCorners(MenuLineup.Lineup lineup) {
        this.lineup = lineup;
        peekers = peekers(lineup.top);
        logoHalf = logoHalf(lineup.logo);
    }

    static SetupCorners create(MenuLineup.Lineup lineup) {
        SetupCorners c = new SetupCorners(lineup);
        for (int i = 0; i < c.stars.length; i++)
            if ((c.stars[i] = GameIcons.get(GameIcons.STARS[i])) == null) return null;
        return c;
    }

    static List<MenuLineup.Figure> peekers(List<MenuLineup.Figure> row) {
        List<MenuLineup.Figure> all = new ArrayList<>();
        if (row.size() != UPPER_ROW) return all;
        for (int i = 0; i < row.size(); i++) if (!WALKS_BELOW.contains(i)) all.add(row.get(i));
        Collections.shuffle(all, new java.util.Random(153));
        return all;
    }

    static float logoHalf(Bitmap logo) {
        int w = logo.getWidth(), first = w, last = 0;
        int[] row = new int[w];
        for (int y = 0; y < logo.getHeight(); y += 2) {
            logo.getPixels(row, 0, w, 0, y, w, 1);
            for (int x = 0; x < first; x++) if (row[x] >>> 24 > 128) first = x;
            for (int x = w - 1; x > last; x--) if (row[x] >>> 24 > 128) last = x;
        }
        return Math.max(w / 2f - first, last + 1 - w / 2f) / w;
    }

    void layout(float w, SetupPage.Place page, float logoWide, List<RectF> taken) {
        List<Object> now = Arrays.asList(w, page.k, page.cardTop, logoWide, taken);
        if (now.equals(laidOut)) return;
        laidOut = now;
        room = room(w, page, logoWide * logoHalf * 1.01f, taken);
        chosen = -1;
    }

    static Room room(float w, SetupPage.Place page, float logoHalf, List<RectF> taken) {
        Room o = new Room();
        float k = o.k = page.k;
        o.w = w;
        o.reach = w / 2 - logoHalf - LOGO_GAP * k;
        float size = Math.min(STAR * k, STAR_SHARE * o.reach);
        List<RectF> left = taken, right = new ArrayList<>(), both = new ArrayList<>(taken);
        for (RectF r : taken) right.add(new RectF(w - r.right, r.top, w - r.left, r.bottom));
        both.addAll(right);
        PathMeasure same = null;
        for (int part = 10; part >= SMALLEST && same == null; part--) {
            o.size = size * part / 10;
            same = path(o, page.cardTop, both);
        }
        if (same == null) o.size = size;
        o.path[LEFT] = same != null ? same : path(o, page.cardTop, left);
        o.path[RIGHT] = same != null ? same : path(o, page.cardTop, right);
        float longest = 0;
        for (PathMeasure p : o.path) if (p != null) longest = Math.max(longest, p.getLength());
        o.pass = (longest + 2 * APART * o.size) / (SPEED * k) + REST;
        if (longest == 0) o.pass = 2 * PEEK;
        o.tall = Float.MAX_VALUE;
        for (int side = LEFT; side <= RIGHT; side++) {
            float[] free = free(o, page.cardTop, side == LEFT ? left : right);
            if (free == null) continue;
            o.mid[side] = (free[0] + free[1]) / 2;
            o.tall = Math.min(o.tall, free[1] - free[0]);
        }
        return o;
    }

    private static PathMeasure path(Room o, float cardTop, List<RectF> taken) {
        float r = o.size / 2, m = r + EDGE * o.k, x = o.reach - r - EDGE * o.k, y = cardTop - r - CLEAR * o.k;
        if (x < o.size || y < o.size) return null;
        for (int bend = 9; bend <= 20; bend++) {
            Path p = new Path();
            p.moveTo(-m, y);
            p.quadTo(bend / 20f * x, bend / 40f * y, x, -m);
            PathMeasure way = new PathMeasure(p, false);
            if (clear(way, r, r + CLEAR * o.k, taken)) return way;
        }
        return null;
    }

    private static boolean clear(PathMeasure way, float r, float gap, List<RectF> taken) {
        float[] q = new float[2];
        for (float d = 0; d < way.getLength(); d += 4) {
            way.getPosTan(d, q, null);
            if (q[0] < -r || q[1] < -r) continue;
            for (RectF b : taken)
                if (Math.hypot(Math.max(0, Math.max(b.left - q[0], q[0] - b.right)), Math.max(0, Math.max(b.top - q[1], q[1] - b.bottom))) <= gap) return false;
        }
        return true;
    }

    private static float[] free(Room o, float cardTop, List<RectF> taken) {
        float gap = GAP * o.k;
        List<Float> tops = new ArrayList<>(Collections.singletonList(TOP_GAP * o.k));
        for (RectF b : taken) if (b.left < o.reach) tops.add(Math.max(TOP_GAP * o.k, b.bottom + gap));
        float[] best = null;
        for (float top : tops) {
            float low = cardTop - gap;
            for (RectF b : taken) if (b.left < o.reach && b.bottom + gap > top) low = Math.min(low, b.top - gap);
            if (low - top > (best == null ? STAR * o.k : best[1] - best[0])) best = new float[] {top, low};
        }
        return best;
    }

    static float scale(Room o, MenuLineup.Figure f) {
        float s = Math.min(SCALE * o.k, Math.min(0.94f * o.tall / f.tall, o.reach / (0.88f * f.wide)));
        return s < LEAST * o.k ? 0 : s;
    }

    void draw(Canvas c, float t, MenuLineup.View other) {
        if (room == null) return;
        int n = (int) (t / room.pass), side = n % 2 == 0 ? LEFT : RIGHT;
        float into = t - n * room.pass;
        if (room.path[side] != null)
            for (int i = 0; i < 3; i++) star(c, side, 3 * side + i, into * SPEED * room.k - i * APART * room.size, t);
        float look = into - room.pass / 2 + 2;
        if (look < 0 || look >= PEEK || room.mid[1 - side] == 0) return;
        if (chosen != n) {
            chosen = n;
            who = choose(peekers, n, t - look, lineup, other);
        }
        if (who != null) peek(c, 1 - side, look);
    }

    static MenuLineup.Figure choose(List<MenuLineup.Figure> all, int n, float from, MenuLineup.Lineup lineup, MenuLineup.View other) {
        for (int i = 0; i < all.size(); i++) {
            MenuLineup.Figure f = all.get((n * 5 + i) % all.size());
            if (other == null || !other.shows(lineup, f, from, PEEK)) return f;
        }
        return null;
    }

    private void star(Canvas c, int side, int i, float d, float t) {
        PathMeasure path = room.path[side];
        if (d <= 0 || d >= path.getLength()) return;
        path.getPosTan(side == RIGHT ? path.getLength() - d : d, at, null);
        float half = room.size / 2;
        c.save();
        c.translate(side == RIGHT ? room.w - at[0] : at[0], at[1]);
        c.rotate(8 * (float) Math.sin(t * 2 * Math.PI / 4 + i * 0.7));
        to.set(-half, -half, half, half);
        c.drawBitmap(stars[i], null, to, paint);
        c.restore();
    }

    private void peek(Canvas c, int side, float into) {
        float s = scale(room, who);
        if (s == 0) return;
        float a = Math.min(1, Math.min(into, PEEK - into) / IN), in = a * a * (3 - 2 * a), wide = who.wide * s, x = -wide / 2 + OUT * wide * in;
        MenuLineup.Clip clip = who.poses.length > 0 ? who.poses[0] : who.walk;
        c.save();
        c.translate(side == RIGHT ? room.w - x : x, room.mid[side]);
        c.rotate(side == RIGHT ? -TILT : TILT);
        MenuLineup.figure(c, who.img[clip.image(Math.max(0, into - IN) * MenuLineup.FPS)], 0, who.tall * s / 2, s, side == LEFT, paint);
        c.restore();
    }
}
