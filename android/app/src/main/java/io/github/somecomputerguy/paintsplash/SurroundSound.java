package io.github.somecomputerguy.paintsplash;

import android.content.Context;
import android.media.AudioAttributes;
import android.media.AudioDeviceCallback;
import android.media.AudioDeviceInfo;
import android.media.AudioFormat;
import android.media.AudioManager;
import android.media.AudioTimestamp;
import android.media.AudioTrack;
import android.os.Handler;
import android.os.Looper;
import android.os.Process;

import java.nio.ByteBuffer;
import java.nio.ByteOrder;

/** Plays the game's sound as 5.1 while an output that takes it is connected. AAudio knows speaker positions only from Android 12L on. */
final class SurroundSound extends AudioDeviceCallback implements Runnable {
    private static final int RATE = 48000, CHANNELS = 6, STEP = 240, STEP_BYTES = STEP * CHANNELS * 2;

    private static SurroundSound current;
    private static Thread last;

    private final AudioManager audio;
    private final Thread before;
    private boolean stop, woken;

    private SurroundSound(AudioManager audio, Thread before) {
        this.audio = audio;
        this.before = before;
    }

    static synchronized void want(boolean on) {
        MainActivity a = MainActivity.instance;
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

    private synchronized boolean takeWake() {
        boolean was = woken;
        woken = false;
        return was;
    }

    private synchronized void rest() throws InterruptedException {
        while (!stop && !woken) wait();
    }

    @Override public void onAudioDevicesAdded(AudioDeviceInfo[] added) { wake(false); }

    @Override public void onAudioDevicesRemoved(AudioDeviceInfo[] removed) { wake(false); }

    @Override public void run() {
        Process.setThreadPriority(Process.THREAD_PRIORITY_URGENT_AUDIO);
        try {
            if (before != null) before.join();
            audio.registerAudioDeviceCallback(this, new Handler(Looper.getMainLooper()));
            while (!stopped()) {
                takeWake();
                if (Native.surroundRuns() && !play()) Native.surroundTaken(0);
                rest();
            }
        } catch (InterruptedException e) {
            Thread.currentThread().interrupt();
        } finally {
            audio.unregisterAudioDeviceCallback(this);
            Native.surroundTaken(0);
        }
    }

    private static boolean takesSix(AudioDeviceInfo d) {
        for (int mask : d.getChannelMasks()) if (Integer.bitCount(mask) >= CHANNELS) return true;
        return false;
    }

    /** Headphones and Bluetooth go before HDMI. */
    private boolean fits() {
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
            AudioTrack t = new AudioTrack.Builder()
                    .setAudioAttributes(new AudioAttributes.Builder().setUsage(AudioAttributes.USAGE_GAME).setContentType(AudioAttributes.CONTENT_TYPE_MUSIC).build())
                    .setAudioFormat(new AudioFormat.Builder().setSampleRate(RATE).setChannelMask(AudioFormat.CHANNEL_OUT_5POINT1).setEncoding(AudioFormat.ENCODING_PCM_16BIT).build())
                    .setBufferSizeInBytes(bytes).build();
            if (t.getState() == AudioTrack.STATE_INITIALIZED) return t;
            t.release();
        } catch (UnsupportedOperationException | IllegalArgumentException e) {
            return null;
        }
        return null;
    }

    /** False: nothing here takes 5.1. */
    private boolean play() {
        if (!fits()) return false;
        AudioTrack t = open();
        if (t == null) return false;
        boolean six = true;
        try {
            Native.surroundTaken(t.getBufferSizeInFrames());
            t.play();
            ByteBuffer sound = ByteBuffer.allocateDirect(STEP_BYTES).order(ByteOrder.nativeOrder());
            AudioTimestamp at = new AudioTimestamp();
            for (long steps = 1; !stopped() && Native.surroundPull(sound, STEP); steps++) {
                sound.clear();
                if (t.write(sound, STEP_BYTES, AudioTrack.WRITE_BLOCKING) != STEP_BYTES) {  // the output is gone
                    six = false;
                    break;
                }
                AudioDeviceInfo to = steps % 100 == 0 ? t.getRoutedDevice() : null;
                if (to != null && !takesSix(to) || takeWake() && !fits()) {
                    six = false;
                    break;
                }
                if (steps == 1000 && t.getTimestamp(at)) {
                    long played = at.framePosition + (System.nanoTime() - at.nanoTime) * RATE / 1_000_000_000L;
                    Native.surroundLatency((int) ((steps * STEP - played) * 1000 / RATE));
                }
            }
            t.pause();
            t.flush();
        } catch (IllegalStateException e) {
            six = false;
        } finally {
            t.release();
        }
        return six;
    }
}
