package io.github.somecomputerguy.paintsplash;

import java.nio.ShortBuffer;
import java.util.ArrayList;
import java.util.List;

/** The menu's music and sounds while SurroundSound plays 5.1: a stereo track of their own would make HDMI change its format. They go to front left and right. */
final class MenuMix {
    private MenuMix() {}

    static final int RATE = 48000, CHANNELS = 6;
    private static final int OFF = 0, COMING = 1, ON = 2, SOUNDS = 4;
    private static final long OPENS_MS = 2000;

    private static int state = OFF;
    private static final List<Voice> voices = new ArrayList<>();

    /** an output may open now: music that starts waits for the answer */
    static synchronized void coming() { if (state == OFF) state = COMING; }

    static synchronized void on() {
        state = ON;
        MenuMix.class.notifyAll();
    }

    static synchronized void off() {
        if (state == ON) MenuSounds.forget();
        state = OFF;
        for (Voice v : voices) v.gone = true;
        voices.clear();
        MenuMix.class.notifyAll();
    }

    static synchronized boolean isOn() { return state == ON; }

    /** Null: the sound goes out as stereo. */
    static synchronized Voice music(int rate) {
        if (rate != RATE) return null;
        try {
            for (long end = System.nanoTime() + OPENS_MS * 1_000_000, left; state == COMING && (left = (end - System.nanoTime()) / 1_000_000) > 0; ) MenuMix.class.wait(left);
        } catch (InterruptedException e) {
            Thread.currentThread().interrupt();
        }
        if (state != ON) return null;
        Voice v = new Voice(new short[2 * (RATE / 10)], 1, false);
        voices.add(v);
        return v;
    }

    static synchronized void sound(short[] stereo, float gain) {
        if (state != ON) return;
        Voice oldest = null;
        int playing = 0;
        for (Voice v : voices) {
            if (!v.sound) continue;
            if (playing++ == 0) oldest = v;
        }
        if (playing >= SOUNDS) voices.remove(oldest);
        Voice v = new Voice(stereo, gain, true);
        v.written = stereo.length / 2;
        v.ended = true;
        voices.add(v);
    }

    static synchronized void add(ShortBuffer six, int frames) {
        for (int i = voices.size() - 1; i >= 0; i--) if (!voices.get(i).add(six, frames)) voices.remove(i);
        MenuMix.class.notifyAll();
    }

    /** Everything here with the lock of MenuMix. */
    static final class Voice {
        private final short[] ring;
        private final int size;
        private final float gain;
        private final boolean sound;
        private long read, written;
        private boolean ended, gone;

        private Voice(short[] ring, float gain, boolean sound) {
            this.ring = ring;
            size = ring.length / 2;
            this.gain = gain;
            this.sound = sound;
        }

        /** Waits for room. Returns how far it came; before n: this voice has ended or the output is gone. */
        int write(short[] pcm, int from, int n, int channels) {
            synchronized (MenuMix.class) {
                int at = from;
                while (at + channels <= n && !ended && !gone) {
                    if (written - read >= size) {
                        try {
                            MenuMix.class.wait();
                        } catch (InterruptedException e) {
                            Thread.currentThread().interrupt();
                            return at;
                        }
                        continue;
                    }
                    int to = (int) (written++ % size) * 2;
                    ring[to] = pcm[at];
                    ring[to + 1] = pcm[channels > 1 ? at + 1 : at];
                    at += channels;
                }
                return at;
            }
        }

        /** What waits to be heard fades within this time, nothing comes after it. */
        void end(int ms) {
            synchronized (MenuMix.class) {
                if (ended) return;
                ended = true;
                int keep = (int) Math.min(written - read, (long) ms * RATE / 1000);
                written = read + keep;
                for (int i = 0; i < keep; i++) {
                    int at = (int) ((read + i) % size) * 2;
                    ring[at] = (short) (ring[at] * (keep - i) / (keep + 1));
                    ring[at + 1] = (short) (ring[at + 1] * (keep - i) / (keep + 1));
                }
                MenuMix.class.notifyAll();
            }
        }

        private boolean add(ShortBuffer six, int frames) {
            for (int i = 0; i < frames && read < written; i++, read++) {
                for (int c = 0; c < 2; c++) {
                    int at = i * CHANNELS + c;
                    six.put(at, (short) Math.max(-32768, Math.min(32767, six.get(at) + Math.round(ring[(int) (read % size) * 2 + c] * gain))));
                }
            }
            return !ended || read < written;
        }
    }
}
