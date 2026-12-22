package io.github.somecomputerguy.paintsplash;

final class StickPointer {
    static final long HIDE_MS = 10000;
    private static final float DEAD = 0.15f, FAST = 0.75f, SLOW = 0.4f, ASPECT = 16f / 9f;

    float x = 0.5f, y = 0.5f;
    boolean visible, down;
    boolean line;
    private boolean fingerWas, swallow, over, starts;
    private long last, used;

    static boolean moves(float sx, float sy) { return Math.hypot(sx, sy) > DEAD; }

    void line(boolean on, float[] start) {
        line = on;
        over = !on;
        starts = on && start != null;
        if (starts) put(start);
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
        if (starts) visible = true;
        if (moving && !visible) {
            visible = true;
            dt = 0;
        }
        if (moving) used = now;
        if (visible && !down && !line && now - used > HIDE_MS) visible = false;
        if (!finger) swallow = false;
        down = visible && finger && (down || !fingerWas);
        if (down) swallow = true;
        fingerWas = finger;
        if (!visible || !moving) return;
        float len = Math.min(1, (float) Math.hypot(sx, sy)), k = (len - DEAD) / (1 - DEAD);
        float step = k * k * (down ? SLOW : FAST) * dt / len;
        x = Math.max(0, Math.min(1, x + sx * step));
        y = Math.max(0, Math.min(1, y - sy * step * ASPECT));
    }

    void hide() { visible = down = false; }

    boolean runs() { return visible || starts; }

    int buttons(int b) {
        if ((b & Native.A) == 0) swallow = false;
        return visible || swallow ? b & ~Native.A : b;
    }
}
