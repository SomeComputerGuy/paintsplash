package io.github.somecomputerguy.paintsplash;

import android.os.Handler;
import android.os.Looper;

/** A short sound from each speaker in turn (speaker_test.h), with its name. */
final class SpeakerTest {
    private SpeakerTest() {}

    private static final int OVER = -1, EVERY = 50;
    private static final int[] NAMES = {0, R.string.speaker_front_left, R.string.speaker_centre, R.string.speaker_front_right, R.string.speaker_back_right,
            R.string.speaker_back_left, R.string.speaker_bass, R.string.speaker_left, R.string.speaker_right};

    static void start(MainActivity a) {
        MenuMusic.play(a, false);
        Native.speakerTest(true);
        boolean[] over = {false};
        Runnable stop = () -> {
            if (over[0]) return;
            over[0] = true;
            Native.speakerTest(false);
            a.menuMusic();
        };
        GameDialog d = new GameDialog(a).title(R.string.opt_speaker_test).message(" ").button(R.string.work_stop, stop).destructive();
        d.setOnCancelListener(x -> stop.run());
        d.show();
        Handler h = new Handler(Looper.getMainLooper());
        h.post(new Runnable() {
            private int shown;

            @Override
            public void run() {
                if (over[0]) return;
                int now = Native.speakerPlaying();
                if (now == OVER || !a.inFront() || a.isFinishing()) {
                    stop.run();
                    d.dismiss();
                    return;
                }
                if (now != shown) d.setMessage(a.getString(NAMES[shown = now]));
                h.postDelayed(this, EVERY);
            }
        });
    }
}
