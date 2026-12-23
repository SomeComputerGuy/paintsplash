package io.github.somecomputerguy.paintsplash;

final class StickPointer {
    static final long HIDE_MS = 10000;
    private static final float DEAD = 0.15f, FAST = 0.75f, SLOW = 0.4f, ASPECT = 16f / 9f, PAD_FROM = 0.12f, PAD_TO = 0.36f, PAD_MS = 400, REACH = 70 / 720f, TURN_FROM = 42 / 720f, TURN_TO = 49 / 720f;

    float x = 0.5f, y = 0.5f;
    boolean visible, down;
    boolean line, pad, auto;
    private boolean fingerWas, swallow, over, starts, steering;
    private float padX, padY;
    private float[] home, start;
    private long last, used, padSince;

    static boolean moves(float sx, float sy) { return Math.hypot(sx, sy) > DEAD; }

    void line(boolean on, float[] start) {
        line = on;
        over = !on;
        starts = on && start != null;
        this.start = start;
        if (starts) put(start);
    }

    void home(float[] at) {
        home = at;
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
        down = visible && finger && (down || !fingerWas);
        if (down) swallow = true;
        fingerWas = finger;
        boolean held = line && home != null;
        if (held && !down) {
            put(home);
            return;
        }
        float before = away();
        if (visible && moving) move(now, dt, sx, sy, held);
        if (held && start != null) passTurn(before);
    }

    private float away() { return start == null ? 0 : (float) Math.hypot((x - start[0]) * ASPECT, y - start[1]); }

    private void passTurn(float before) {
        float at = away(), to = before < TURN_TO ? TURN_TO : TURN_FROM;
        if (at > TURN_FROM && at < TURN_TO) put(new float[] {start[0] + (x - start[0]) * to / at, start[1] + (y - start[1]) * to / at});
    }

    private void move(long now, float dt, float sx, float sy, boolean held) {
        float len = (float) Math.hypot(sx, sy);
        if (!pad) len = Math.min(1, len);
        float k = (len - DEAD) / (1 - DEAD);
        float step = (pad ? padSpeed(now, sx, sy) : k * k * (down ? SLOW : FAST)) * dt / len;
        x = Math.max(0, Math.min(1, x + sx * step));
        y = Math.max(0, Math.min(1, y - sy * step * ASPECT));
        if (!held) return;
        float dx = x - home[0], dy = y - home[1], far = (float) Math.hypot(dx * ASPECT, dy);
        if (far > REACH) put(new float[] {home[0] + dx * REACH / far, home[1] + dy * REACH / far});
    }

    private float padSpeed(long now, float sx, float sy) {
        if (sx != padX || sy != padY) padSince = now;
        padX = sx;
        padY = sy;
        return PAD_FROM + (PAD_TO - PAD_FROM) * Math.min(1, (now - padSince) / (float) PAD_MS);
    }

    boolean steers(boolean pushed) { return steering = line || steering && pushed; }

    void hide() { visible = down = false; }

    boolean runs() { return visible || starts || line && auto; }

    int buttons(int b) {
        if ((b & Native.A) == 0) swallow = fingerWas = false;
        return visible || swallow ? b & ~Native.A : b;
    }
}
