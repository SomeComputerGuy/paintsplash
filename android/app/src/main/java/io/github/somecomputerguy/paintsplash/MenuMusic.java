package io.github.somecomputerguy.paintsplash;

import android.media.AudioAttributes;
import android.media.AudioFormat;
import android.media.AudioTrack;
import android.media.MediaCodec;
import android.media.MediaExtractor;
import android.media.MediaFormat;
import android.media.VolumeShaper;
import android.os.Handler;
import android.os.Looper;

import java.io.File;
import java.nio.ByteBuffer;
import java.nio.ByteOrder;
import java.nio.ShortBuffer;
import java.util.function.Supplier;

final class MenuMusic {
    private MenuMusic() {}

    static final String KEY = "menu_music";
    static final String TRACK = "content/sound/stream/BGM_SYS_Title_aac.aac";
    private static final int FADE_MS = 400;
    static final int CUT_MS = 40;
    private static final int HALT_MS = 5;
    static final float CEILING = 31000f, RELEASE = 2.1e-4f;

    static final AudioAttributes SOUND = new AudioAttributes.Builder().setUsage(AudioAttributes.USAGE_GAME)
            .setContentType(AudioAttributes.CONTENT_TYPE_MUSIC).build();

    private static Player player;

    static File track(String gameDir) { return track(gameDir, TRACK); }

    static File track(String gameDir, String name) {
        File f = new File(gameDir, name);
        return f.isFile() ? f : null;
    }

    static float gain(int db) { return (float) Math.pow(10, MenuRules.boost(db) / 20.0); }

    static final class Level {
        float limit = 1, fade, fadeTo = 1, fadeStep;
        volatile float gain = 1, volume = 1;

        void fade(float to, long ms, int rate) {
            fadeTo = to;
            fadeStep = Math.abs(to - fade) / Math.max(1, ms * rate / 1000f);
        }

        void process(short[] pcm, int n, int channels) {
            float g = gain, v = MainActivity.muted ? 0 : volume;
            for (int i = 0; i + channels <= n; i += channels) {
                fade = fade < fadeTo ? Math.min(fadeTo, fade + fadeStep) : Math.max(fadeTo, fade - fadeStep);
                float peak = 0;
                for (int c = 0; c < channels; c++) peak = Math.max(peak, Math.abs(pcm[i + c] * g));
                limit = Math.min(peak > CEILING ? CEILING / peak : 1f, limit + (1f - limit) * RELEASE);
                float k = g * limit * fade * v;
                for (int c = 0; c < channels; c++) pcm[i + c] = (short) Math.max(-32768, Math.min(32767, Math.round(pcm[i + c] * k)));
            }
        }
    }

    static final class Player extends Thread {
        private final File file;
        volatile long at;
        final Level level = new Level();
        Supplier<File> next = () -> null;
        long fadeIn = FADE_MS;
        private volatile boolean done;
        private volatile long fadeOutMs = -1;
        private volatile AudioTrack track;
        private volatile MenuMix.Voice voice;
        private VolumeShaper shaper;

        Player(MainActivity a, File file, long from) {
            super("menu-music");
            this.file = file;
            at = from;
            level.gain = gain(a.prefs.getInt("audio_boost_db", 0));
            level.volume = MenuRules.volumeGain(a.prefs.getInt("music_volume", 100));
        }

        void fadeOut(long ms) { fadeOutMs = ms; }

        /** ends within a moment, also what already waits to be heard */
        void cut() {
            MenuMix.Voice v = voice;
            if (v != null) {
                done = true;
                v.end(CUT_MS);
                return;
            }
            AudioTrack t = track;
            if (t == null) {
                halt();
                return;
            }
            try {
                shaper = t.createVolumeShaper(new VolumeShaper.Configuration.Builder().setCurve(new float[] {0, 1}, new float[] {1, 0}).setDuration(CUT_MS).build());
                shaper.apply(VolumeShaper.Operation.PLAY);
            } catch (RuntimeException ignored) {}
            new Handler(Looper.getMainLooper()).postDelayed(this::halt, 2 * CUT_MS);
        }

        void halt() {
            done = true;
            MenuMix.Voice v = voice;
            if (v != null) v.end(HALT_MS);
            AudioTrack t = track;
            if (t != null && t.getState() == AudioTrack.STATE_INITIALIZED) {
                try {
                    t.pause();
                    t.flush();
                } catch (IllegalStateException ignored) {}
            }
        }

        /** Into the 5.1 output while it runs, else to a stereo track; changes over when the output does. */
        private void sound(short[] pcm, int n, int rate, int ch) {
            int sent = 0;
            MenuMix.Voice v = voice;
            if (v != null) sent = v.write(pcm, 0, n, ch);
            if (sent == n || done) return;
            voice = v = track == null || MenuMix.isOn() ? MenuMix.music(rate) : null;
            if (v != null) {
                release();
                sent = v.write(pcm, sent, n, ch);
                if (sent == n || done) return;
                voice = null;
            }
            AudioTrack out = track;
            if (out == null) {
                int mask = ch == 1 ? AudioFormat.CHANNEL_OUT_MONO : AudioFormat.CHANNEL_OUT_STEREO;
                out = new AudioTrack.Builder()
                        .setAudioAttributes(SOUND)
                        .setAudioFormat(new AudioFormat.Builder().setEncoding(AudioFormat.ENCODING_PCM_16BIT).setSampleRate(rate).setChannelMask(mask).build())
                        .setBufferSizeInBytes(Math.max(AudioTrack.getMinBufferSize(rate, mask, AudioFormat.ENCODING_PCM_16BIT), rate * ch / 5))
                        .setTransferMode(AudioTrack.MODE_STREAM).build();
                track = out;
                if (!done) out.play();
            }
            out.write(pcm, sent, n - sent);
        }

        private void release() {
            AudioTrack out = track;
            track = null;
            if (out == null) return;
            try {
                if (out.getState() == AudioTrack.STATE_INITIALIZED) {
                    out.pause();
                    out.flush();
                }
            } catch (IllegalStateException ignored) {}
            try { out.release(); } catch (RuntimeException ignored) {}
        }

        @Override
        public void run() {
            MediaExtractor ex = new MediaExtractor();
            MediaCodec codec = null;
            try {
                ex.setDataSource(file.getAbsolutePath());
                MediaFormat f = ex.getTrackFormat(0);
                ex.selectTrack(0);
                if (at > 0) ex.seekTo(at, MediaExtractor.SEEK_TO_CLOSEST_SYNC);
                int rate = f.getInteger(MediaFormat.KEY_SAMPLE_RATE), ch = f.getInteger(MediaFormat.KEY_CHANNEL_COUNT);
                codec = MediaCodec.createDecoderByType(f.getString(MediaFormat.KEY_MIME));
                codec.configure(f, null, null, 0);
                codec.start();
                level.fade(1, fadeIn, rate);
                MediaCodec.BufferInfo info = new MediaCodec.BufferInfo();
                short[] pcm = new short[0];
                while (!done) {
                    long fo = fadeOutMs;
                    if (fo >= 0) {
                        fadeOutMs = -1;
                        level.fade(0, fo, rate);
                    }
                    int in = codec.dequeueInputBuffer(10_000);
                    if (in >= 0) {
                        ByteBuffer b = codec.getInputBuffer(in);
                        int size = ex.readSampleData(b, 0);
                        if (size < 0) {
                            File song = next.get();
                            if (song != null) {
                                ex.release();
                                ex = new MediaExtractor();
                                ex.setDataSource(song.getAbsolutePath());
                                ex.selectTrack(0);
                            } else ex.seekTo(0, MediaExtractor.SEEK_TO_CLOSEST_SYNC);
                            size = ex.readSampleData(b, 0);
                        }
                        if (size < 0) break;
                        at = Math.max(0, ex.getSampleTime());
                        codec.queueInputBuffer(in, 0, size, at, 0);
                        ex.advance();
                    }
                    int o = codec.dequeueOutputBuffer(info, 10_000);
                    if (o < 0) continue;
                    ByteBuffer ob = codec.getOutputBuffer(o);
                    int n = ob != null ? info.size / 2 : 0;
                    if (n > 0) {
                        ob.position(info.offset);
                        ob.limit(info.offset + n * 2);
                        ShortBuffer s = ob.order(ByteOrder.nativeOrder()).asShortBuffer();
                        if (pcm.length < n) pcm = new short[n];
                        s.get(pcm, 0, n);
                    }
                    codec.releaseOutputBuffer(o, false);
                    if (n > 0 && !done) {
                        level.process(pcm, n, ch);
                        sound(pcm, n, rate, ch);
                    }
                }
            } catch (java.io.IOException | RuntimeException e) {
                android.util.Log.w("paintsplash", "menu music stopped", e);
            } finally {
                release();
                MenuMix.Voice v = voice;
                if (v != null) v.end(HALT_MS);
                if (codec != null) try { codec.release(); } catch (RuntimeException ignored) {}
                try { ex.release(); } catch (RuntimeException ignored) {}
                synchronized (MenuMusic.class) {
                    if (player == this) player = null;
                }
            }
        }
    }

    static boolean enabled(MainActivity a) { return a.prefs.getBoolean(KEY, true); }

    static synchronized void play(MainActivity a, boolean on) {
        if (!on || !enabled(a)) {
            stop();
            return;
        }
        if (player != null) return;
        File f = track(a.gameDir());
        if (f == null) return;
        player = new Player(a, f, 0);
        player.start();
    }

    static void tap(MainActivity a) {
        boolean on = !enabled(a);
        a.prefs.edit().putBoolean(KEY, on).apply();
        play(a, on);
    }

    static synchronized void boost(int db) {
        if (player != null) player.level.gain = gain(db);
    }

    static synchronized void volume(int percent) {
        if (player != null) player.level.volume = MenuRules.volumeGain(percent);
    }

    static synchronized void fadeOut(long ms) {
        if (player != null) player.fadeOut(ms);
    }

    private static synchronized void stop() {
        if (player != null) player.halt();
        player = null;
    }
}
