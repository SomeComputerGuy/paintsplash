package io.github.somecomputerguy.paintsplash;

final class StickPointer {
    static final long HIDE_MS = 10000;
    private static final float DEAD = 0.15f, FAST = 0.75f, SLOW = 0.4f, ASPECT = 16f / 9f;

    float x = 0.5f, y = 0.5f;
    boolean visible, down;
    private boolean fingerWas, swallow;
    private long last, used;

    static boolean moves(float sx, float sy) { return Math.hypot(sx, sy) > DEAD; }

    void step(long now, float sx, float sy, boolean finger, boolean walking) {
        float dt = Math.min(now - last, 50) / 1000f;
        last = now;
        boolean moving = moves(sx, sy);
        if (walking && !down && !moving) visible = false;
        if (moving && !visible) {
            visible = true;
            dt = 0;
        }
        if (moving || down) used = now;
        if (visible && now - used > HIDE_MS) visible = false;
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

    int buttons(int b) { return visible || swallow ? b & ~Native.A : b; }
}
