package io.github.somecomputerguy.paintsplash;

final class LyingRule {
    static final float DOWN = -9, UP = -7, STILL = 0.6f;
    static final long HOLD_MS = 700, LOST_MS = 3000;

    private boolean near, down;
    private float x, y, z, facing;
    private long stillSince = -1, lastAt;

    boolean down() { return down; }

    boolean proximity(boolean near, long now) {
        this.near = near;
        return decide(now);
    }

    boolean gravity(float gx, float gy, float gz, long now) {
        float dx = gx - x, dy = gy - y, dz = gz - z;
        if (stillSince < 0 || now - lastAt > LOST_MS || dx * dx + dy * dy + dz * dz > STILL * STILL) {
            stillSince = now;
            x = gx;
            y = gy;
            z = gz;
        }
        facing = gz;
        lastAt = now;
        return decide(now);
    }

    boolean look(long now) {
        if (down && now - lastAt > LOST_MS) reset();
        return down;
    }

    void reset() {
        near = down = false;
        stillSince = -1;
    }

    private boolean decide(long now) {
        down = near && stillSince >= 0 && (down ? facing < UP : facing < DOWN && now - stillSince >= HOLD_MS);
        return down;
    }
}
