package io.github.somecomputerguy.paintsplash;

import android.media.AudioAttributes;
import android.media.AudioFormat;
import android.media.AudioTrack;
import android.media.MediaCodec;
import android.media.MediaExtractor;
import android.media.MediaFormat;

import java.io.File;
import java.nio.ByteBuffer;
import java.nio.ByteOrder;
import java.nio.ShortBuffer;

final class MenuMusic {
    private MenuMusic() {}

    static final String TRACK = "content/sound/stream/BGM_SYS_Title_aac.aac";
    private static final int FADE_MS = 400;
    static final float CEILING = 31000f, RELEASE = 2.1e-4f;

    private static Player player;

    static File track(String gameDir) {
        File f = new File(gameDir, TRACK);
        return f.isFile() ? f : null;
    }

    static float gain(int db) { return (float) Math.pow(10, MenuRules.boost(db) / 20.0); }

    static final class Level {
        float limit = 1, fade, fadeTo = 1, fadeStep;
        volatile float gain = 1;

        void fade(float to, long ms, int rate) {
            fadeTo = to;
            fadeStep = Math.abs(to - fade) / Math.max(1, ms * rate / 1000f);
        }

        void process(short[] pcm, int n, int channels) {
            float g = gain;
            for (int i = 0; i + channels <= n; i += channels) {
                fade = fade < fadeTo ? Math.min(fadeTo, fade + fadeStep) : Math.max(fadeTo, fade - fadeStep);
                float peak = 0;
                for (int c = 0; c < channels; c++) peak = Math.max(peak, Math.abs(pcm[i + c] * g));
                limit = Math.min(peak > CEILING ? CEILING / peak : 1f, limit + (1f - limit) * RELEASE);
                float k = g * limit * fade;
                for (int c = 0; c < channels; c++) pcm[i + c] = (short) Math.max(-32768, Math.min(32767, Math.round(pcm[i + c] * k)));
            }
        }
    }

    private static final class Player extends Thread {
        private final File file;
        final Level level = new Level();
        private volatile boolean done;
        private volatile long fadeOutMs = -1;

        Player(File file, int db) {
            super("menu-music");
            this.file = file;
            level.gain = gain(db);
        }

        @Override
        public void run() {
            MediaExtractor ex = new MediaExtractor();
            MediaCodec codec = null;
            AudioTrack out = null;
            try {
                ex.setDataSource(file.getAbsolutePath());
                MediaFormat f = ex.getTrackFormat(0);
                ex.selectTrack(0);
                int rate = f.getInteger(MediaFormat.KEY_SAMPLE_RATE), ch = f.getInteger(MediaFormat.KEY_CHANNEL_COUNT);
                codec = MediaCodec.createDecoderByType(f.getString(MediaFormat.KEY_MIME));
                codec.configure(f, null, null, 0);
                codec.start();
                int mask = ch == 1 ? AudioFormat.CHANNEL_OUT_MONO : AudioFormat.CHANNEL_OUT_STEREO;
                out = new AudioTrack.Builder()
                        .setAudioAttributes(new AudioAttributes.Builder().setUsage(AudioAttributes.USAGE_GAME)
                                .setContentType(AudioAttributes.CONTENT_TYPE_MUSIC).build())
                        .setAudioFormat(new AudioFormat.Builder().setEncoding(AudioFormat.ENCODING_PCM_16BIT).setSampleRate(rate).setChannelMask(mask).build())
                        .setBufferSizeInBytes(Math.max(AudioTrack.getMinBufferSize(rate, mask, AudioFormat.ENCODING_PCM_16BIT), rate * ch / 5))
                        .setTransferMode(AudioTrack.MODE_STREAM).build();
                level.fade(1, FADE_MS, rate);
                out.play();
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
                            ex.seekTo(0, MediaExtractor.SEEK_TO_CLOSEST_SYNC);
                            size = ex.readSampleData(b, 0);
                        }
                        codec.queueInputBuffer(in, 0, Math.max(0, size), Math.max(0, ex.getSampleTime()), 0);
                        ex.advance();
                    }
                    int o = codec.dequeueOutputBuffer(info, 10_000);
                    if (o < 0) continue;
                    ShortBuffer s = codec.getOutputBuffer(o).order(ByteOrder.nativeOrder()).asShortBuffer();
                    int n = info.size / 2;
                    if (pcm.length < n) pcm = new short[n];
                    s.position(info.offset / 2);
                    s.get(pcm, 0, n);
                    codec.releaseOutputBuffer(o, false);
                    level.process(pcm, n, ch);
                    out.write(pcm, 0, n);
                }
            } catch (java.io.IOException | RuntimeException e) {
                android.util.Log.w("paintsplash", "menu music stopped", e);
            } finally {
                if (out != null) {
                    out.pause();
                    out.flush();
                    out.release();
                }
                if (codec != null) codec.release();
                ex.release();
            }
        }
    }

    static void play(MainActivity a, boolean on) {
        if (!on) {
            stop();
            return;
        }
        if (player != null) return;
        File f = track(a.gameDir());
        if (f == null) return;
        player = new Player(f, a.prefs.getInt("audio_boost_db", 0));
        player.start();
    }

    static void boost(int db) {
        if (player != null) player.level.gain = gain(db);
    }

    static void fadeOut(long ms) {
        if (player != null) player.fadeOutMs = ms;
    }

    private static void stop() {
        if (player != null) player.done = true;
        player = null;
    }
}
