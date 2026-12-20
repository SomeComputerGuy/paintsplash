package io.github.somecomputerguy.paintsplash;

import android.media.AudioAttributes;
import android.media.MediaPlayer;
import android.media.VolumeShaper;
import android.media.audiofx.LoudnessEnhancer;

import java.io.File;

final class MenuMusic {
    private MenuMusic() {}

    static final String TRACK = "content/sound/stream/BGM_SYS_Title_aac.aac";
    private static final int FADE_MS = 400;

    private static MediaPlayer player;
    private static LoudnessEnhancer boost;

    static File track(String gameDir) {
        File f = new File(gameDir, TRACK);
        return f.isFile() ? f : null;
    }

    static void play(MainActivity a, boolean on) {
        if (!on) {
            stop();
            return;
        }
        if (player != null) return;
        File f = track(a.gameDir());
        if (f == null) return;
        MediaPlayer p = new MediaPlayer();
        try {
            p.setAudioAttributes(new AudioAttributes.Builder().setUsage(AudioAttributes.USAGE_GAME)
                    .setContentType(AudioAttributes.CONTENT_TYPE_MUSIC).build());
            p.setDataSource(f.getAbsolutePath());
            p.setLooping(true);
            p.setOnPreparedListener(x -> {
                int db = Math.max(0, Math.min(12, a.prefs.getInt("audio_boost_db", 0)));
                if (db > 0) {
                    try {
                        boost = new LoudnessEnhancer(x.getAudioSessionId());
                        boost.setTargetGain(db * 100);
                        boost.setEnabled(true);
                    } catch (RuntimeException e) {
                        boost = null;
                    }
                }
                x.createVolumeShaper(new VolumeShaper.Configuration.Builder().setDuration(FADE_MS)
                        .setCurve(new float[] {0f, 1f}, new float[] {0f, 1f})
                        .setInterpolatorType(VolumeShaper.Configuration.INTERPOLATOR_TYPE_LINEAR).build())
                        .apply(VolumeShaper.Operation.PLAY);
                x.start();
            });
            p.setOnErrorListener((x, what, extra) -> {
                if (x == player) stop();
                return true;
            });
            p.prepareAsync();
            player = p;
        } catch (java.io.IOException | RuntimeException e) {
            p.release();
        }
    }

    static void fadeOut(long ms) {
        if (player == null || !player.isPlaying()) return;
        player.createVolumeShaper(new VolumeShaper.Configuration.Builder().setDuration(ms)
                .setCurve(new float[] {0f, 1f}, new float[] {1f, 0f})
                .setInterpolatorType(VolumeShaper.Configuration.INTERPOLATOR_TYPE_LINEAR).build())
                .apply(VolumeShaper.Operation.PLAY);
    }

    private static void stop() {
        if (boost != null) boost.release();
        boost = null;
        if (player != null) player.release();
        player = null;
    }
}
