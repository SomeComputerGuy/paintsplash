package io.github.somecomputerguy.paintsplash;

import android.media.AudioAttributes;
import android.media.SoundPool;

import java.io.File;
import java.io.FileOutputStream;
import java.io.IOException;
import java.io.RandomAccessFile;
import java.nio.ByteBuffer;
import java.nio.ByteOrder;
import java.nio.channels.FileChannel;
import java.nio.charset.StandardCharsets;

final class MenuSounds {
    private MenuSounds() {}

    static final int CURSOR = 0, DECIDE = 1, CANCEL = 2, TAB = 3, OPEN = 4, CLOSE = 5, BUTTON_TOUCH = 6, BUTTON_RELEASE = 7;
    static final String[] NAMES = {"SE_SYS_Cursor", "SE_SYS_Decision_Small", "SE_SYS_Cancel", "SE_SYS_Menu_Scroll",
            "SE_SYS_Window_Open", "SE_SYS_Window_Close", "SE_SYS_Button_Touch", "SE_SYS_Button_Release"};
    private static final int VERSION = 2, MAX_SECONDS = 10;

    private static SoundPool pool;
    private static final int[] ids = new int[NAMES.length];
    private static final float[] volumes = new float[NAMES.length];
    private static final File[] wavs = new File[NAMES.length];
    private static boolean started;
    private static int builtDb = -1;
    private static volatile int generation;

    static synchronized void prepare(MainActivity a) {
        int db = MenuRules.boost(a.prefs.getInt("audio_boost_db", 0));
        if (started && builtDb != db) release();
        if (started) return;
        started = true;
        builtDb = db;
        File dir = new File(a.getFilesDir(), "menu_sounds/v" + VERSION);
        String archive = a.gameDir() + "/content/sound/gojika_sound.bfsar";
        int gen = generation;
        new Thread(() -> {
            SoundPool p = null;
            try {
                synchronized (PARSE) {
                    if (gen != generation) return;
                    String key = GameIcons.sourceKey(archive);
                    if (!key.equals(GameIcons.marker(dir))) {
                        Backup.deleteOtherVersions(dir);
                        Backup.deleteTree(dir);
                        parse(archive, dir);
                        GameIcons.mark(dir, key);
                    }
                }
                String[] vol = new String(java.nio.file.Files.readAllBytes(new File(dir, "volumes").toPath())).trim().split(" ");
                p = new SoundPool.Builder().setMaxStreams(4).setAudioAttributes(new AudioAttributes.Builder()
                        .setUsage(AudioAttributes.USAGE_GAME).setContentType(AudioAttributes.CONTENT_TYPE_SONIFICATION).build()).build();
                int[] newIds = new int[NAMES.length];
                float[] newVolumes = new float[NAMES.length];
                File[] newWavs = new File[NAMES.length];
                for (int i = 0; i < NAMES.length; i++) {
                    if (gen != generation) throw new IOException("released while loading");
                    File wav = new File(dir, NAMES[i] + ".wav");
                    float g = gain(Integer.parseInt(vol[i]), db);
                    if (g > 1) {
                        File louder = new File(a.getCacheDir(), "menu_sounds_" + NAMES[i] + ".wav");
                        byte[] b = java.nio.file.Files.readAllBytes(wav.toPath());
                        boost(b, g);
                        synchronized (PARSE) { java.nio.file.Files.write(louder.toPath(), b); }
                        wav = louder;
                        g = 1;
                    }
                    newIds[i] = p.load(wav.getAbsolutePath(), 1);
                    newVolumes[i] = g;
                    newWavs[i] = wav;
                }
                synchronized (MenuSounds.class) {
                    if (gen != generation) throw new IOException("released while loading");
                    System.arraycopy(newIds, 0, ids, 0, NAMES.length);
                    System.arraycopy(newVolumes, 0, volumes, 0, NAMES.length);
                    System.arraycopy(newWavs, 0, wavs, 0, NAMES.length);
                    pool = p;
                }
            } catch (Throwable e) {
                if (p != null) p.release();
                synchronized (MenuSounds.class) {
                    if (gen == generation) started = false;
                }
            }
        }, "menu-sounds").start();
    }

    static synchronized void release() {
        if (pool != null) pool.release();
        pool = null;
        started = false;
        generation++;
        forget();
    }

    static float gain(int volume, int db) { return volume / 127f * (float) Math.pow(10, db / 20.0); }

    static void boost(byte[] wav, float gain) {
        ByteBuffer b = ByteBuffer.wrap(wav).order(ByteOrder.LITTLE_ENDIAN);
        for (int i = 44; i + 1 < wav.length; i += 2) b.putShort(i, (short) Math.max(-32768, Math.min(32767, Math.round(b.getShort(i) * gain))));
    }

    static void play(MainActivity a, int sound) {
        if (MainActivity.muted) return;
        float v = MenuRules.volumeGain(a.prefs.getInt("effects_volume", 100));
        PLAY.execute(() -> {
            File[] from;
            float gain;
            synchronized (MenuSounds.class) {
                if (pool == null) return;
                from = wavs.clone();
                gain = volumes[sound] * v;
            }
            if (MenuMix.isOn()) {
                if (mixed == null) mixed = decode(from);
                if (mixed[sound] != null) {
                    MenuMix.sound(mixed[sound], gain);
                    return;
                }
            }
            synchronized (MenuSounds.class) {
                if (pool != null) pool.play(ids[sound], gain, gain, 1, 0, 1);
            }
        });
    }

    private static short[][] mixed;  // for MenuMix, in stereo; only the thread of PLAY uses it

    static void forget() { PLAY.execute(() -> mixed = null); }

    private static short[][] decode(File[] from) {
        short[][] all = new short[from.length][];
        for (int s = 0; s < from.length; s++) {
            try {
                ByteBuffer b = ByteBuffer.wrap(java.nio.file.Files.readAllBytes(from[s].toPath())).order(ByteOrder.LITTLE_ENDIAN);
                if (b.getInt(24) != MenuMix.RATE) continue;
                int channels = b.getShort(22), frames = (b.capacity() - 44) / 2 / channels;
                short[] stereo = new short[2 * frames];
                for (int i = 0; i < stereo.length; i++) stereo[i] = b.getShort(44 + 2 * (i / 2 * channels + i % 2 * (channels - 1)));
                all[s] = stereo;
            } catch (IOException | RuntimeException e) {
                android.util.Log.w("paintsplash", "menu sound not in 5.1", e);
            }
        }
        return all;
    }

    private static final java.util.concurrent.Executor PLAY = java.util.concurrent.Executors.newSingleThreadExecutor(r -> new Thread(r, "menu-sound"));

    private static final Object PARSE = new Object();
    private static ByteBuffer d;

    private static int u8(int o) { return d.get(o) & 0xFF; }
    private static int u16(int o) { return d.getShort(o) & 0xFFFF; }
    private static int s32(int o) { return d.getInt(o); }
    private static int refOffset(int o) { return d.getInt(o + 4); }

    private static int count(int base, int each) throws IOException {
        if (base < 0 || base > d.capacity() - 4) throw new IOException("bad table at " + base);
        int n = s32(base);
        if (n < 0 || n > (d.capacity() - base - 4) / each) throw new IOException("bad count at " + base);
        return n;
    }

    private static int[] table(int base) throws IOException {
        int[] t = new int[count(base, 8)];
        for (int i = 0; i < t.length; i++) t[i] = base + s32(base + 4 + 8 * i + 4);
        return t;
    }

    private static int section(int file, int i) { return file + s32(file + 24 + 12 * i) + 8; }

    static void extract(String archive, File dir) throws IOException {
        synchronized (PARSE) {
            parse(archive, dir);
        }
    }

    private static void parse(String archive, File dir) throws IOException {
        try (RandomAccessFile f = new RandomAccessFile(archive, "r")) {
            d = f.getChannel().map(FileChannel.MapMode.READ_ONLY, 0, f.length()).order(ByteOrder.BIG_ENDIAN);
        }
        try {
            int strg = section(0, 0), info = section(0, 1), fileBlock = section(0, 2);
            int strings = strg + refOffset(strg), tree = strg + refOffset(strg + 8);
            int[] items = new int[count(strings, 12)];
            for (int i = 0, n = count(tree + 4, 20); i < n; i++) {
                int node = tree + 8 + 20 * i;
                int idx = s32(node + 12);
                if ((u16(node) & 1) != 0 && idx >= 0 && idx < items.length) items[idx] = s32(node + 16);
            }
            int[] sounds = table(info + refOffset(info)), waveArchives = table(info + refOffset(info + 24)),
                    files = table(info + refOffset(info + 48));
            StringBuilder vol = new StringBuilder();
            dir.mkdirs();
            for (String name : NAMES) {
                byte[] want = name.getBytes(StandardCharsets.US_ASCII);
                int item = -1;
                for (int i = 0; i < items.length && item == -1; i++) {
                    int e = strings + 4 + 12 * i, off = strings + s32(e + 4), size = s32(e + 8);
                    if (size - 1 != want.length) continue;
                    boolean same = true;
                    for (int k = 0; k < want.length && same; k++) same = d.get(off + k) == want[k];
                    if (same) item = items[i];
                }
                if (item == -1) throw new IOException(name + " missing");
                int s = sounds[item & 0xFFFFFF];
                if (u16(s + 12) != 0x2202) throw new IOException(name + " not a wave sound");
                int index = s32(s + refOffset(s + 12));
                vol.append(u8(s + 8)).append(' ');
                int wsd = fileData(s32(s), files, fileBlock), wi = section(wsd, 0);
                int waveIds = wi + refOffset(wi), x = table(wi + refOffset(wi + 8))[index];
                int note = table(x + refOffset(x + 16))[0], wid = s32(note);
                int arc = s32(waveIds + 4 + 8 * wid) & 0xFFFFFF, wave = s32(waveIds + 8 + 8 * wid);
                int war = fileData(s32(waveArchives[arc]), files, fileBlock);
                int warInfo = section(war, 0), warFile = section(war, 1);
                writeWav(warFile + s32(warInfo + 4 + 12 * wave + 4), new File(dir, name + ".wav"));
            }
            try (FileOutputStream o = new FileOutputStream(new File(dir, "volumes"))) {
                o.write(vol.toString().getBytes());
            }
        } finally {
            d = null;
        }
    }

    private static int fileData(int id, int[] files, int fileBlock) throws IOException {
        int p = files[id] + refOffset(files[id]);
        if (refOffset(p) == -1) throw new IOException("file " + id + " missing");
        return fileBlock + refOffset(p);
    }

    private static void writeWav(int wav, File out) throws IOException {
        int info = section(wav, 0), data = section(wav, 1);
        if (u8(info) != 2) throw new IOException("not DSP ADPCM");
        int rate = s32(info + 4), n = s32(info + 12);
        int[] chs = table(info + 0x14);
        if (chs.length == 0 || rate <= 0 || n < 0 || n > (long) MAX_SECONDS * rate) throw new IOException("bad wave");
        int nc = Math.min(2, chs.length), bytes = 2 * n * nc;
        ByteBuffer w = ByteBuffer.allocate(44 + bytes).order(ByteOrder.LITTLE_ENDIAN);
        w.put("RIFF".getBytes()).putInt(36 + bytes).put("WAVEfmt ".getBytes()).putInt(16).putShort((short) 1).putShort((short) nc)
                .putInt(rate).putInt(rate * 2 * nc).putShort((short) (2 * nc)).putShort((short) 16).put("data".getBytes()).putInt(bytes);
        for (int c = 0; c < nc; c++) {
            int ch = chs[c], src = data + refOffset(ch), adpcm = ch + refOffset(ch + 8);
            short[] coef = new short[16];
            for (int i = 0; i < 16; i++) coef[i] = d.getShort(adpcm + 2 * i);
            int h1 = d.getShort(adpcm + 34), h2 = d.getShort(adpcm + 36);
            if (src < 0 || (n + 13) / 14 > (d.capacity() - src) / 8) throw new IOException("short wave");
            for (int done = 0, i = src; done < n; i += 8) {
                int ps = u8(i), scale = 1 << (ps & 15), pred = (ps >> 4) & 7, c1 = coef[pred * 2], c2 = coef[pred * 2 + 1];
                for (int k = 0; k < 14 && done < n; k++, done++) {
                    int b = u8(i + 1 + k / 2), nib = k % 2 == 0 ? b >> 4 : b & 15;
                    if (nib >= 8) nib -= 16;
                    int v = Math.max(-32768, Math.min(32767, (((nib * scale) << 11) + 1024 + c1 * h1 + c2 * h2) >> 11));
                    w.putShort(44 + 2 * (done * nc + c), (short) v);
                    h2 = h1;
                    h1 = v;
                }
            }
        }
        try (FileOutputStream o = new FileOutputStream(out)) {
            o.write(w.array());
        }
    }
}
