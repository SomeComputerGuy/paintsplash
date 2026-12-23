package io.github.somecomputerguy.paintsplash;

final class StickPointer {
    static final long HIDE_MS = 10000;
    private static final long SETTLE_MS = 250;
    private static final float DEAD = 0.15f, FAST = 0.75f, SLOW = 0.4f, ASPECT = 16f / 9f, PAD_FROM = 0.12f, PAD_TO = 0.36f, PAD_MS = 400, REACH = 70, TURN_FROM = 42, TURN_TO = 49, WIDTH = 1280, HEIGHT = 720, AGREES = 0.5f, CORNER = 30, ON_LINE = 3, BACKWARD = 64;

    float x = 0.5f, y = 0.5f;
    boolean visible, down;
    boolean line, pad, auto;
    private boolean fingerWas, swallow, over, starts, steering;
    private float padX, padY;
    private float[] home, start, way;
    private final float[][] ways = new float[2][];
    private float gone;
    private boolean pressed;
    private long last, used, padSince, settled;

    static boolean moves(float sx, float sy) { return Math.hypot(sx, sy) > DEAD; }

    void line(boolean on, float[] start) {
        line = on;
        over = !on;
        starts = on && start != null;
        this.start = start;
        if (starts) put(start);
    }

    void home(float[] at, float[] ahead, float[] back) {
        home = at;
        ways[0] = ahead;
        ways[1] = back;
        starts |= line && auto && at != null;
    }

    void put(float[] at) {
        x = at[0];
        y = at[1];
    }

    void step(long now, float sx, float sy, boolean finger, boolean walking) {
        float dt = Math.min(now - last, 50) / 1000f;
        last = now;
        boolean moving = moves(sx, sy);
        if (over || walking && !down && !moving && !line) visible = false;
        over = false;
        if (starts || line && finger) visible = true;
        if (moving && !visible) {
            visible = true;
            dt = 0;
        }
        if (moving) used = now;
        else padX = padY = 0;
        if (visible && !down && !line && now - used > HIDE_MS) visible = false;
        if (!finger) swallow = false;
        pressed = visible && finger && (pressed || !fingerWas);
        if (pressed) swallow = true;
        fingerWas = finger;
        boolean held = line && home != null;
        down = pressed && (down || !held || moving && begins(sx, -sy));
        if (held && !down) {
            put(home);
            way = null;
            return;
        }
        if (held) cut(moving ? speed(now, sx, sy) * dt * WIDTH : 0, sx, -sy);
        else if (visible && moving && !line) move(speed(now, sx, sy) * dt, sx, sy);
    }

    private boolean begins(float dx, float dy) {
        float len = (float) Math.hypot(dx, dy), least = AGREES;
        way = null;
        for (int i = 0; i < 2; i++) {
            float at = i == 0 || ways[i] == null ? 0 : length(ways[i], 0), fit = ways[i] == null ? 0 : fit(ways[i], at, dx / len, dy / len);
            if (fit <= least) continue;
            least = fit;
            way = ways[i];
            gone = i == 0 ? 0 : at + BACKWARD;
            settled = i == 0 ? 0 : last + SETTLE_MS;
        }
        return way != null;
    }

    private void cut(float left, float dx, float dy) {
        float len = Math.max(DEAD, (float) Math.hypot(dx, dy));
        dx /= len;
        dy /= len;
        if (way != null) follow();
        if (way == null) {
            way = ways[0];
            gone = 0;
        }
        if (way == null) return;
        float to = gone;
        while (left > 0 && fit(way, to, dx, dy) > AGREES) {
            float step = Math.min(left, untilCorner(way, to));
            to += step;
            left -= step;
        }
        while (start != null && far(point(way, to), start) > TURN_FROM && far(point(way, to), start) < TURN_TO && untilCorner(way, to) > 0) to += 1;
        if (far(point(way, to), home) <= REACH) gone = to;
        put(point(way, gone));
    }

    private void follow() {
        float at = 0;
        for (int i = 0; i + 3 < way.length; at += length(way, i), i += 2) {
            float length = length(way, i), on = length > 0 ? along(way, i, (home[0] - way[i]) * WIDTH, (home[1] - way[i + 1]) * HEIGHT) : 0;
            on = Math.max(0, Math.min(length, on));
            if (Math.abs(at + on - gone) > 2 * REACH || far(point(way, at + on), home) > ON_LINE) continue;
            if (at + on > gone + CORNER) gone = at + on;
            return;
        }
        if (last >= settled) way = null;
    }

    private static float far(float[] a, float[] b) { return (float) Math.hypot((a[0] - b[0]) * WIDTH, (a[1] - b[1]) * HEIGHT); }

    private static int piece(float[] way, float at) {
        int i = 0;
        for (float end = length(way, 0); i + 4 < way.length && at >= end - 0.01f; end += length(way, i)) i += 2;
        return i;
    }

    private static float before(float[] way, int piece) {
        float sum = 0;
        for (int i = 0; i < piece; i += 2) sum += length(way, i);
        return sum;
    }

    private static float length(float[] w, int i) { return i + 3 < w.length ? (float) Math.hypot((w[i + 2] - w[i]) * WIDTH, (w[i + 3] - w[i + 1]) * HEIGHT) : 0; }

    private static float untilCorner(float[] way, float at) {
        int i = piece(way, at);
        return Math.max(0, before(way, i) + length(way, i) - at);
    }

    private static float fit(float[] way, float at, float dx, float dy) {
        int i = piece(way, at);
        float fit = along(way, i, dx, dy), rest = untilCorner(way, at);
        return rest > 0 ? rest < CORNER ? Math.max(fit, along(way, i + 2, dx, dy)) : fit : 0;
    }

    private static float along(float[] way, int i, float dx, float dy) {
        float length = length(way, i);
        return length > 0 ? ((way[i + 2] - way[i]) * WIDTH * dx + (way[i + 3] - way[i + 1]) * HEIGHT * dy) / length : 0;
    }

    private static float[] point(float[] way, float at) {
        int i = piece(way, at);
        float length = length(way, i), k = length > 0 ? Math.min(1, (at - before(way, i)) / length) : 0;
        return length > 0 ? new float[] {way[i] + (way[i + 2] - way[i]) * k, way[i + 1] + (way[i + 3] - way[i + 1]) * k} : new float[] {way[i], way[i + 1]};
    }

    private float speed(long now, float sx, float sy) {
        if (pad) return padSpeed(now, sx, sy);
        float k = (Math.min(1, (float) Math.hypot(sx, sy)) - DEAD) / (1 - DEAD);
        return k * k * (down ? SLOW : FAST);
    }

    private void move(float step, float sx, float sy) {
        float len = (float) Math.hypot(sx, sy);
        x = Math.max(0, Math.min(1, x + sx / len * step));
        y = Math.max(0, Math.min(1, y - sy / len * step * ASPECT));
    }

    private float padSpeed(long now, float sx, float sy) {
        if (sx != padX || sy != padY) padSince = now;
        padX = sx;
        padY = sy;
        return PAD_FROM + (PAD_TO - PAD_FROM) * Math.min(1, (now - padSince) / (float) PAD_MS);
    }

    boolean steers(boolean pushed) { return steering = line || steering && pushed; }

    void hide() { visible = down = pressed = false; }

    boolean runs() { return visible || starts || line && auto; }

    int buttons(int b) {
        if ((b & Native.A) == 0) swallow = fingerWas = false;
        return visible || swallow ? b & ~Native.A : b;
    }
}
