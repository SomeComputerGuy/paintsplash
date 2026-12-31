package io.github.somecomputerguy.paintsplash;

import android.media.AudioFocusRequest;
import android.media.AudioManager;
import android.os.Handler;
import android.os.Looper;
import android.view.InputDevice;
import android.view.KeyEvent;
import android.view.MotionEvent;

import java.io.File;
import java.util.HashSet;
import java.util.List;
import java.util.Set;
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
    private static final float AGAIN = 3;

    private static MenuMusic.Player player;
    private static AudioFocusRequest focus;
    private static long at;
    private static int song;
    private static final Set<Integer> triggers = new HashSet<>();

    static File file(MainActivity a) { return file(a, MenuMusic.TRACK); }

    private static File file(MainActivity a, String name) {
        File f = MenuMusic.track(a.gameDir(), name);
        return f != null ? f : MenuMusic.track(new File(a.baseDir(), "game-extracting").getPath(), name);
    }

    /** as setup_songs.h, step() */
    static int step(int song, boolean forward, float seconds, Predicate<String> there) {
        if (!forward && seconds >= AGAIN) return song;
        int to = song;
        do to = (to + (forward ? 1 : SONGS.length - 1)) % SONGS.length;
        while (to != song && !there.test(SONGS[to]));
        return to;
    }

    private static synchronized File next(MenuMusic.Player p) {
        MainActivity a = MainActivity.instance;
        if (a == null || p != player) return null;
        song = step(song, true, 0, name -> file(a, name) != null);
        p.at = 0;
        return file(a, SONGS[song]);
    }

    /** the player's L and R */
    static boolean key(KeyEvent e) {
        int way = playing() ? InputMapper.shoulder(MainActivity.instance.prefs, e.getDevice(), e.getKeyCode()) : 0;
        if (way != 0 && e.getAction() == KeyEvent.ACTION_DOWN && e.getRepeatCount() == 0) turn(way > 0);
        return way != 0;
    }

    /** the same on analog triggers that send no keys */
    static void motion(MotionEvent e) {
        InputDevice d = e.getDevice();
        if (!playing() || !InputMapper.isController(d) || e.getActionMasked() != MotionEvent.ACTION_MOVE) return;
        List<Integer> held = InputMapper.analogButtons(e);
        for (int code : new int[] {KeyEvent.KEYCODE_BUTTON_L2, KeyEvent.KEYCODE_BUTTON_R2}) {
            if (!held.contains(code)) triggers.remove(code);
            else if (triggers.add(code) && !d.hasKeys(code)[0]) {
                int way = InputMapper.shoulder(MainActivity.instance.prefs, d, code);
                if (way != 0) turn(way > 0);
            }
        }
    }

    private static synchronized void turn(boolean forward) {
        MainActivity a = MainActivity.instance;
        MenuMusic.Player p = player;
        song = step(song, forward, p.at / 1e6f, name -> file(a, name) != null);
        at = 0;
        player = null;
        p.cut();
        start(a, MenuMusic.CUT_MS);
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

    private static void start(MainActivity a) { start(a, FADE_MS); }

    private static synchronized void start(MainActivity a, int fadeIn) {
        if (file(a, SONGS[song]) == null) at = song = 0;
        File f = file(a, SONGS[song]);
        if (f == null) return;
        MenuMusic.Player p = player = new MenuMusic.Player(a, f, at);
        p.fadeIn = fadeIn;
        p.next = () -> next(p);
        p.start();
    }

    private static synchronized void halt(boolean fade) {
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
