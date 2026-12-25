package io.github.somecomputerguy.paintsplash;

import android.content.Context;
import android.hardware.Sensor;
import android.hardware.SensorEvent;
import android.hardware.SensorEventListener;
import android.hardware.SensorManager;
import android.os.Handler;
import android.os.Looper;
import android.os.PowerManager;
import android.os.SystemClock;

final class FaceDown implements SensorEventListener {
    interface Changed { void lying(boolean down); }

    private final SensorManager sensors;
    private final Sensor gravity, proximity;
    private final PowerManager.WakeLock dark;
    private final Changed changed;
    private final LyingRule rule = new LyingRule();
    private final Handler handler = new Handler(Looper.getMainLooper());
    private boolean on, down;
    private final Runnable watch = this::look;

    FaceDown(Context c, Changed changed) {
        this.changed = changed;
        sensors = c.getSystemService(SensorManager.class);
        proximity = sensors.getDefaultSensor(Sensor.TYPE_PROXIMITY);
        Sensor g = sensors.getDefaultSensor(Sensor.TYPE_GRAVITY);
        gravity = g != null ? g : sensors.getDefaultSensor(Sensor.TYPE_ACCELEROMETER);
        PowerManager power = c.getSystemService(PowerManager.class);
        dark = proximity != null && gravity != null && power.isWakeLockLevelSupported(PowerManager.PROXIMITY_SCREEN_OFF_WAKE_LOCK)
                ? power.newWakeLock(PowerManager.PROXIMITY_SCREEN_OFF_WAKE_LOCK, "paintsplash:facedown") : null;
        if (dark != null) dark.setReferenceCounted(false);
    }

    boolean possible() { return dark != null; }

    boolean down() { return down; }

    void sleep() { if (dark.isHeld()) dark.release(); }

    void run(boolean wanted) {
        wanted &= possible();
        if (wanted == on) return;
        on = wanted;
        if (on) {
            on = sensors.registerListener(this, gravity, SensorManager.SENSOR_DELAY_NORMAL, handler)
                    & sensors.registerListener(this, proximity, SensorManager.SENSOR_DELAY_NORMAL, handler);
            if (on) return;
        }
        sensors.unregisterListener(this);
        rule.reset();
        tell();
    }

    @Override
    public void onSensorChanged(SensorEvent e) {
        if (!on) return;
        long now = SystemClock.elapsedRealtime();
        if (e.sensor.getType() == Sensor.TYPE_PROXIMITY) rule.proximity(e.values[0] < proximity.getMaximumRange(), now);
        else rule.gravity(e.values[0], e.values[1], e.values[2], now);
        tell();
    }

    @Override public void onAccuracyChanged(Sensor sensor, int accuracy) {}

    private void look() {
        rule.look(SystemClock.elapsedRealtime());
        tell();
        if (down) handler.postDelayed(watch, LyingRule.LOST_MS / 3);
    }

    private void tell() {
        if (rule.down() == down) return;
        down = rule.down();
        handler.removeCallbacks(watch);
        if (down) {
            dark.acquire();
            handler.postDelayed(watch, LyingRule.LOST_MS / 3);
        } else if (dark.isHeld()) dark.release();
        changed.lying(down);
    }
}
