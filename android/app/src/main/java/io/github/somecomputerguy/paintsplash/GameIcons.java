package io.github.somecomputerguy.paintsplash;

import android.graphics.Bitmap;
import android.os.Handler;
import android.os.Looper;

import java.io.File;
import java.io.IOException;
import java.nio.ByteBuffer;
import java.nio.ByteOrder;
import java.nio.channels.FileChannel;
import java.nio.file.StandardOpenOption;
import java.util.ArrayList;
import java.util.HashMap;
import java.util.List;
import java.util.Map;

final class GameIcons {
    private GameIcons() {}

    static final String SHEET = "SettingDlg";
    static final String[] CURSOR = {"Cur_LT", "Cur_RT", "Cur_LB", "Cur_RB"};
    static final String VALUE = "BtnOpe.1", VALUE_FOCUS = "BtnSort.00", VALUE_PRESSED = "BtnSort.01";
    static final String ORANGE = "BtnOrg.0", ORANGE_DOWN = "BtnOrg.1", QUIT = "BtnOrg.0.red", QUIT_DOWN = "BtnOrg.1.red", GAME = "BtnOrg.0.blue", GAME_DOWN = "BtnOrg.1.blue", BACK = "BtnShopBack.0", BACK_DOWN = "BtnShopBack.1";
    static final String HEADER = "InfoBar", WINDOW = "System", INFO = "Manual.01", INFO_MARK = "lg_UI_Fld_Tab_ManualQ.00", INFO_OFF = "Manual.02", MUSIC = "ThmbSnd.02", MUSIC_OFF = "ThmbSnd.07";
    static final String METER_BACK = "PaintMeterBG.000", METER_FRAME = "PaintMeterFrame.000", METER_SCALE = "PaintMeterScale", METER_SHINE = "PaintMeterSpc";
    static final String METER_RED = "PaintMeterPenk.000", METER_YELLOW = "PaintMeterPenk.001", METER_BLUE = "PaintMeterPenk.002";
    static final String[] READER = {"Pera_Albedo.0044", "Pera_Albedo.0045", "Pera_Albedo.0046"};
    static final String[] STARS = {"PaintStar.00", "PaintStar.01", "PaintStar.02", "PaintStar.03", "PaintStar.04", "PaintStar.05"};
    private static final String STAR = "Graphics/UI/Fld/StatusPaintStar";
    private static final String PEACH = "Graphics/Character/Npc/PCH.Default";
    private static final String METER = "Graphics/UI/Cmn/PaintMeter";
    private static final String[][] WANTED = {
            {"Graphics/UI/Fld/TabItem", "Item.00"}, {"Graphics/UI/Fld/TabItem", "Item.03"},
            {"Graphics/UI/Fld/TabPanel", "Panel.00"}, {"Graphics/UI/Fld/TabPanel", "Panel.03"},
            {"Graphics/UI/Fld/TabStatus", "Status.00"}, {"Graphics/UI/Fld/TabStatus", "Status.03"},
            {"Graphics/UI/Fld/Setting", SHEET},
            {"Graphics/UI/Cmn/SelectCur", CURSOR[0]}, {"Graphics/UI/Cmn/SelectCur", CURSOR[1]},
            {"Graphics/UI/Cmn/SelectCur", CURSOR[2]}, {"Graphics/UI/Cmn/SelectCur", CURSOR[3]},
            {"Graphics/UI/Fld/BtnOpeType", VALUE},
            {"Graphics/UI/Fld/BtnSort", VALUE_FOCUS}, {"Graphics/UI/Fld/BtnSort", VALUE_PRESSED},
            {"Graphics/UI/Fld/BtnOrg", ORANGE}, {"Graphics/UI/Fld/BtnOrg", ORANGE_DOWN},
            {"Graphics/UI/Town/BtnShopBack", BACK}, {"Graphics/UI/Town/BtnShopBack", BACK_DOWN},
            {"Graphics/UI/Cmn/InfoBar", HEADER}, {"Graphics/UI/Cmn/WdwSystem", WINDOW},
            {"Graphics/UI/Fld/TabManual", INFO}, {"Graphics/UI/Fld/TabManual", INFO_MARK}, {"Graphics/UI/Fld/TabManual", INFO_OFF},
            {"Graphics/UI/Town/ThmbSnd", MUSIC}, {"Graphics/UI/Town/ThmbSnd", MUSIC_OFF},
            {METER, METER_BACK}, {METER, METER_FRAME}, {METER, METER_SCALE}, {METER, METER_SHINE},
            {METER, METER_RED}, {METER, METER_YELLOW}, {METER, METER_BLUE},
            {PEACH, READER[0]}, {PEACH, READER[1]}, {PEACH, READER[2]},
            {STAR, STARS[0]}, {STAR, STARS[1]}, {STAR, STARS[2]}, {STAR, STARS[3]}, {STAR, STARS[4]}, {STAR, STARS[5]}};
    private static final int VERSION = 4;

    private static final Map<String, Bitmap> loaded = new HashMap<>();
    private static final List<Runnable> waiting = new ArrayList<>();
    private static boolean started;

    static File dir(File filesDir) { return new File(filesDir, "game_icons/v" + VERSION); }

    static String[] files(String gameDir) {
        String[] paths = new String[WANTED.length];
        for (int i = 0; i < WANTED.length; i++) paths[i] = gameDir + "content/" + WANTED[i][0] + ".bfres.lz";
        return paths;
    }

    static synchronized void forget() {
        loaded.clear();
        started = false;
    }

    static synchronized void prepare(MainActivity a, Runnable whenDone) {
        if (!loaded.isEmpty()) {
            whenDone.run();
            return;
        }
        waiting.add(whenDone);
        start(a, false);
    }

    static synchronized void preload(MainActivity a) {
        if (loaded.isEmpty()) start(a, true);
    }

    private static void start(MainActivity a, boolean cachedOnly) {
        if (started) return;
        started = true;
        File dir = dir(a.getFilesDir());
        String gameDir = SetupArt.source(a.gameDir());
        new Thread(() -> {
            Backup.deleteOtherVersions(dir);
            String[] files = new String[WANTED.length], textures = new String[WANTED.length];
            for (int i = 0; i < WANTED.length; i++) {
                files[i] = WANTED[i][0];
                textures[i] = WANTED[i][1];
            }
            String key = sourceKey(files(gameDir + "/"));
            if (!key.equals(marker(dir))) {
                synchronized (GameIcons.class) {
                    if (cachedOnly && waiting.isEmpty()) {
                        started = false;
                        return;
                    }
                }
                Backup.deleteTree(dir);
                if (dir.mkdirs() && Native.extractUiTextures(gameDir, dir.getAbsolutePath(), files, textures) == WANTED.length) mark(dir, key);
            }
            Map<String, Bitmap> got = new HashMap<>();
            for (String[] w : WANTED) {
                Bitmap b = loadRgba(new File(dir, w[1] + ".rgba"));
                if (b != null) got.put(w[1], b);
            }
            tint(got, ORANGE, QUIT, GameIcons::darkRed);
            tint(got, ORANGE_DOWN, QUIT_DOWN, GameIcons::darkRed);
            tint(got, ORANGE, GAME, GameIcons::blue);
            tint(got, ORANGE_DOWN, GAME_DOWN, GameIcons::blue);
            finish(got);
        }, "game-icons").start();
    }

    private static void finish(Map<String, Bitmap> got) {
        List<Runnable> run;
        synchronized (GameIcons.class) {
            loaded.putAll(got);
            started = !loaded.isEmpty();
            run = new ArrayList<>(waiting);
            waiting.clear();
        }
        Handler h = new Handler(Looper.getMainLooper());
        for (Runnable r : run) h.post(r);
    }

    private static void tint(Map<String, Bitmap> got, String from, String to, java.util.function.IntUnaryOperator colour) {
        Bitmap b = got.get(from);
        if (b == null) return;
        int w = b.getWidth();
        int[] row = new int[w];
        Bitmap out = Bitmap.createBitmap(w, b.getHeight(), Bitmap.Config.ARGB_8888);
        for (int y = 0; y < b.getHeight(); y++) {
            b.getPixels(row, 0, w, 0, y, w, 1);
            for (int x = 0; x < w; x++) row[x] = colour.applyAsInt(row[x]);
            out.setPixels(row, 0, w, 0, y, w, 1);
        }
        got.put(to, out);
    }

    static int darkRed(int argb) {
        float l = 0.3f * (argb >> 16 & 0xFF) + 0.59f * (argb >> 8 & 0xFF) + 0.11f * (argb & 0xFF);
        return argb & 0xFF000000 | Math.min(255, Math.round(l * 1.05f)) << 16 | Math.round(l * 0.12f) << 8 | Math.round(l * 0.1f);
    }

    static int blue(int argb) {
        float l = 0.3f * (argb >> 16 & 0xFF) + 0.59f * (argb >> 8 & 0xFF) + 0.11f * (argb & 0xFF);
        return argb & 0xFF000000 | Math.min(255, Math.round(l * 0.13f)) << 16 | Math.min(255, Math.round(l * 0.41f)) << 8 | Math.min(255, Math.round(l * 0.92f));
    }

    static String sourceKey(String... paths) {
        StringBuilder k = new StringBuilder();
        for (String p : paths) {
            File f = new File(p);
            k.append(p).append(' ').append(f.length()).append(' ').append(f.lastModified()).append('\n');
        }
        return k.toString();
    }

    static String marker(File dir) {
        try {
            return new String(java.nio.file.Files.readAllBytes(new File(dir, "done").toPath()), java.nio.charset.StandardCharsets.UTF_8);
        } catch (IOException e) {
            return "";
        }
    }

    static void mark(File dir, String key) {
        try {
            java.nio.file.Files.write(new File(dir, "done").toPath(), key.getBytes(java.nio.charset.StandardCharsets.UTF_8));
        } catch (IOException ignored) {
        }
    }

    static synchronized Bitmap get(String texture) { return loaded.get(texture); }

    static Bitmap loadRgba(File f) {
        try (FileChannel in = FileChannel.open(f.toPath(), StandardOpenOption.READ)) {
            ByteBuffer file = in.map(FileChannel.MapMode.READ_ONLY, 0, in.size()).order(ByteOrder.LITTLE_ENDIAN);
            if (file.remaining() < 8) return null;
            int w = file.getInt(), ht = file.getInt();
            if (w <= 0 || ht <= 0 || w > 4096 || ht > 4096 || file.remaining() < w * ht * 4) return null;
            java.nio.IntBuffer px = file.slice().order(ByteOrder.LITTLE_ENDIAN).asIntBuffer();
            Bitmap b = Bitmap.createBitmap(w, ht, Bitmap.Config.ARGB_8888);
            int[] row = new int[w];
            for (int y = 0; y < ht; y++) {
                px.get(row);
                for (int x = 0; x < w; x++) row[x] = row[x] & 0xFF00FF00 | (row[x] & 0xFF) << 16 | row[x] >> 16 & 0xFF;
                b.setPixels(row, 0, w, 0, y, w, 1);
            }
            return b;
        } catch (IOException e) {
            return null;
        }
    }
}
