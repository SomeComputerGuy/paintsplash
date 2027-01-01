package io.github.somecomputerguy.paintsplash;

import android.content.Context;
import android.media.AudioAttributes;
import android.media.AudioDeviceCallback;
import android.media.AudioDeviceInfo;
import android.media.AudioFormat;
import android.media.AudioManager;
import android.media.AudioProfile;
import android.media.AudioTimestamp;
import android.media.AudioTrack;
import android.os.Build;
import android.os.Handler;
import android.os.Looper;
import android.os.Process;

import java.nio.ByteBuffer;
import java.nio.ByteOrder;
import java.nio.ShortBuffer;

/** Plays the game's sound and the menu's (MenuMix) as 5.1 while an output that takes it is connected. AAudio knows speaker positions only from Android 12L on. */
final class SurroundSound extends AudioDeviceCallback implements Runnable {
    private static final int RATE = MenuMix.RATE, CHANNELS = MenuMix.CHANNELS, STEP = 240, STEP_BYTES = STEP * CHANNELS * 2;
    private static final int MOST = RATE / 10, GROWS = 2 * STEP, LATE = RATE / 200, SETTLED = 5 * RATE;
    private static final long MILLISECOND = 1_000_000L, NOT_STARTED = 60 * MILLISECOND, GONE = 5000 * MILLISECOND;
    private static final AudioAttributes USE = new AudioAttributes.Builder().setUsage(AudioAttributes.USAGE_GAME).setContentType(AudioAttributes.CONTENT_TYPE_MUSIC).build();
    private static final AudioFormat SIX = new AudioFormat.Builder().setSampleRate(RATE).setChannelMask(AudioFormat.CHANNEL_OUT_5POINT1).setEncoding(AudioFormat.ENCODING_PCM_16BIT).build();

    private static SurroundSound current;
    private static Thread last;

    private final AudioManager audio;
    private final Thread before;
    private boolean stop, woken, devicesChanged;
    private int filled = RATE / 50;  // frames kept in the track; what an output needed once holds for the next start too

    private SurroundSound(AudioManager audio, Thread before) {
        this.audio = audio;
        this.before = before;
    }

    static synchronized void want(boolean on) {
        MainActivity a = MainActivity.instance;
        if (current != null && on) MenuMix.coming();
        if (current != null) current.wake(!on);
        if (!on) current = null;
        else if (current == null && a != null) {
            current = new SurroundSound((AudioManager) a.getApplicationContext().getSystemService(Context.AUDIO_SERVICE), last);
            last = new Thread(current, "surround sound");
            last.start();
        }
    }

    private synchronized void wake(boolean end) {
        stop |= end;
        woken = true;
        notifyAll();
    }

    private synchronized boolean stopped() { return stop; }

    private synchronized boolean takeDevicesChanged() {
        boolean was = devicesChanged;
        devicesChanged = false;
        return was;
    }

    /** Only here a wake-up is used up: one that comes while sound plays or ends is still there afterwards. */
    private synchronized void rest() throws InterruptedException {
        while (!stop && !woken) wait();
        woken = false;
    }

    private synchronized void changed() {
        devicesChanged = true;
        wake(false);
    }

    @Override public void onAudioDevicesAdded(AudioDeviceInfo[] added) { changed(); }

    @Override public void onAudioDevicesRemoved(AudioDeviceInfo[] removed) { changed(); }

    @Override public void run() {
        Process.setThreadPriority(Process.THREAD_PRIORITY_URGENT_AUDIO);
        try {
            if (before != null) before.join();
            audio.registerAudioDeviceCallback(this, new Handler(Looper.getMainLooper()));
            while (!stopped()) {
                if (Native.surroundRuns()) {
                    MenuMix.coming();
                    if (!play()) Native.surroundTaken(0);
                }
                MenuMix.off();
                rest();
            }
        } catch (InterruptedException e) {
            Thread.currentThread().interrupt();
        } finally {
            audio.unregisterAudioDeviceCallback(this);
            Native.surroundTaken(0);
            MenuMix.off();
        }
    }

    /** Before Android 12 a device lists the channels of all formats together, Dolby and DTS too: then only a first sieve for playsSix. */
    private static boolean takesSix(AudioDeviceInfo d) {
        if (Build.VERSION.SDK_INT < Build.VERSION_CODES.S) return listsSix(d.getChannelMasks());
        for (AudioProfile p : d.getAudioProfiles()) if (p.getFormat() == AudioFormat.ENCODING_PCM_16BIT && listsSix(p.getChannelMasks())) return true;
        return false;
    }

    private static boolean listsSix(int[] masks) {
        for (int mask : masks) if (Integer.bitCount(mask) >= CHANNELS) return true;
        return false;
    }

    /** Is there an output that plays this very format as it is? Without one Android mixes six channels down to two and says nothing. */
    @SuppressWarnings("deprecation")
    private static boolean playsSix() { return AudioTrack.isDirectPlaybackSupported(SIX, USE); }

    /** Headphones and Bluetooth go before HDMI. */
    private boolean fits() {
        if (!playsSix()) return false;
        boolean six = false;
        for (AudioDeviceInfo d : audio.getDevices(AudioManager.GET_DEVICES_OUTPUTS)) {
            if (takesSix(d)) {
                six = true;
                continue;
            }
            switch (d.getType()) {
                case AudioDeviceInfo.TYPE_WIRED_HEADPHONES:
                case AudioDeviceInfo.TYPE_WIRED_HEADSET:
                case AudioDeviceInfo.TYPE_USB_HEADSET:
                case AudioDeviceInfo.TYPE_USB_DEVICE:
                case AudioDeviceInfo.TYPE_BLUETOOTH_A2DP:
                case AudioDeviceInfo.TYPE_HEARING_AID:
                case AudioDeviceInfo.TYPE_BLE_HEADSET:
                case AudioDeviceInfo.TYPE_BLE_SPEAKER:
                    return false;
                default:
            }
        }
        return six;
    }

    private static AudioTrack open() {
        int bytes = AudioTrack.getMinBufferSize(RATE, AudioFormat.CHANNEL_OUT_5POINT1, AudioFormat.ENCODING_PCM_16BIT);
        if (bytes <= 0) return null;
        try {
            AudioTrack t = new AudioTrack.Builder().setAudioAttributes(USE).setAudioFormat(SIX)
                    .setBufferSizeInBytes(Math.max(bytes, MOST * CHANNELS * 2)).build();
            if (t.getState() == AudioTrack.STATE_INITIALIZED) return t;
            t.release();
        } catch (UnsupportedOperationException | IllegalArgumentException e) {
            return null;
        }
        return null;
    }

    /** False: nothing here takes 5.1. */
    private boolean play() throws InterruptedException {
        takeDevicesChanged();
        if (!fits()) return false;
        AudioTrack t = open();
        if (t == null) return false;
        try {
            t.setBufferSizeInFrames(filled);
            Native.surroundTaken(t.getBufferSizeInFrames());
            MenuMix.on();
            t.play();
            boolean six = feed(t);
            t.pause();
            t.flush();
            return six;
        } catch (IllegalStateException e) {
            return false;
        } finally {
            t.release();
        }
    }

    private boolean grow(AudioTrack t) {
        int now = t.getBufferSizeInFrames(), then = t.setBufferSizeInFrames(Math.min(t.getBufferCapacityInFrames(), now + GROWS));
        if (then <= now) return false;
        filled = then;
        return true;
    }

    /**
     * Until the app leaves the front (true) or the output is gone (false). Starts with little sound in the track and keeps more whenever the
     * output ran dry. An output of its own for 5.1 does not count that as an underrun: it shows as sound taken later than it plays.
     */
    private boolean feed(AudioTrack t) throws InterruptedException {
        ByteBuffer sound = ByteBuffer.allocateDirect(STEP_BYTES).order(ByteOrder.nativeOrder());
        ShortBuffer samples = sound.asShortBuffer();
        long start = System.nanoTime(), taken = 0, report = SETTLED, least = Long.MAX_VALUE, before = Long.MAX_VALUE;
        int underruns = 0;
        AudioTimestamp at = new AudioTimestamp();
        for (long steps = 1; !stopped() && Native.surroundPull(sound, STEP); steps++) {
            sound.clear();
            MenuMix.add(samples, STEP);
            for (long since = System.nanoTime(); sound.hasRemaining(); ) {
                int bytes = t.write(sound, sound.remaining(), AudioTrack.WRITE_NON_BLOCKING);
                if (bytes < 0) return false;
                if (bytes > 0) {
                    since = System.nanoTime();
                    continue;
                }
                if (stopped()) return true;
                long waited = System.nanoTime() - since;
                if (waited > GONE) return false;
                // nothing taken yet: an output that wants a larger block than the track holds never starts
                if (taken <= t.getBufferSizeInFrames() && waited > NOT_STARTED && grow(t)) since = System.nanoTime();
                else Thread.sleep(2);
            }
            taken += STEP;

            least = Math.min(least, (System.nanoTime() - start) * RATE / (1000 * MILLISECOND) - taken);
            int counted = t.getUnderrunCount();
            boolean dry = counted > underruns;
            underruns = counted;
            if (steps % 200 == 0) {
                dry |= before != Long.MAX_VALUE && least > before + LATE;
                before = steps == 200 ? Long.MAX_VALUE : least;  // the first second holds the start of the output
                least = Long.MAX_VALUE;
            }
            if (dry && grow(t)) report = taken + SETTLED;
            if (taken >= report && t.getTimestamp(at)) {
                long played = at.framePosition + (System.nanoTime() - at.nanoTime) * RATE / (1000 * MILLISECOND);
                Native.surroundDelay((int) (taken - played), t.getBufferSizeInFrames(), underruns);
                report = Long.MAX_VALUE;
            }
            AudioDeviceInfo to = steps % 100 == 0 ? t.getRoutedDevice() : null;
            if (to != null && !takesSix(to) || takeDevicesChanged() && !fits()) return false;
        }
        return true;
    }
}
