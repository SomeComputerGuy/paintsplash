package io.github.somecomputerguy.paintsplash;

import android.media.AudioFocusRequest;
import android.media.AudioManager;
import android.os.Handler;
import android.os.Looper;

import java.io.File;
import java.util.function.Predicate;

final class SetupMusic {
    private SetupMusic() {}

    private static final String KEY = "setup_music";
    static final String[] SONGS = {MenuMusic.TRACK,
            "content/sound/stream/BGM_FLD_R1_ch1_aac.aac",
            "content/sound/stream/BGM_SYS_Title_Rag_aac.aac",
            "content/sound/stream/BGM_FLD_TN_ch0_aac.aac",
            "content/sound/stream/BGM_FLD_Y1_aac.aac",
            "content/sound/stream/BGM_FLD_G1_aac.aac",
            "content/sound/stream/BGM_FLD_O1_aac.aac",
            "content/sound/stream/BGM_FLD_B1_aac.aac",
            "content/sound/stream/BGM_FLD_V1_aac.aac",
            "content/sound/stream/BGM_FLD_R2_aac.aac",
            "content/sound/stream/BGM_FLD_Y2_aac.aac",
            "content/sound/stream/BGM_FLD_G2_aac.aac",
            "content/sound/stream/BGM_FLD_O2_aac.aac",
            "content/sound/stream/BGM_FLD_B2_aac.aac",
            "content/sound/stream/BGM_FLD_V2_aac.aac",
            "content/sound/stream/BGM_FLD_R3_aac.aac",
            "content/sound/stream/BGM_FLD_Y3_aac.aac",
            "content/sound/stream/BGM_FLD_G4_aac.aac",
            "content/sound/stream/BGM_FLD_O3_aac.aac",
            "content/sound/stream/BGM_FLD_B3_ch0_aac.aac",
            "content/sound/stream/BGM_FLD_V3_ch0_aac.aac",
            "content/sound/stream/BGM_FLD_O4_aac.aac"};
    private static final int FADE_MS = 400, TAIL_MS = 300;

    private static MenuMusic.Player player;
    private static AudioFocusRequest focus;
    private static long at;
    private static volatile int song;

    static File file(MainActivity a) { return file(a, MenuMusic.TRACK); }

    private static File file(MainActivity a, String name) {
        File f = MenuMusic.track(a.gameDir(), name);
        return f != null ? f : MenuMusic.track(new File(a.baseDir(), "game-extracting").getPath(), name);
    }

    static int after(int song, Predicate<String> there) {
        do song = (song + 1) % SONGS.length;
        while (song > 0 && !there.test(SONGS[song]));
        return song;
    }

    private static File next() {
        MainActivity a = MainActivity.instance;
        if (a == null) return null;
        song = after(song, name -> file(a, name) != null);
        return file(a, SONGS[song]);
    }

    static boolean playing() { return player != null && player.isAlive(); }

    static void play(MainActivity a, boolean asked) {
        AudioManager am = a.getSystemService(AudioManager.class);
        if (playing() || !a.prefs.getBoolean(KEY, true) || file(a) == null || !asked && am.isMusicActive()) return;
        stop(a, false);
        focus = new AudioFocusRequest.Builder(AudioManager.AUDIOFOCUS_GAIN).setAudioAttributes(MenuMusic.SOUND)
                .setOnAudioFocusChangeListener(SetupMusic::focusChanged).build();
        if (am.requestAudioFocus(focus) == AudioManager.AUDIOFOCUS_REQUEST_GRANTED) start(a);
    }

    private static void focusChanged(int change) {
        if (change == AudioManager.AUDIOFOCUS_LOSS || change == AudioManager.AUDIOFOCUS_LOSS_TRANSIENT) halt(false);
        else if (change == AudioManager.AUDIOFOCUS_GAIN && !playing() && MainActivity.instance != null) start(MainActivity.instance);
    }

    private static void start(MainActivity a) {
        if (file(a, SONGS[song]) == null) at = song = 0;
        File f = file(a, SONGS[song]);
        if (f == null) return;
        player = new MenuMusic.Player(a, f, at);
        player.next = SetupMusic::next;
        player.start();
    }

    private static void halt(boolean fade) {
        MenuMusic.Player p = player;
        player = null;
        if (p == null) return;
        at = p.at;
        if (!fade) {
            p.halt();
            return;
        }
        p.fadeOut(FADE_MS);
        new Handler(Looper.getMainLooper()).postDelayed(p::halt, FADE_MS + TAIL_MS);
    }

    static void stop(MainActivity a, boolean fade) {
        halt(fade);
        if (focus != null) a.getSystemService(AudioManager.class).abandonAudioFocusRequest(focus);
        focus = null;
    }

    static void tap(MainActivity a) {
        boolean on = !playing();
        a.prefs.edit().putBoolean(KEY, on).apply();
        if (on) play(a, true);
        else stop(a, false);
    }
}
