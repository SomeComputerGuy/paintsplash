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
    static final float IN = 0.6f, HOLD = 2.6f, PEEK = 2 * IN + HOLD, EVERY = 8, FIRST = 2;
    private static final float STAR = 120, STAR_SHARE = 0.34f, SPEED = 65, APART = 1.5f, EDGE = 6, CLEAR = 16;
    private static final float LOGO_GAP = 25, GAP = 14, SCALE = 1.49f, OUT = 0.8f, LEAST_OUT = 0.5f, TILT = 10, LEAST = 0.6f, FIGURE = 180, LOW = 90;
    private static final float COS = (float) Math.cos(Math.toRadians(TILT)), SIN = (float) Math.sin(Math.toRadians(TILT));

    private final MenuLineup.Lineup lineup;
    private final Bitmap[] stars = new Bitmap[GameIcons.STARS.length];
    private final List<MenuLineup.Figure> peekers;
    private final float logoHalf, logoUp;
    private final Paint paint = new Paint(Paint.FILTER_BITMAP_FLAG | Paint.ANTI_ALIAS_FLAG);
    private final RectF to = new RectF();
    private final float[] at = new float[2];
    private Room room;
    private List<Object> laidOut;
    private MenuLineup.Figure who;
    private int chosen = -1, side;

    static final class Room {
        float w, k, reach, size, apart, longest;
        int bends;
        final PathMeasure[] path = new PathMeasure[2];
        final Spot[] spot = new Spot[2];
    }

    static final class Spot {
        final float mid, wide, tall;

        Spot(float mid, float wide, float tall) {
            this.mid = mid;
            this.wide = wide;
            this.tall = tall;
        }
    }

    private SetupCorners(MenuLineup.Lineup lineup, float logoHalf) {
        this.lineup = lineup;
        peekers = peekers(lineup.top);
        this.logoHalf = logoHalf;
        logoUp = logoUp(lineup.logo);
    }

    static SetupCorners create(MenuLineup.Lineup lineup, float logoHalf) {
        SetupCorners c = new SetupCorners(lineup, logoHalf);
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

    static float logoUp(Bitmap logo) {
        int w = logo.getWidth(), h = logo.getHeight();
        int[] row = new int[w];
        for (int y = 0; y < h / 2; y++) {
            logo.getPixels(row, 0, w, 0, y, w, 1);
            for (int p : row) if (p >>> 24 > 128) return 0.5f - (float) y / h;
        }
        return 0;
    }

    void layout(float w, SetupPage.Place page, RectF card, float rowTop, float logoWide, List<RectF> taken) {
        List<Object> now = Arrays.asList(w, page.k, page.logoMid, card, rowTop, logoWide, taken);
        if (now.equals(laidOut)) return;
        laidOut = now;
        float low = page.upright ? page.logoMid - page.logoTall * logoUp : card.top, half = page.upright ? 0 : logoWide * logoHalf * 1.01f;
        if (page.upright)
            for (RectF r : taken) if (r.left < w / 2 && r.right > w / 2 && r.top < low) half = Math.max(half, Math.max(w / 2 - r.left, r.right - w / 2));
        room = room(w, page.k, card, low, rowTop, half, page.upright, taken);
        chosen = -1;
    }

    static Room room(float w, float k, RectF card, float low, float rowTop, float middle, boolean upright, List<RectF> taken) {
        Room o = new Room();
        o.k = k;
        o.w = w;
        o.bends = upright ? 40 : 20;
        o.reach = w / 2 - middle - LOGO_GAP * k;
        float size = Math.min(STAR * k, STAR_SHARE * o.reach);
        List<RectF> left = taken, right = new ArrayList<>(), both = new ArrayList<>(taken);
        for (RectF r : taken) right.add(new RectF(w - r.right, r.top, w - r.left, r.bottom));
        both.addAll(right);
        PathMeasure same = null;
        for (int part = 10; part >= SMALLEST && same == null; part--) {
            o.size = size * part / 10;
            same = path(o, low, both);
        }
        if (same == null) o.size = size;
        o.apart = APART * (upright ? size : o.size);
        o.path[LEFT] = same != null || upright ? same : path(o, low, left);
        o.path[RIGHT] = same != null || upright ? same : path(o, low, right);
        for (PathMeasure p : o.path) if (p != null) o.longest = Math.max(o.longest, p.getLength());
        o.spot[LEFT] = spot(w, k, card, rowTop, left);
        o.spot[RIGHT] = spot(w, k, new RectF(w - card.right, card.top, w - card.left, card.bottom), rowTop, right);
        return o;
    }

    private static PathMeasure path(Room o, float low, List<RectF> taken) {
        float r = o.size / 2, m = r + EDGE * o.k, x = o.reach - r - EDGE * o.k, y = low - r - CLEAR * o.k;
        if (x < o.size || y < o.size) return null;
        for (int bend = 9; bend <= o.bends; bend++) {
            Path p = new Path();
            p.moveTo(-m, y);
            p.quadTo(Math.min(1, bend / 20f) * x, bend / 40f * y, x, -m);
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

    private static Spot spot(float w, float k, RectF card, float rowTop, List<RectF> taken) {
        float gap = GAP * k;
        Spot beside = free(k, card.left - gap, card.top, rowTop - gap, taken), below = free(k, w / 3, card.bottom + gap, rowTop - gap, taken);
        return size(k, below) > size(k, beside) ? below : beside;
    }

    private static float size(float k, Spot s) { return s == null ? 0 : Math.min(FIGURE * k, Math.min(s.tall, s.wide / OUT)); }

    private static Spot free(float k, float wide, float from, float to, List<RectF> taken) {
        float gap = GAP * k;
        List<Float> tops = new ArrayList<>(Collections.singletonList(from));
        for (RectF b : taken) if (b.left < wide + gap) tops.add(Math.max(from, b.bottom + gap));
        Spot best = null;
        for (float top : tops) {
            float low = to;
            for (RectF b : taken) if (b.left < wide + gap && b.bottom + gap > top) low = Math.min(low, b.top - gap);
            if (low - top > (best == null ? LOW * k : best.tall)) best = new Spot((top + low) / 2, wide, low - top);
        }
        return best;
    }

    private static float halfWide(MenuLineup.Figure f) { return (f.wide * COS + f.tall * SIN) / 2; }

    static float scale(float k, Spot spot, MenuLineup.Figure f) {
        if (spot == null) return 0;
        float s = Math.min(SCALE * k, Math.min(spot.tall / (f.tall * COS + f.wide * SIN), spot.wide / (2 * LEAST_OUT * halfWide(f))));
        return s < LEAST * k ? 0 : s;
    }

    void draw(Canvas c, float t, MenuLineup.View other) {
        if (room == null) return;
        float gap = room.apart, moved = t * SPEED * room.k;
        if (room.longest > 0)
            for (int i = (int) Math.ceil((moved - room.longest) / gap); i * gap < moved; i++)
                for (int s = LEFT; s <= RIGHT; s++) star(c, s, Math.floorMod(i, stars.length), moved - i * gap, t);
        int n = (int) (t / EVERY);
        float look = t - n * EVERY - FIRST;
        if (look < 0 || look >= PEEK) return;
        if (chosen != n) {
            chosen = n;
            side = n % 2 == 0 ? RIGHT : LEFT;
            who = choose(peekers, n, t - look, lineup, other, room, side);
            if (who == null) who = choose(peekers, n, t - look, lineup, other, room, side = 1 - side);
        }
        if (who != null) peek(c, side, look);
    }

    static MenuLineup.Figure choose(List<MenuLineup.Figure> all, int n, float from, MenuLineup.Lineup lineup, MenuLineup.View other, Room room, int side) {
        for (int i = 0; i < all.size(); i++) {
            MenuLineup.Figure f = all.get((n * 5 + i) % all.size());
            if (scale(room.k, room.spot[side], f) > 0 && (other == null || !other.shows(lineup, f, from, PEEK))) return f;
        }
        return null;
    }

    private void star(Canvas c, int side, int i, float d, float t) {
        PathMeasure path = room.path[side];
        if (path == null || d >= path.getLength()) return;
        path.getPosTan(d, at, null);
        float half = room.size / 2;
        c.save();
        c.translate(side == RIGHT ? room.w - at[0] : at[0], at[1]);
        c.rotate((side == RIGHT ? -8 : 8) * (float) Math.sin(t * 2 * Math.PI / 4 + i * 0.7));
        to.set(-half, -half, half, half);
        c.drawBitmap(stars[i], null, to, paint);
        c.restore();
    }

    private void peek(Canvas c, int side, float into) {
        Spot spot = room.spot[side];
        float s = scale(room.k, spot, who), half = halfWide(who) * s, rest = Math.min(2 * OUT * half, spot.wide);
        float a = Math.min(1, Math.min(into, PEEK - into) / IN), in = a * a * (3 - 2 * a), x = rest * in - half;
        MenuLineup.Clip clip = who.poses.length > 0 ? who.poses[0] : who.walk;
        c.save();
        c.translate(side == RIGHT ? room.w - x : x, spot.mid);
        c.rotate(side == RIGHT ? -TILT : TILT);
        MenuLineup.figure(c, who.img[clip.image(Math.max(0, into - IN) * MenuLineup.FPS)], 0, who.tall * s / 2, s, side == LEFT, paint);
        c.restore();
    }
}
