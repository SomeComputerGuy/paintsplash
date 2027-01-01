package io.github.somecomputerguy.paintsplash;

import android.app.Activity;
import android.content.Intent;
import android.content.SharedPreferences;
import android.graphics.RectF;
import android.os.Bundle;
import android.system.ErrnoException;
import android.system.Os;
import android.util.Log;
import android.util.TypedValue;
import android.view.Display;
import android.view.Gravity;
import android.view.InputDevice;
import android.view.KeyEvent;
import android.view.MotionEvent;
import android.view.SurfaceHolder;
import android.view.SurfaceView;
import android.view.View;
import android.view.WindowInsets;
import android.view.WindowInsetsController;
import android.view.WindowManager;
import android.widget.Button;
import android.widget.FrameLayout;
import android.widget.LinearLayout;
import android.widget.ScrollView;
import android.widget.TextView;

import java.io.BufferedReader;
import java.io.File;
import java.io.FileReader;
import java.io.FileOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.io.OutputStream;
import java.util.ArrayList;
import java.util.List;

public final class MainActivity extends Activity implements SurfaceHolder.Callback, ControlsView.Listener {
    private static final String TAG = "paintsplash";
    static volatile MainActivity instance;
    private static boolean libraryLoaded;
    static boolean started;

    // screen layouts
    // "TV, GamePad on demand": the GamePad picture is shown instead of the TV picture (screen button)

    static final long LOW_MEMORY_MB = 4608;
    static final long VERY_LOW_MEMORY_MB = 3584;

    // Android low on memory (it no longer tells running apps through onTrimMemory): the renderer frees the
    // pipelines unused lately (made again when needed); checked every 2 s, at most every 30 s
    private long memoryCheckedAt, memoryTrimmedAt;

    private void checkMemory() {
        long now = android.os.SystemClock.uptimeMillis();
        if (!started || now - memoryCheckedAt < 2000) return;
        memoryCheckedAt = now;
        android.app.ActivityManager am = (android.app.ActivityManager) getSystemService(ACTIVITY_SERVICE);
        if (am == null) return;
        android.app.ActivityManager.MemoryInfo mi = new android.app.ActivityManager.MemoryInfo();
        am.getMemoryInfo(mi);
        // save states check it before they start (savestate.cpp set_memory_headroom)
        Native.setOption("memory_headroom", (int) Math.max(0, (mi.availMem - mi.threshold) >> 20));
        // the line itself: dynamic resolution reads the free memory more often than this check (vk_dynres.cpp)
        Native.setOption("memory_threshold", (int) (mi.threshold >> 20));
        boolean low = mi.lowMemory || mi.availMem < mi.threshold + (128L << 20);
        LevelHud.memoryToSpare = !low && mi.totalMem >> 20 >= LOW_MEMORY_MB && (LevelHud.memoryToSpare || mi.availMem > mi.threshold + (512L << 20));
        if (drcDisplay != null) drcDisplay.memory(low);
        if (low && now - memoryTrimmedAt > 30000) {
            memoryTrimmedAt = now;
            Log.i(TAG, "memory low: " + (mi.availMem >> 20) + " MB available (threshold " + (mi.threshold >> 20) + " MB)");
            Native.setOption("trim_memory", 1);
        }
    }

    private static int saveFailuresShown;

    private void showSaveFailure() {
        if (!started) return;
        int n = Native.saveFailures();
        if (n == saveFailuresShown) return;
        saveFailuresShown = n;
        android.widget.Toast.makeText(this, R.string.game_not_saved, android.widget.Toast.LENGTH_LONG).show();
    }

    private final Runnable frontPoll = new Runnable() {
        @Override
        public void run() {
            checkMemory();
            showSaveFailure();
            if (lastController == null) usePadMap(mapController());  // (the one the menu's buttons page edits)
            showPlusHint();
            frontHandler.postDelayed(this, 250);
        }
    };
    private final android.os.Handler frontHandler = new android.os.Handler(android.os.Looper.getMainLooper());

    private static final float TV_ASPECT = 16f / 9f, DRC_ASPECT = 854f / 480f;
    static final int TV_TALLER = 3;
    static final int[] TV_ASPECTS = {0, TV_TALLER, 1, 2};

    SharedPreferences prefs;
    // held here: SharedPreferences keeps its listeners only weakly
    private final SharedPreferences.OnSharedPreferenceChangeListener crashInfoUpdater = (p, key) -> CrashLogs.updateInfo(this, p);
    private SurfaceView surface;
    private ControlsView controls;
    private final InputMapper mapper = new InputMapper();
    private boolean autoHidden;
    private int surfaceW, surfaceH;  // the game view's size (screen pixels)
    private int bufW, bufH;          // what was last asked for (setFixedSize), 0 = the view's size

    @Override
    protected void attachBaseContext(android.content.Context base) {
        Folders.readSettings(base);
        super.attachBaseContext(AppDensity.wrap(base));
        dpi = getResources().getConfiguration().densityDpi;
    }

    @Override
    protected void onCreate(Bundle state) {
        super.onCreate(state);
        Backup.forgetOtherDevice(getSharedPreferences("settings", MODE_PRIVATE), android.provider.Settings.Secure.getString(getContentResolver(), android.provider.Settings.Secure.ANDROID_ID));
        boolean safe = state == null && SafeStart.asked(getIntent());
        instance = this;
        if (libraryLoaded) {
            Native.surfaceDestroyed();
            padWindow(null, 0, 0);
            sendMenuPause();
        }
        prefs = getSharedPreferences("settings", MODE_PRIVATE);
        applyOrientation(this, prefs);
        getWindow().getAttributes().layoutInDisplayCutoutMode = WindowManager.LayoutParams.LAYOUT_IN_DISPLAY_CUTOUT_MODE_SHORT_EDGES;
        getWindow().setDecorFitsSystemWindows(false);
        boolean existing = GraphicsPresets.existing(prefs, new File(gameDir()).exists());
        GraphicsPresets.firstStart(prefs, existing);
        if (Profiles.firstStart(prefs, existing)) applyOrientation(this, prefs);
        prefs.registerOnSharedPreferenceChangeListener(profileWatch);
        getSystemService(android.hardware.input.InputManager.class).registerInputDeviceListener(padWatch, null);
        boolean restartSafe = safe && libraryLoaded && canSwitchSafe();
        if (!libraryLoaded) {
            // static initializers in the library read these, so they must be set before it loads
            setenv("PAINTSPLASH_RES_SCALE", prefs.getString("res_scale", "auto"));
            setenv("PAINTSPLASH_DRC_RES_SCALE", prefs.getString("res_scale_drc", "auto"));
            setenv("PAINTSPLASH_LANGUAGE", gameLanguage());
            applyFrameGenSettings();
            setenv("PAINTSPLASH_APP_VERSION", CrashLogs.appVersion(this));
            if (!MenuRules.recordThread(prefs.getInt("record_thread", 0))) setenv("PAINTSPLASH_RECORD_THREAD", "0");
            if (prefs.getBoolean("extra_thread", MenuRules.usualExtraThread())) setenv("PAINTSPLASH_EXTRA_THREAD", "1");
            if (prefs.getBoolean("hdr", false)) setenv("PAINTSPLASH_HDR", "1");
            // 60 fps (generated): in-between frames made on the GPU (vk/reproj.cpp); goes before LSFG
            if (prefs.getBoolean("fps_generated", false)) setenv("PAINTSPLASH_FPS_GENERATED", String.valueOf(builtinMultiplier()));
            taskPerfLoaded = prefs.getBoolean("cs_task_perf", true);
            if (!taskPerfLoaded) setenv("PAINTSPLASH_CS_TASK_PERF", "0");
            if (!prefs.getBoolean("skip_fade", true)) setenv("PAINTSPLASH_SKIP_FADE", "0");
            if (prefs.getBoolean("low_latency_audio", false)) setenv("PAINTSPLASH_AUDIO_LOW_LATENCY", "1");
            setenv("PAINTSPLASH_FAST_SHADERS", SafeStart.used("fast_shaders", prefs.getBoolean("fast_shaders", false) ? 1 : 0) != 0 ? "1" : "0");
            // little RAM (4 GB devices report ~3.6-3.8 GB): no shader pipelines made ahead, a budget for them (vk_draw.cpp)
            if (GraphicsPresets.ramMb(this) < LOW_MEMORY_MB) setenv("PAINTSPLASH_LOW_MEMORY", "1");
            if (isTv(this)) setenv("PAINTSPLASH_TV", "1");
            applyEnvironment();
            CrashLogs.deleteShared(this, prefs);  // shared in an earlier run
            ModPacks.writeEnabled(baseDir(), prefs);
            if (Os.getenv("PAINTSPLASH_DUMP_SHADERS") == null) Backup.deleteTree(new File(baseDir(), "shaders"));
            // the game's release (meta.xml) before the library loads: its address constants are worked out then
            setenv("PAINTSPLASH_RELEASE", GameCheck.release(new File(gameDir())));
            System.loadLibrary("paintsplash");
            libraryLoaded = true;
        }
        tv = isTv(this) || (!BuildConfig.PUBLIC_RELEASE && "1".equals(Os.getenv("PAINTSPLASH_TV")));
        if (tv && GraphicsPresets.ramMb(this) < VERY_LOW_MEMORY_MB && "1".equals(Os.getenv("PAINTSPLASH_TV_1080"))) displayMode1080();
        // the crash log's app section, kept current while settings change
        CrashLogs.updateInfo(this, prefs);
        prefs.registerOnSharedPreferenceChangeListener(crashInfoUpdater);
        Folders.watchSettings(this);
        String remove = Backup.pendingRemoval(getNoBackupFilesDir());
        if (started) {
            showGame();
            if (gameShown) showsAgain();
            else showCacheLoading(SetupArt.kept(this));
        } else if (restartSafe) Log.i(TAG, "restart in safe mode");
        else if (remove != null) {
            if (!foldersReady()) return;
            if (remove.equals(Backup.NEW_GAME)) startAnew();
            else removeNow(remove.equals(Backup.REMOVE_SAVE));
        }
        else if (safe) startSafe();
        else checkAndStart();
        if (restartSafe) switchSafe(true);
    }

    // ------------------------------------------------------------------ game language
    // The console language the game sees (runtime: UCReadSysConfig), from the release's languages;
    // by default the device's, else English. Applies at the next start.
    static final String[] LANGUAGES = AppLanguage.LANGUAGES;
    static final String[] LANGUAGE_NAMES = {"English", "Français", "Deutsch", "Italiano", "Español", "日本語", "Русский", "Nederlands", "Português"};

    int[] gameLanguages() {
        return AppLanguage.forRelease(prefs.getString("game_release", ""));
    }

    private String release() {
        String r = Native.gameRelease(gameDir());
        return r == null ? "" : r;
    }

    String gameCopy() {
        String r = release();
        return r.equals("CS-USA") ? getString(R.string.game_copy_usa) : r.equals("CS-EUR") ? getString(R.string.game_copy_eur) : r.equals("CS-JPN") ? getString(R.string.game_copy_jpn) : "";
    }

    String gameLanguage() {
        return AppLanguage.pick(prefs.getString("language", ""), prefs.getString("game_release", ""), java.util.Locale.getDefault().getLanguage())[0];
    }

    void setGameLanguage(String l) {
        prefs.edit().putString("language", l).commit();
    }

    private boolean holdRestart, restartHeld;

    /** several options at once: one question for a restart, at the end */
    void oneRestart(Runnable changes) {
        holdRestart = true;
        restartHeld = false;
        changes.run();
        holdRestart = false;
        if (restartHeld) askRestartFor(R.string.opt_reset_page);
    }

    private void askRestartFor(int title) {
        restartHeld = true;
        if (holdRestart) return;
        new GameDialog(this).title(title).message(R.string.record_thread_restart)
                .button(R.string.gpu_driver_later, null)
                .button(R.string.res_restart_now, this::restartApp).show();
    }

    // the command recording thread applies from the next start
    void setRecordThread(boolean on) {
        prefs.edit().putInt("record_thread", on ? 0 : MenuRules.RECORD_THREAD_OFF).commit();
        askRestartFor(R.string.opt_record_thread);
    }

    void setExtraThread(boolean on) {
        prefs.edit().putBoolean("extra_thread", on).commit();
        if (on == "1".equals(Os.getenv("PAINTSPLASH_EXTRA_THREAD"))) return;
        askRestartFor(R.string.opt_extra_thread);
    }

    static final int[] HDR_WHITES = {0, 80, 100, 120, 150, 200, 250, 300, 400, 500};

    void setHdr(boolean on) {
        prefs.edit().putBoolean("hdr", on).commit();
        if (on == "1".equals(Os.getenv("PAINTSPLASH_HDR"))) return;
        askRestartFor(R.string.opt_hdr);
    }

    void setHdrWhite(int nits) {
        prefs.edit().putInt("hdr_white", nits).apply();
        SafeStart.option("hdr_white", nits);
    }

    /** whether the displays of the TV picture and of the GamePad picture can show HDR: before the renderer gets a surface, and when a display changes */
    private void tellHdrDisplay() {
        Display game = tvOutput != null && tvOutput.showing() ? tvOutput.display() : getDisplay();
        int pad = pictures == null ? Pictures.NO_DISPLAY : pictures.padOn;
        // null: the GamePad picture has no window
        Display second = ownGamePad || pad == Pictures.BELOW ? getDisplay() : pad == Pictures.SECOND ? secondDisplay() : pad == Pictures.TV ? tvDisplay() : null;
        int peak = hdrPeak(game), secondPeak = hdrPeak(second), white = builtInWhite(game, peak), secondWhite = builtInWhite(second, secondPeak);
        if (white > 0 && secondWhite > 0) white = secondWhite = Math.min(white, secondWhite);  // side by side they must look the same
        Native.setOption("hdr_white_of_display", white);
        Native.setOption("hdr_display", peak);
        Native.setOption("hdr_white_of_display", secondWhite);
        Native.setOption("hdr_second", secondPeak);
    }

    /** the brightest it can show in cd/m2; 1: not named; 0: no HDR */
    private static int hdrPeak(Display d) {
        Display.HdrCapabilities can = d == null ? null : d.getHdrCapabilities();
        int peak = 0;
        if (can != null)
            for (int type : can.getSupportedHdrTypes())
                if (type == Display.HdrCapabilities.HDR_TYPE_HDR10 || type == Display.HdrCapabilities.HDR_TYPE_HDR10_PLUS) peak = Math.max(1, Math.round(can.getDesiredMaxLuminance()));
        return peak;
    }

    /** cd/m2 of white on the device's own displays: brighter than on a TV, below the brightest they can show so that lights have room; 0: a TV or monitor, which goes by the standard */
    private int builtInWhite(Display d, int peak) { return peak <= 1 || isTv(this) || Displays.tv(d) ? 0 : Math.min(peak * 4 / 5, 340); }

    void askRestartForLanguage() {
        holdMenuPause();
        GameDialog d = new GameDialog(this).title(R.string.opt_language).message(R.string.language_restart)
                .button(R.string.gpu_driver_later, null)
                .button(R.string.res_restart_now, this::restartFresh);
        d.setOnDismissListener(x -> releaseMenuPause());
        d.show();
    }

    File baseDir() {
        File f = getExternalFilesDir(null);
        return f != null ? f : getFilesDir();
    }

    // ------------------------------------------------------------------ Android TV
    // On a TV (the TV launcher, or no touch screen) the game is played with a controller and the app is
    // set up with the remote: no on-screen controls by default, no touch or microphone questions, the
    // setup's buttons reached with the d-pad, and the game files also from the app's own folder (many
    // TVs have no file chooser for other apps).

    /** a TV, or another device without a touch screen */
    static boolean isTv(android.content.Context c) {
        android.content.pm.PackageManager pm = c.getPackageManager();
        android.app.UiModeManager ui = c.getSystemService(android.app.UiModeManager.class);
        return pm.hasSystemFeature(android.content.pm.PackageManager.FEATURE_LEANBACK)
                || (ui != null && ui.getCurrentModeType() == android.content.res.Configuration.UI_MODE_TYPE_TELEVISION)
                || !pm.hasSystemFeature(android.content.pm.PackageManager.FEATURE_TOUCHSCREEN);
    }

    boolean tv;  // isTv, at the start

    File importDir() { return new File(baseDir(), "import"); }

    boolean hasGameFiles() { return Native.checkGame(gameDir()) == null; }

    // ---- the app's dialogs (OptionsMenu, GameDialog) open on this device, the newest last
    private static final List<android.app.Dialog> openDialogs = new ArrayList<>();
    private static final java.util.Set<android.app.Dialog> focusWatched = java.util.Collections.newSetFromMap(new java.util.WeakHashMap<>());

    static void dialogShown(android.app.Dialog d) {
        openDialogs.remove(d);
        openDialogs.add(d);
        if (instance != null) instance.slowHint.hide();
        if (d.getWindow() != null && focusWatched.add(d))
            d.getWindow().getDecorView().getViewTreeObserver().addOnWindowFocusChangeListener(has -> {
                MainActivity a = instance;
                if (a != null) a.windowFocusMoved(has);
            });
        dialogsChanged();
    }

    static void dialogGone(android.app.Dialog d) {
        openDialogs.remove(d);
        dialogsChanged();
    }

    private static void dialogsChanged() {
        MainActivity a = instance;
        if (a != null && a.putDown()) a.keyHandler.post(a::tvChanged);
    }

    private boolean openedHere(android.app.Dialog d) {
        android.content.Context c = d.getContext();
        while (c != this && c instanceof android.content.ContextWrapper) c = ((android.content.ContextWrapper) c).getBaseContext();
        return c == this;
    }

    private static android.app.Dialog topDialog() {
        for (int i = openDialogs.size() - 1; i >= 0; i--)
            if (openDialogs.get(i).isShowing()) return openDialogs.get(i);
        return null;
    }

    /** the TV shows the TV picture: this one shows the GamePad picture with the touch controls over it */
    boolean screenRemote() { return ownShows() == Pictures.PAD; }

    @Override
    protected void onNewIntent(Intent i) {
        super.onNewIntent(i);
        if (SafeStart.asked(i) && canSwitchSafe()) {
            switchSafe(true);
            return;
        }
    }

    /** A file chooser (ACTION_OPEN_DOCUMENT, CREATE_DOCUMENT, OPEN_DOCUMENT_TREE); without one (many TVs) our own list */
    void startPicker(Intent i, int request) {
        boolean tree = Intent.ACTION_OPEN_DOCUMENT_TREE.equals(i.getAction());
        if (tree ? hasTreePicker() : hasPicker())
            try {
                startActivityForResult(i, request);
                return;
            } catch (android.content.ActivityNotFoundException e) {
                Log.w(TAG, "no file chooser: " + e);
            }
        String name = Intent.ACTION_CREATE_DOCUMENT.equals(i.getAction()) ? i.getStringExtra(Intent.EXTRA_TITLE) : null;
        boolean folder = tree || name != null;
        chooseFile(folder ? R.string.folder_choose : request == PICK_ARCHIVE_FILES ? R.string.setup_extract_files : R.string.backup_choose_files,
                folder ? null : endings(request), request != PICK_FOLDER, f -> onActivityResult(request, f == null ? RESULT_CANCELED : RESULT_OK,
                        f == null ? null : new Intent().setData(android.net.Uri.fromFile(name == null ? f : new File(f, name)))));
    }

    private static String[] endings(int request) {
        switch (request) {
            case PICK_ARCHIVE_FILES: return new String[] {".wua"};
            case PICK_DLL: return new String[] {".dll"};
            case PICK_PACKS: return new String[] {".zip", ".rar", ".7z"};
            case PICK_IMPORT_FILES: return new String[] {".zip", ".bin", ".png"};
            default: return new String[] {".zip"};
        }
    }

    private FilePage filePage;

    private void chooseFile(int title, String[] endings, boolean own, java.util.function.Consumer<File> done) {
        filePage = new FilePage(this, title, endings, own, done);
        filePage.ask();
    }

    static boolean opens(android.content.Context c, Intent i) {
        return i.resolveActivity(c.getPackageManager()) != null && !stub(c, i);
    }

    static boolean stub(android.content.Context c, Intent i) {
        android.content.ComponentName n = i.resolveActivity(c.getPackageManager());
        return n != null && n.getPackageName().contains("frameworkpackagestubs");
    }

    /** whether this device has a file chooser for other apps */
    private boolean hasPicker() { return opens(this, new Intent(Intent.ACTION_OPEN_DOCUMENT).addCategory(Intent.CATEGORY_OPENABLE).setType("*/*")); }

    private void extractFromImportDir() {
        File dir = importDir();
        //noinspection ResultOfMethodCallIgnored
        dir.mkdirs();
        File[] list = dir.listFiles(File::isFile);
        List<String[]> files = new ArrayList<>();
        if (list != null)
            for (File f : list) files.add(new String[] {f.getName(), android.net.Uri.fromFile(f).toString()});
        if (files.isEmpty()) {
            new GameDialog(this).title(R.string.tv_import_title)
                    .message(getString(R.string.tv_import_empty, dir.getAbsolutePath()))
                    .button(R.string.opt_ok, null).show();
            return;
        }
        extractFrom(files);
    }

    // testing hooks (launch extras) only in debuggable builds: in a shared APK other apps could pass them
    boolean debuggable() { return (getApplicationInfo().flags & android.content.pm.ApplicationInfo.FLAG_DEBUGGABLE) != 0; }

    String gameDir() {
        String extra = debuggable() ? getIntent().getStringExtra("gameDir") : null;
        if (extra != null) return extra;
        return Folders.game(baseDir()).getAbsolutePath();
    }

    private void applyEnvironment() {
        File env = new File(baseDir(), "paintsplash.env");
        if (env.exists()) {
            try (BufferedReader r = new BufferedReader(new FileReader(env))) {
                for (String line; (line = r.readLine()) != null; ) {
                    line = line.trim();
                    int eq = line.indexOf('=');
                    if (line.isEmpty() || line.startsWith("#") || eq <= 0) continue;
                    setenv(line.substring(0, eq).trim(), line.substring(eq + 1).trim());
                }
            } catch (IOException e) {
                Log.w(TAG, "cannot read " + env, e);
            }
        }
        Bundle extras = debuggable() ? getIntent().getExtras() : null;
        if (extras != null)
            for (String k : extras.keySet())
                if (k.startsWith("PAINTSPLASH_")) setenv(k, String.valueOf(extras.get(k)));
    }

    private static void setenv(String k, String v) {
        try {
            Os.setenv(k, v, true);
            Log.i(TAG, "env " + k + "=" + v);
        } catch (ErrnoException e) {
            Log.w(TAG, "setenv " + k, e);
        }
    }

    private boolean preview() {
        String p = Os.getenv("PAINTSPLASH_PREVIEW");
        if (p == null) return false;
        if (p.equals("compile") || p.equals("extract")) {
            boolean extract = p.equals("extract");
            LinearLayout box = new LinearLayout(this);
            box.setOrientation(LinearLayout.VERTICAL);
            TextView t = cardText();
            t.setText(extract ? R.string.extract_running : R.string.compile_running);
            TextView detail = cardText();
            box.addView(statusLine(t, detail));
            PaintProgressBar bar = new PaintProgressBar(this);
            bar.setMax(1000);
            workCancel = GameUi.redButton(cardButton(getString(android.R.string.cancel), v -> askStopWork(extract ? WorkService.Work.EXTRACT : WorkService.Work.COMPILE, () -> {}), false));
            setContentView(bannerScreen(box, workFooter(bar, null, workCancel)));
            final long t0 = android.os.SystemClock.elapsedRealtime();
            final android.os.Handler h = new android.os.Handler(android.os.Looper.getMainLooper());
            h.post(new Runnable() {
                @Override
                public void run() {
                    long ms = (android.os.SystemClock.elapsedRealtime() - t0) % 60000;
                    bar.setProgress((int) (ms * 1000 / 60000));
                    detail.setText(getString(R.string.work_detail, ms * 100 / 60000, ms / 60000, ms / 1000 % 60));
                    h.postDelayed(this, 250);
                }
            });
        } else if (p.equals("stopped")) {
            showCompileStopped(getString(R.string.compile_running));
        } else if (p.equals("error")) {
            showSetup("preview", false);
            screenRoot.postDelayed(() -> showProblem(R.string.setup_extract, getString(R.string.extract_missing, "✗")), 500);
        } else {
            showSetup("preview", false);
        }
        return true;
    }


    final FolderPage folderPage = new FolderPage(this);
    Runnable folderMenu = () -> {};

    private boolean foldersReady() {
        Folders.start(this);
        Backup.exportCopy(getCacheDir()).delete();
        boolean whole = true;
        try { Backup.undoImport(baseDir(), prefs); } catch (IOException | RuntimeException undoFailure) { whole = false; Log.e("paintsplash", "the unfinished import stays", undoFailure); }
        Backup.recoverAtStart(baseDir(), getFilesDir(), getNoBackupFilesDir(), new File(gameDir()), unpackingDir());
        Backup.deleteTree(new File(unpackingDir(), "game-extracting"));
        try { Backup.recoverSave(baseDir()); } catch (IOException recoverFailure) { whole = false; Log.e("paintsplash", "save recovery failed", recoverFailure); }
        List<Integer> missing = Folders.missing(baseDir());
        if (!missing.isEmpty()) showFoldersMissing(missing);
        else if (!whole) showImportUnfinished();
        return whole && missing.isEmpty();
    }

    private void showImportUnfinished() {
        LinearLayout box = new LinearLayout(this);
        box.setOrientation(LinearLayout.VERTICAL);
        TextView t = cardText();
        t.setText(getString(R.string.backup_failed, getString(R.string.files_not_written)));
        box.addView(t);
        box.addView(cardButton(getText(R.string.opt_quit), v -> quitApp(), false));
        box.addView(cardButton(getText(R.string.folder_try_again), v -> folderPage.tryAgain()));
        setContentView(bannerScreen(box));
    }

    void showFoldersMissing(List<Integer> missing) {
        Log.i(TAG, "folders not there: " + missing + ", allowed " + Folders.allowed());
        LinearLayout box = new LinearLayout(this);
        box.setOrientation(LinearLayout.VERTICAL);
        TextView t = cardText();
        t.setText(folderPage.missingText(missing));
        box.addView(t);
        box.addView(cardButton(getText(R.string.opt_quit), v -> quitApp(), false));
        box.addView(cardButton(getText(R.string.folder_usual), v -> folderPage.askStandard(missing), false));
        if (Folders.allowed()) box.addView(cardButton(getText(R.string.folder_try_again), v -> folderPage.tryAgain()));
        else box.addView(cardButton(getText(R.string.folder_allow), v -> folderPage.askAccess()));
        setContentView(bannerScreen(box));
    }

    private File unpackingDir() {
        File game = new File(gameDir());
        return Folders.custom(Folders.GAME) && Folders.ours(this, game) ? game.getParentFile() : baseDir();
    }

    void checkAndStart() {
        if (preview()) return;
        if (WorkService.Work.running() != 0) {  // opened again while extracting or compiling
            showWorkScreen(WorkService.Work.running());
            return;
        }
        if (WorkService.Work.takeFinished(this) || WorkService.Work.waits()) return;
        if (GameCheck.setupStands()) {
            GameCheck.afterSetup(this, this::checkAndStart);
            return;
        }
        if (!foldersReady()) return;
        if (Folders.copyWaits() >= 0) {
            folderPage.copy(Folders.copyWaits());
            return;
        }
        String problem = Os.getenv("PAINTSPLASH_SELFTEST") != null ? null : Native.checkGame(gameDir());
        String release = problem == null ? release() : "";
        if (!release.equals(prefs.getString("game_release", ""))) {
            prefs.edit().putString("game_release", release).commit();
            if (!ControllerSetup.active) {
                recreate();
                return;
            }
            recreateWaits = true;
        }
        if (problem != null) {
            showSetup(problem, false);
            return;
        }
        if (prefs.getBoolean("import_again", false)) {
            prefs.edit().remove("import_again").commit();
            importAgain();
            return;
        }
        boolean prepares = Native.needsCompile(gameDir(), codeDir().getAbsolutePath());
        String[] before = codeDir().list((d, n) -> n.startsWith("set_"));
        if (!prepared && (!prepares || before != null && before.length > 0)) {
            if (!ControllerSetup.active && offerAfterCrash()) return;
            if (updater.atStart(getIntent().getBooleanExtra(RestartActivity.EXTRA_RESTARTED, false))) return;
        }
        if (prepares) {
            runCompile();
            return;
        }
        if (ControllerSetup.active) {
            startWaits = true;
            return;
        }
        setupMusic(null);
        if (prepared) {
            if (atFront) {
                prepared = false;
                prefs.edit().commit();
                restartApp(false, null, safeStart);
            }
            return;
        }
        File base = baseDir();
        java.util.concurrent.Future<SetupArt.Look> art = SetupArt.kept(this);
        String failedDriver = applyGpuDriver();
        File play = baseDir();
        setenv("PAINTSPLASH_STATE_DIR", Folders.states(play).getAbsolutePath());
        boolean goOn = leaveState() && hasStates(play);
        long progress = goOn ? progressTime(Folders.save(play)) : 0;
        String saveKey = goOn ? Native.saveKey(Folders.save(play).getAbsolutePath()) : "0";
        if (goOn) Native.setStartHold(true);
        else if (!safeStart && prefs.contains("start_fresh")) prefs.edit().remove("start_fresh").apply();
        if (!frameGenOn()) {
            try {
                Os.unsetenv("PAINTSPLASH_LSFG_DLL");
            } catch (ErrnoException ignored) {
            }
        }
        packsAsked = ModPacks.loading(base, prefs);
        if (!safeStart) packsLoaded = packsAsked;
        if (!resumed) Native.setPaused(true);
        Native.start(gameDir(), Folders.save(play).getAbsolutePath(),
                new File(getNoBackupFilesDir(), "shadercache").getAbsolutePath(), base.getAbsolutePath());
        started = true;
        checkMemory();
        markFront();
        GameIcons.preload(this);
        GameFont.preload(this);
        MenuArt.prepare(this, () -> {});
        MenuLineup.build(this);
        if (!safeStart) DrcExtend.build(this);
        menuBackground();
        MenuSounds.prepare(this);
        applyOptions();
        showGame();
        showCacheLoading(art);
        if (onStart != null) onStart.accept(this);
        onStart = null;
        if (goOn) continueWhereLeft(progress, saveKey);
        updateDrcDisplay();
        if (failedDriver != null)
            new GameDialog(this).title(R.string.opt_gpu_driver).message(getString(R.string.gpu_driver_failed, failedDriver))
                    .button(R.string.opt_ok, null).show();
    }

    private boolean offerAfterCrash() {
        // the last run ended unexpectedly: offer its log before the game starts (a game that closes
        // again right after loading leaves no time to share it later)
        if (!crashOffered) {
            crashOffered = true;
            boolean inFront = CrashLogs.recordExit(this, prefs, FrontMark.take(this)) || crashStands;
            crashStands = CrashLogs.offerNew(this, prefs, inFront, this::checkAndStart, safeStart ? null : this::startSafe, this::startWithPictureReset);
            if (crashStands) return true;
        }
        crashStands = false;
        // the GPU driver lost the device last time (it hung): offer another driver before the game starts
        if (!gpuLostOffered) {
            gpuLostOffered = true;
            if (offerGpuDriverAfterLoss(this::checkAndStart)) return true;
        }
        gpuLost = null;
        return false;
    }

    final Updater updater = new Updater(this);

    boolean gameStarted() { return started; }

    void showPage(java.util.function.Consumer<java.util.function.Consumer<View>> page) {
        setupMusic(null);
        page.accept(this::setContentView);
        SetupArt.awaited(getWindow().getDecorView());
    }

    void showLooking(java.util.function.Consumer<View> show) {
        pageBefore = screenRoot instanceof SetupPage p ? p : null;
        LoadingPage page = loadingPage(SetupArt.look());
        page.begin();
        screenRoot = page.view;
        show.accept(page.view);
    }

    void showQuestion(String text, int left, Runnable no, int right, Runnable yes, Runnable notes, Runnable skip, java.util.function.Consumer<View> show) {
        SetupArt.Look look = SetupArt.look();
        TextView go;
        if (look != null) {
            GameUi.OutlinedText back = GameUi.barButton(this, getString(left), v -> no.run()), main = GameUi.barButton(this, getString(right), v -> yes.run());
            GameUi.gamePill(back, GameIcons.BACK, GameIcons.BACK_DOWN, 0xFF1E1E1E);
            workCancel = back;
            go = main;
            show.accept(setupPage(notes == null ? SetupPage.message(this, look, text, back, main)
                    : SetupPage.message(this, look, text, GameUi.barButton(this, getString(R.string.update_notes), v -> notes.run()),
                            GameUi.barButton(this, getString(R.string.update_skip), v -> skip.run()), back, main)));
        } else {
            LinearLayout box = new LinearLayout(this);
            box.setOrientation(LinearLayout.VERTICAL);
            TextView t = cardText();
            t.setText(text);
            box.addView(t);
            if (notes != null) {
                box.addView(cardButton(getText(R.string.update_notes), v -> notes.run(), false));
                box.addView(cardButton(getText(R.string.update_skip), v -> skip.run(), false));
            }
            box.addView(workCancel = cardButton(getText(left), v -> no.run(), false));
            box.addView(go = cardButton(getText(right), v -> yes.run()));
            show.accept(bannerScreen(box));
        }
        questionMain = go;
        if (tv || controllerConnected()) focusWhenLaidOut(go);
        go.post(this::offerWorkSetup);
    }

    private boolean startWaits, recreateWaits;
    private static boolean prepared;

    static void setupEnded() {
        MainActivity a = instance;
        if (a == null || started || a.isFinishing() || a.isDestroyed()) return;
        if (a.recreateWaits) a.recreate();
        else if (a.startWaits || WorkService.Work.waits()) a.checkAndStart();
    }

    private static java.util.function.Consumer<MainActivity> onStart;

    void onceStarted(java.util.function.Consumer<MainActivity> job) {
        if (started) job.accept(this);
        else onStart = job;
    }

    private boolean crashOffered;  // once: the offer before the game starts
    // a question not answered yet: asked again when folding the device or another display builds this activity anew
    private static boolean crashStands;
    private static String[] gpuLost;  // the driver that ran, its package's folder

    static boolean safeStart;

    private boolean leaveState() { return SafeStart.used("leave_state", prefs.getBoolean("leave_state", false)); }

    private void startSafe() {
        safeStart = true;
        SafeStart.ENV.forEach(MainActivity::setenv);
        SafeStart.option("res_scale", 0);
        SafeStart.option("res_scale_drc", 0);
        CrashLogs.updateInfo(this, prefs);
        ModPacks.writeNone(baseDir());
        checkAndStart();
    }

    private void startWithPictureReset() {
        Profiles.resetPicture(prefs, Profiles.thisDevice());
        setenv("PAINTSPLASH_FPS_GENERATED", String.valueOf(builtinMultiplier()));
        for (String k : new String[] {"res_scale", "res_scale_drc"}) Native.setOption(k, scalePercent(prefs.getString(k, "auto")));
        checkAndStart();
    }

    private void markFront() {
        boolean front = started && atFront && topResumed && !sessionOver;
        if (front || !started || sessionOver || Native.getOption("frozen") == 0) FrontMark.put(this, prefs, front);
    }

    private boolean switching;

    private static boolean canSwitchSafe() { return !(started && safeStart) && WorkService.Work.running() != WorkService.Work.EXTRACT; }

    void askSwitchSafe() {
        boolean safe = !safeStart;
        new GameDialog(this).title(safe ? R.string.crash_safe_mode : R.string.opt_normal_restart)
                .message(getString(safe ? R.string.opt_safe_restart_hint : R.string.opt_normal_restart_hint) + "\n\n" + getString(R.string.safe_restart_text))
                .button(R.string.opt_cancel, null)
                .button(R.string.res_restart_now, () -> switchSafe(safe)).show();
    }

    void askRestart() {
        if (!started) {
            restartApp();
            return;
        }
        new GameDialog(this).title(R.string.opt_restart)
                .message(getString(R.string.opt_restart_hint) + (leaveState() ? "" : "\n\n" + getString(R.string.restart_text)))
                .button(R.string.opt_cancel, null)
                .button(R.string.res_restart_now, () -> {
                    if (switching) return;
                    switching = true;
                    boolean keeps = !sessionOver && leaveState();
                    if (keeps) Native.saveStateOnLeave();
                    whenWritten(R.string.opt_restart, () -> whenInFront(() -> {
                        if (keeps && Native.leaveStateOutcome() != STATE_SAVED) askRestartUnsaved();
                        else restartApp();
                    }));
                }).show();
    }

    private void askRestartUnsaved() {
        int why = Native.leaveStateOutcome();
        String text = why == STATE_NOT_WRITTEN ? getString(R.string.place_not_saved) : stateResult(LAST_SLOT, why == 0 ? STATE_NOT_SAVED : why);
        new GameDialog(this).title(R.string.opt_restart).message(text + "\n\n" + getString(R.string.restart_text))
                .cancelable(false)
                .button(R.string.opt_cancel, () -> {
                    switching = false;
                    Native.setPaused(false);
                })
                .button(R.string.res_restart_now, this::restartApp).show();
        if (savingBox != null) savingBox.dismiss();
    }

    private void switchSafe(boolean safe) {
        if (switching) return;
        switching = true;
        Native.setPaused(true);
        whenWritten(safe ? R.string.crash_safe_mode : R.string.opt_normal_restart, () -> whenInFront(() -> restartApp(false, null, safe)));
    }

    private Runnable onceInFront;

    /** from the background Android does not let an app start itself again: after the Home button it waits for the return */
    private void whenInFront(Runnable then) {
        if (resumed) then.run();
        else onceInFront = then;
    }

    private boolean gpuLostOffered;

    // `gpu_lost` (vk_device.cpp, vk_note_device_lost): the GPU driver hung or crashed in the last run.
    // Old Qualcomm drivers (v502 on Snapdragon 855/865) do that with this game; a Turnip driver
    // runs it (issue #25). On Adreno GPUs: a driver file can be chosen right away, or the game
    // starts as it is. `then` continues the start (also after the picker, unless the new driver
    // restarts the app).
    private boolean offerGpuDriverAfterLoss(Runnable then) {
        if (gpuLost == null) gpuLost = gpuLossNote();
        if (gpuLost == null) return false;
        String driver = gpuLost[0], packageDir = gpuLost[1];
        if (driver.isEmpty()) driver = getString(R.string.gpu_lost_unknown_driver);
        GameDialog d = new GameDialog(this).title(R.string.gpu_lost_title).cancelable(false);
        if (packageDir.isEmpty()) {  // the system driver hung
            d.message(getString(R.string.gpu_lost_system, driver))
                    .button(R.string.gpu_lost_start, then)
                    .button(R.string.gpu_lost_choose, () -> pickDriverThen(then));
        } else {  // an installed driver hung: going back to the system driver comes first
            d.message(getString(R.string.gpu_lost_custom, driver))
                    .button(R.string.gpu_lost_start, then)
                    .button(R.string.gpu_lost_choose_other, () -> pickDriverThen(then))
                    .button(R.string.gpu_lost_system_driver, () -> {
                        prefs.edit().putString("gpu_driver", "").commit();
                        then.run();
                    });
        }
        d.show();
        return true;
    }

    private String[] gpuLossNote() {
        File note = new File(baseDir(), "gpu_lost");
        if (!note.exists()) return null;
        // the note: GPU, the driver that ran (as Vulkan names it), the installed driver package's
        // folder if one was loaded (empty: the system driver)
        String driver = "", packageDir = "";
        try (BufferedReader r = new BufferedReader(new FileReader(note))) {
            r.readLine();  // GPU
            String d = r.readLine();
            if (d != null) driver = d.trim();
            String p = r.readLine();
            if (p != null) packageDir = p.trim();
        } catch (IOException ignored) {
        }
        //noinspection ResultOfMethodCallIgnored
        note.delete();
        return GpuDrivers.supported() ? new String[] {driver, packageDir} : null;
    }

    // the driver picker, and `then` once it is done without a restart (cancelled, failed, "Later")
    private Runnable afterDriverPick;
    private void pickDriverThen(Runnable then) {
        afterDriverPick = then;
        pickDriver();
    }
    private void driverPickDone() {
        Runnable r = afterDriverPick;
        afterDriverPick = null;
        if (r != null) r.run();
    }

    // ------------------------------------------------------------------ GPU driver (Adreno)
    // A driver package the user installed (GpuDrivers), used instead of the system driver from the
    // next start on. Returns the name of a driver that failed at its last start (then the system
    // driver runs and the choice is reset), else null.
    private static final int PICK_DRIVER = 5;

    private String applyGpuDriver() {
        if (!GpuDrivers.supported()) return null;
        String pref = prefs.getString("gpu_driver", "");
        GpuDrivers.Driver d = GpuDrivers.find(this, pref);
        if (d != null ? d.id.startsWith(GpuDrivers.BUNDLED_PREFIX)
                : pref.startsWith(GpuDrivers.BUNDLED_PREFIX) || !prefs.contains("gpu_driver")) {
            String seeded = GpuDrivers.seedBundled(this);
            if (seeded != null) {
                d = GpuDrivers.find(this, seeded);
                File[] stale = GpuDrivers.root(this).listFiles(f -> f.isDirectory()
                        && f.getName().startsWith(GpuDrivers.BUNDLED_PREFIX) && !f.getName().equals(seeded));
                if (stale != null) for (File f : stale) Backup.deleteTree(f);
            }
        }
        if (d == null) return null;
        File probe = new File(d.dir, ".probe");
        if (probe.exists()) {  // crashed, hung or couldn't be loaded at its last start
            //noinspection ResultOfMethodCallIgnored
            probe.delete();
            if (CrashLogs.lastRunDriverFailed(this)) {
                prefs.edit().putString("gpu_driver", "").commit();
                return d.name;
            }
        }
        if (!GpuDrivers.prepareHooks(this)) return null;
        setenv("PAINTSPLASH_GPU_DRIVER_DIR", d.dir.getAbsolutePath() + "/");
        setenv("PAINTSPLASH_GPU_DRIVER_LIB", d.library);
        if (d.turnip() && Os.getenv("TU_DEBUG") == null) {
            java.util.List<String> dbg = new java.util.ArrayList<>();
            String gpu = GpuDrivers.gpuModel();
            boolean a6xx = gpu.startsWith("Adreno6"), tuned = !a6xx && !safeStart;
            if (tuned && d.id.startsWith(GpuDrivers.BUNDLED_PREFIX)) {
                if (Os.getenv("TU_AUTOTUNE_ALGO") == null) setenv("TU_AUTOTUNE_ALGO", "bandwidth");
            } else if (tuned && d.library.contains("freedreno")) dbg.add("gmem");
            if (a6xx) dbg.add("noubwc");
            if (d.id.startsWith(GpuDrivers.BUNDLED_PREFIX) && Os.getenv("FD_DEV_FEATURES") == null && GpuDrivers.needsUbwcHint(this, prefs)) setenv("FD_DEV_FEATURES", "enable_tp_ubwc_flag_hint=1");
            Log.i(TAG, "Turnip on " + (gpu.isEmpty() ? "an unknown GPU" : gpu) + ": TU_DEBUG=" + String.join(",", dbg) + " TU_AUTOTUNE_ALGO=" + Os.getenv("TU_AUTOTUNE_ALGO") + " FD_DEV_FEATURES=" + Os.getenv("FD_DEV_FEATURES"));
            if (!dbg.isEmpty()) setenv("TU_DEBUG", String.join(",", dbg));
        }
        setenv("PAINTSPLASH_GPU_HOOK_DIR", GpuDrivers.hookDir(this).getAbsolutePath() + "/");
        try {
            //noinspection ResultOfMethodCallIgnored
            probe.createNewFile();
            setenv("PAINTSPLASH_GPU_DRIVER_PROBE", probe.getAbsolutePath());
        } catch (IOException e) {
            Log.w(TAG, "cannot create " + probe, e);
        }
        return null;
    }

    String gpuDriverLabel() {
        GpuDrivers.Driver d = GpuDrivers.find(this, gpuDriverId());
        return d != null ? d.name : getString(R.string.gpu_driver_system);
    }

    String gpuDriverId() { return GpuDrivers.chosenId(this, prefs); }

    /** Uses driver `id` ("" = the system's) from a restart on, after asking. */
    void chooseGpuDriver(String id, String name) {
        if (id.equals(gpuDriverId())) return;
        new GameDialog(this).title(R.string.opt_gpu_driver).message(getString(R.string.gpu_driver_switch, name))
                .button(R.string.opt_cancel, null)
                .button(R.string.res_restart_now, () -> {
                    prefs.edit().putString("gpu_driver", id).commit();
                    restartApp();
                }).show();
    }

    void removeGpuDriver(String id, Runnable refresh) {
        if (!id.equals(gpuDriverId())) {
            GpuDrivers.remove(this, id);
            refresh.run();
            return;
        }
        new GameDialog(this).title(R.string.opt_gpu_driver).message(R.string.gpu_driver_remove_active)
                .button(R.string.opt_cancel, null)
                .button(R.string.res_restart_now, () -> {
                    prefs.edit().remove("gpu_driver").commit();
                    // the game writes this driver's pipeline cache once more while it closes: the
                    // restart deletes it once the game's process has ended
                    File cache = GpuDrivers.pipelineCache(this, id);
                    GpuDrivers.remove(this, id);  // the running process keeps its mapping
                    restartApp(false, cache, false);
                }).destructive().show();
    }

    void pickDriver() {
        Intent i = new Intent(Intent.ACTION_OPEN_DOCUMENT);
        i.addCategory(Intent.CATEGORY_OPENABLE);
        i.setType("*/*");
        startPicker(i, PICK_DRIVER);
    }

    private void installDriver(android.net.Uri uri) {
        withProgress(R.string.gpu_driver_installing, () -> GpuDrivers.install(this, uri), res -> {
            if (res.startsWith("!")) {
                new GameDialog(this).title(R.string.opt_gpu_driver).message(getString(R.string.gpu_driver_install_failed, res.substring(1)))
                        .button(R.string.opt_ok, this::driverPickDone).show();
                return;
            }
            GpuDrivers.Driver d = GpuDrivers.find(this, res);
            String name = d != null ? d.name + (d.version.isEmpty() ? "" : " (" + d.version + ")") : res;
            new GameDialog(this).title(R.string.opt_gpu_driver).message(getString(R.string.gpu_driver_installed, name))
                    .button(R.string.gpu_driver_later, this::driverPickDone)
                    .button(R.string.gpu_driver_use_now, () -> {
                        prefs.edit().putString("gpu_driver", res).commit();
                        restartApp();
                    }).show();
        });
    }

    // ------------------------------------------------------------------ setup screens
    private View screenRoot;


    private View bannerScreen(LinearLayout content) { return bannerScreen(content, null); }

    private android.graphics.Rect bannerDialogBox;

    private View bannerScreen(LinearLayout content, LinearLayout footer) {
        float d = getResources().getDisplayMetrics().density;
        android.widget.FrameLayout root = new android.widget.FrameLayout(this);
        screenRoot = root;
        root.setBackgroundColor(0xFFC9A57C);
        android.widget.ImageView banner = new android.widget.ImageView(this);
        banner.setImageResource(R.drawable.setup_background);
        banner.setScaleType(android.widget.ImageView.ScaleType.MATRIX);
        root.addView(banner, new android.widget.FrameLayout.LayoutParams(-1, -1));
        styleCardText(content);
        java.util.List<TextView> buttons = new java.util.ArrayList<>();
        for (int i = content.getChildCount() - 1; i >= 0 && isCardButton(content.getChildAt(i)); i--) buttons.add(0, (TextView) content.getChildAt(i));
        for (View b : buttons) content.removeView(b);
        boolean oneRow = footer == null && !buttons.isEmpty() && buttons.size() <= GameUi.ButtonRows.ONE_ROW;
        if (oneRow)
            for (int i = 0; i < content.getChildCount(); i++)
                if (content.getChildAt(i) instanceof TextView) ((TextView) content.getChildAt(i)).setGravity(Gravity.CENTER_HORIZONTAL);
        ScrollView sv = new ScrollView(this);
        GameUi.themeScroll(sv);
        sv.addView(content, new android.widget.FrameLayout.LayoutParams(-1, -2));
        LinearLayout card = new LinearLayout(this) {
            @Override protected int getSuggestedMinimumHeight() { return 0; }
        };
        card.setOrientation(LinearLayout.VERTICAL);
        card.setBackgroundResource(R.drawable.setup_box);
        card.addView(sv, new LinearLayout.LayoutParams(-1, -2, 1));
        if (footer != null) {
            styleCardText(footer);
            card.addView(footer, new LinearLayout.LayoutParams(-1, -2));
        }
        if (!buttons.isEmpty()) {
            LinearLayout.LayoutParams glp = new LinearLayout.LayoutParams(-1, -2);
            glp.topMargin = content.getChildCount() > 0 || footer != null ? (int) (10 * d) : 0;
            card.addView(new ButtonGrid(this, buttons, oneRow ? buttons.size() : 2, (int) (52 * d), (int) (8 * d)), glp);
        }
        android.widget.FrameLayout slot = new android.widget.FrameLayout(this) {
            @Override protected void onLayout(boolean changed, int l, int t, int r, int b) {
                super.onLayout(changed, l, t, r, b);
                View c = getChildAt(0);
                int free = Math.max(0, getHeight() - c.getMeasuredHeight());
                int top = (int) BannerFit.cardTop(getHeight(), c.getMeasuredHeight());
                if (free > 0) c.layout(c.getLeft(), top, c.getRight(), top + c.getMeasuredHeight());
            }
        };
        root.addView(slot, new android.widget.FrameLayout.LayoutParams(0, 0));
        if (oneRow) card.setMinimumWidth((int) (360 * d));
        slot.addView(card, new android.widget.FrameLayout.LayoutParams(oneRow ? -2 : -1, -2, oneRow ? Gravity.TOP | Gravity.CENTER_HORIZONTAL : Gravity.TOP));
        root.addOnLayoutChangeListener((v, l, t, r, b, ol, ot, or, ob) -> {
            int w = r - l, h = b - t;
            if (w == or - ol && h == ob - ot) return;
            float[] p = BannerFit.place(w, h, 0, 0, w, h);
            android.graphics.Matrix m = new android.graphics.Matrix();
            float art = BannerFit.IMAGE_W / banner.getDrawable().getIntrinsicWidth();
            m.setScale(p[0] * art, p[0] * art);
            m.postTranslate(p[1], p[2]);
            banner.setImageMatrix(m);
            float[] box = BannerFit.box(p, w, h, 12 * d);
            android.widget.FrameLayout.LayoutParams slp = (android.widget.FrameLayout.LayoutParams) slot.getLayoutParams();
            slp.width = (int) Math.min(box[2] - box[0], 560 * d);
            slp.height = (int) (box[3] - box[1]);
            slp.leftMargin = (int) ((box[0] + box[2] - slp.width) / 2);
            slp.topMargin = (int) box[1];
            slot.post(slot::requestLayout);
            int[] at = new int[2];
            root.getLocationOnScreen(at);
            float[] dlg = BannerFit.dialog(new float[] {slp.leftMargin, slp.topMargin, slp.leftMargin + slp.width, 0}, h, 12 * d);
            bannerDialogBox = new android.graphics.Rect(at[0] + (int) dlg[0], at[1] + (int) dlg[1], at[0] + (int) dlg[2], at[1] + (int) dlg[3]);
        });
        // a TV: the remote's d-pad starts on the first button (else its first press goes to the scrolling text)
        if (onTv() && !buttons.isEmpty()) focusWhenLaidOut(buttons.get(0));
        else if (onTv() && footer != null) focusWhenLaidOut(footer.getChildAt(footer.getChildCount() - 1));
        checkButtons("page", root);
        return root;
    }

    static void focusWhenLaidOut(View v) {
        v.addOnLayoutChangeListener(new View.OnLayoutChangeListener() {
            @Override
            public void onLayoutChange(View x, int l, int t, int r, int b, int ol, int ot, int or, int ob) {
                if (r == l || b == t) return;
                v.removeOnLayoutChangeListener(this);
                v.post(v::requestFocusFromTouch);
            }
        });
    }

    /** the work screens' footer: the progress bar, below it the progress line and a small grey Cancel beside it
     *  (issue #29: the big green button made the text scroll on 20:9 phones and hid the progress line) */
    private LinearLayout statusLine(TextView status, TextView detail) {
        float d = getResources().getDisplayMetrics().density;
        LinearLayout row = new LinearLayout(this);
        row.setOrientation(LinearLayout.HORIZONTAL);
        status.setSingleLine(true);
        status.setEllipsize(android.text.TextUtils.TruncateAt.END);
        row.addView(status, new LinearLayout.LayoutParams(0, -2, 1));
        detail.setSingleLine(true);
        LinearLayout.LayoutParams dlp = new LinearLayout.LayoutParams(-2, -2);
        dlp.leftMargin = (int) (12 * d);
        row.addView(detail, dlp);
        return row;
    }

    private LinearLayout workFooter(PaintProgressBar bar, TextView pad, TextView cancel) {
        float d = getResources().getDisplayMetrics().density;
        LinearLayout f = new LinearLayout(this);
        f.setOrientation(LinearLayout.VERTICAL);
        LinearLayout.LayoutParams blp = new LinearLayout.LayoutParams(-1, -2);
        blp.gravity = Gravity.CENTER_HORIZONTAL;
        f.addView(bar, blp);
        cancel.setTextSize(android.util.TypedValue.COMPLEX_UNIT_SP, 15);
        cancel.setMinWidth((int) (130 * d));
        if (pad != null) pad.setTextSize(android.util.TypedValue.COMPLEX_UNIT_SP, 15);
        boolean both = pad != null && workSetup != null;
        LinearLayout.LayoutParams clp = new LinearLayout.LayoutParams(both ? -1 : -2, both ? -2 : (int) (46 * d));
        clp.gravity = Gravity.CENTER_HORIZONTAL;
        clp.topMargin = (int) (4 * d);
        f.addView(both ? SetupPage.pair(this, pad, (int) (220 * d), cancel, (int) (150 * d), (int) (46 * d)) : cancel, clp);
        return f;
    }

    private static boolean isCardButton(View v) {
        return v.getBackground() instanceof android.graphics.drawable.StateListDrawable;  // (cardButton, as styleCardText)
    }

    private TextView cardText() {
        TextView t = new TextView(this);
        t.setTextSize(15);
        return t;
    }

    private TextView cardButton(CharSequence text, View.OnClickListener click) { return cardButton(text, click, true); }

    private TextView cardButton(CharSequence text, View.OnClickListener click, boolean main) {
        return GameUi.artButton(this, text, click, main);
    }

    private static void styleCardText(android.view.ViewGroup g) {
        for (int i = 0; i < g.getChildCount(); i++) {
            View v = g.getChildAt(i);
            if (v instanceof Button) {
                v.setBackgroundTintList(android.content.res.ColorStateList.valueOf(0xFF8B5A2B));
                ((Button) v).setTextColor(0xFFFFF6E0);
                continue;
            }
            if (v instanceof PaintProgressBar) continue;
            if (v instanceof android.widget.ProgressBar) {  // (the game's value button green on a paper shade)
                ((android.widget.ProgressBar) v).setProgressTintList(android.content.res.ColorStateList.valueOf(0xFF4FAE1C));
                ((android.widget.ProgressBar) v).setProgressBackgroundTintList(android.content.res.ColorStateList.valueOf(0xFFB4B9A2));
                continue;
            }
            if (v.getBackground() instanceof android.graphics.drawable.StateListDrawable) continue;  // (the game's buttons: cardButton)
            if (v instanceof TextView) {
                ((TextView) v).setTextColor(GameUi.OPTION_TEXT);
                ((TextView) v).setLinkTextColor(0xFF1F5FA8);
            } else if (v instanceof android.view.ViewGroup) styleCardText((android.view.ViewGroup) v);
        }
    }

    void importAgain() {
        if (started) {
            prefs.edit().putBoolean("import_again", true).commit();
            restartApp();
        } else showSetup(getString(R.string.check_choose), false);
    }

    private void showSetup(String problem, boolean extractFailed) {
        float d = getResources().getDisplayMetrics().density;
        boolean picker = hasPicker();
        SetupArt.drop();
        setupMusic(null);
        if (drcDisplay != null) drcDisplay.setupArt(true);
        SetupNotice notice = new SetupNotice(new File(gameDir()).exists(), extractFailed, tv);
        LinearLayout box = new LinearLayout(this);
        box.setOrientation(LinearLayout.VERTICAL);
        TextView t = cardText();
        t.setTextSize(17);
        boolean present = hasGameFiles(), again = present && !extractFailed;
        if (notice.line != SetupNotice.Line.CHOOSE) {
            t.setText(again ? R.string.check_choose : notice.line == SetupNotice.Line.EXTRACT_FAILED ? R.string.setup_extract_bad : R.string.setup_files_bad);
            box.addView(t);
        }
        if (tv || !picker) {
            //noinspection ResultOfMethodCallIgnored
            importDir().mkdirs();  // (there for adb push to copy into)
        }
        // the files themselves, not their folder: some devices' folder picker lists nothing on the
        // internal storage (Android 16 with AOSP DocumentsUI, on a Snapdragon and a Unisoc device)
        box.addView(cardButton(getText(R.string.setup_extract_files), v -> pickArchiveFiles()));
        if (hasTreePicker()) box.addView(cardButton(getText(R.string.setup_extract_folder), v -> pickArchiveFolder(), false));
        if (tv && picker) box.addView(cardButton(getText(R.string.tv_import_button), v -> extractFromImportDir(), false));
        if (present) box.addView(cardButton(getText(R.string.crash_start_game), v -> checkAndStart(), false));
        if (Backup.hasGameFiles(baseDir(), getFilesDir(), getNoBackupFilesDir()))
            box.addView(GameUi.redButton(cardButton(getText(R.string.opt_remove_game), v -> askRemoveGame(), false)));
        View screen = corner(withInfo(bannerScreen(box), () -> showSetupDetails(notice, problem, extractFailed), true),
                R.drawable.setup_help, R.string.menu_about, this::showLicenses, false);
        setContentView(screen);
        if (notice.error() && !again) {
            t.setTextColor(0xFFB3261E);
            t.setTypeface(t.getTypeface(), android.graphics.Typeface.BOLD);
        }
    }

    private View withInfo(View screen, Runnable tap, boolean left) { return corner(screen, R.drawable.setup_info, R.string.setup_details, tap, left); }

    private View corner(View screen, int art, int label, Runnable tap, boolean left) {
        cornerButton(screen, screen instanceof SetupPage ? new GameUi.InfoIcon(this) : getDrawable(art), label, tap, left);
        return screen;
    }

    private android.widget.ImageView cornerButton(View screen, android.graphics.drawable.Drawable art, int label, Runnable tap, boolean left) {
        float d = getResources().getDisplayMetrics().density;
        android.widget.ImageView info = new android.widget.ImageView(this);
        info.setImageDrawable(art);
        info.setScaleType(android.widget.ImageView.ScaleType.FIT_CENTER);
        info.setFocusable(true);
        info.setContentDescription(getString(label));
        info.setImageTintMode(android.graphics.PorterDuff.Mode.MULTIPLY);
        info.setImageTintList(new android.content.res.ColorStateList(new int[][] {{android.R.attr.state_pressed}, {}}, new int[] {0xFF9A9A9A, 0xFFFFFFFF}));
        if (screen instanceof SetupPage) GameUi.corners(info);
        else {
            android.graphics.drawable.GradientDrawable ring = new android.graphics.drawable.GradientDrawable();
            ring.setShape(android.graphics.drawable.GradientDrawable.OVAL);
            ring.setStroke(GameUi.px(this, 4), GameUi.YELLOW);
            info.setForeground(GameUi.states(new android.graphics.drawable.ColorDrawable(0), ring));
        }
        info.setOnClickListener(v -> tap.run());
        android.widget.FrameLayout.LayoutParams ilp = new android.widget.FrameLayout.LayoutParams(infoSize(), infoSize(),
                Gravity.TOP | (left ? Gravity.LEFT : Gravity.RIGHT));
        info.setOnApplyWindowInsetsListener((v, in) -> {
            placeCorner(v, ilp, in, left, getWindowManager().getCurrentWindowMetrics().getBounds().width(), d);
            return in;
        });
        ((android.widget.FrameLayout) screen).addView(info, ilp);
        return info;
    }

    private android.widget.ImageView musicButton;

    private void setupMusic(View page) {
        musicButton = page != null && SetupMusic.file(this) != null && GameIcons.get(GameIcons.MUSIC) != null
                ? cornerButton(page, new GameUi.MusicIcon(), R.string.opt_music_volume, () -> {
                    SetupMusic.tap(this);
                    musicShown();
                }, true) : null;
        if (resumed || musicButton == null) setupMusicGoesOn();
    }

    private void setupMusicGoesOn() {
        if (musicButton == null) SetupMusic.stop(this, true);
        else SetupMusic.play(this, false);
        musicShown();
    }

    private void musicShown() {
        if (musicButton == null) return;
        musicButton.setStateDescription(getString(SetupMusic.playing() ? R.string.opt_on : R.string.opt_off));
        musicButton.invalidate();
    }

    private boolean setupKeys;  // a keyboard was used last on the pages before the game

    private String songKeys() {
        boolean keys = setupKeys;
        for (int id : InputDevice.getDeviceIds()) keys |= !controllerConnected() && InputMapper.keyboard(InputDevice.getDevice(id));
        if (!keys && !controllerConnected()) return "";
        String all = "";
        for (boolean right : new boolean[] {true, false}) {
            String name = right ? "R" : "L";
            if (keys) {
                String key = InputMapper.shoulderKey(this, prefs, right);
                if (key == null) continue;
                name = getString(R.string.song_key, name, key);
            }
            all += (all.isEmpty() ? "\n\n" : "\n") + getString(right ? R.string.song_next : R.string.song_back, name);
        }
        return all;
    }

    private void showInfo(int text) {
        new GameDialog(this).title(R.string.setup_details).message(getString(text) + (musicButton == null ? "" : songKeys())).within(bannerDialogBox).reader().button(R.string.opt_ok, null).show();
    }

    private int infoSize() {
        android.util.DisplayMetrics m = getResources().getDisplayMetrics();
        return BannerFit.cornerSize(AppDensity.side(this, m.widthPixels, m.heightPixels));
    }

    static int[] placeCorner(View v, android.widget.FrameLayout.LayoutParams lp, WindowInsets in, boolean left, int winW, float density) {
        android.graphics.Insets bars = in.getInsets(WindowInsets.Type.systemBars());
        java.util.List<float[]> cuts = new java.util.ArrayList<>();
        if (in.getDisplayCutout() != null)
            for (android.graphics.Rect c : in.getDisplayCutout().getBoundingRects()) cuts.add(new float[] {c.left, c.top, c.right, c.bottom});
        int[] p = BannerFit.corner(winW, lp.width, (int) (12 * density), bars.left, bars.top, bars.right, left, cuts);
        lp.topMargin = p[1];
        if (left) lp.leftMargin = p[2];
        else lp.rightMargin = p[2];
        v.setLayoutParams(lp);
        return p;
    }

    private void showSetupDetails(SetupNotice notice, String problem, boolean extractFailed) {
        StringBuilder text = new StringBuilder();
        for (SetupNotice.Part part : notice.details) {
            if (text.length() > 0) text.append("\n\n");
            switch (part) {
                case WELCOME: text.append(getString(R.string.setup_welcome)); break;
                case PROBLEM: text.append(extractFailed || hasGameFiles() ? problem : getString(R.string.setup_problem, problem)); break;
                case TV_TEXT: text.append(getString(R.string.tv_setup_text, importDir().getAbsolutePath())); break;
            }
        }
        new GameDialog(this).title(R.string.setup_details).message(text).within(bannerDialogBox).button(R.string.opt_ok, null).show();
    }

    private SetupPage pageBefore;

    private void showGame() {
        pageBefore = screenRoot instanceof SetupPage p ? p : null;
        screenRoot = null;
        SetupArt.drop();
        FrameLayout root = gameRoot = new GameRoot(this);
        surface = new SurfaceView(this);
        surface.getHolder().addCallback(this);
        bufW = bufH = 0;
        surface.addOnLayoutChangeListener((v, l, t, r, b, ol, ot, or, ob) -> {
            if (ownSurface != null && (r - l != surfaceW || b - t != surfaceH)) surfaceSized(r - l, b - t);
        });
        root.addView(surface, new FrameLayout.LayoutParams(FrameLayout.LayoutParams.MATCH_PARENT, FrameLayout.LayoutParams.MATCH_PARENT));
        controls = new ControlsView(this, this);
        controls.realTouch = pointer::hide;
        padPlace = new FrameLayout(this);
        frontHandler.post(frontPoll);
        root.addView(controls, new FrameLayout.LayoutParams(FrameLayout.LayoutParams.MATCH_PARENT, FrameLayout.LayoutParams.MATCH_PARENT,
                Gravity.TOP));
        root.addView(padPlace, new FrameLayout.LayoutParams(FrameLayout.LayoutParams.MATCH_PARENT, 0, Gravity.BOTTOM));
        darkCover = new DarkCover(this);
        root.addView(darkCover, new FrameLayout.LayoutParams(FrameLayout.LayoutParams.MATCH_PARENT, FrameLayout.LayoutParams.MATCH_PARENT));
        setContentView(root);
        applyControlsAppearance();
        hideSystemBars();
    }

    private FrameLayout gameRoot, padPlace;
    private boolean split;

    private final class GameRoot extends PictureRoot {
        GameRoot(android.content.Context c) { super(c); }

        @Override
        protected void onMeasure(int wide, int tall) {
            int w = MeasureSpec.getSize(wide), h = MeasureSpec.getSize(tall), game = split ? Pictures.gameLines(w, h) : LayoutParams.MATCH_PARENT;
            surface.getLayoutParams().height = controls.getLayoutParams().height = game;
            padPlace.getLayoutParams().height = split ? h - game : 0;
            super.onMeasure(wide, tall);
        }

        @Override
        protected void onSizeChanged(int w, int h, int ow, int oh) {
            super.onSizeChanged(w, h, ow, oh);
            post(MainActivity.this::windowChanged);
        }
    }

    private boolean onPadPlace(MotionEvent e) { return split && padPlace != null && e.getY() >= padPlace.getTop(); }

    private LoadingPage loadingPage(SetupArt.Look look) {
        SetupPage before = pageBefore;
        pageBefore = null;
        PaintProgressBar bar = new PaintProgressBar(this);
        if (look != null) {
            TextView detail = SetupPage.text(this);
            SetupPage page = SetupPage.loading(this, look, detail, bar);
            if (before != null) page.goOn(before);
            return new LoadingPage(page, null, detail, bar);
        }
        LinearLayout box = new LinearLayout(this);
        box.setOrientation(LinearLayout.VERTICAL);
        TextView t = cardText(), detail = cardText();
        box.addView(t);
        LinearLayout.LayoutParams blp = new LinearLayout.LayoutParams(-1, -2);
        blp.gravity = Gravity.CENTER_HORIZONTAL;
        box.addView(bar, blp);
        box.addView(detail);
        View screen = bannerScreen(box);
        screenRoot = null;
        return new LoadingPage(screen, t, detail, bar);
    }

    private static boolean gameShown;
    private boolean picture;

    private void showsAgain() {
        if (isDestroyed()) return;
        getWindow().setBackgroundDrawableResource(android.R.color.black);
        if ((ownSurface != null || tvShows()) && Native.gameShown()) gameShows();
        else controls.postDelayed(this::showsAgain, resumed ? 30 : 150);
    }

    private void gameShows() {
        gameShown = picture = true;
        getWindow().setBackgroundDrawableResource(android.R.color.black);
        applyControlsAppearance();
    }

    private boolean gameRuns() { return resumed && menusPausing == 0 && Native.startHoldState() == 0; }

    private void showCacheLoading(java.util.concurrent.Future<SetupArt.Look> art) {
        if (surface == null || !(surface.getParent() instanceof FrameLayout)) return;
        FrameLayout root = (FrameLayout) surface.getParent(), holder = new FrameLayout(this);
        root.addView(holder, new FrameLayout.LayoutParams(FrameLayout.LayoutParams.MATCH_PARENT, FrameLayout.LayoutParams.MATCH_PARENT));
        final long t0 = android.os.SystemClock.uptimeMillis();
        final android.os.Handler h = new android.os.Handler(android.os.Looper.getMainLooper());
        class Loading implements Runnable, android.view.ViewTreeObserver.OnPreDrawListener {
            private LoadingPage page;
            private long alone, last = t0;

            private boolean there() {
                if (page != null) return true;
                if (!art.isDone() && android.os.SystemClock.uptimeMillis() - t0 < LoadingPage.ART_MS) return false;
                page = loadingPage(SetupArt.now(art));
                page.begin();
                holder.addView(page.view);
                return true;
            }

            @Override
            public boolean onPreDraw() {
                boolean had = page != null, over = holder.getParent() != root;
                if (!over && !there()) return false;
                root.getViewTreeObserver().removeOnPreDrawListener(this);
                return over || had;
            }

            @Override
            public void run() {
                long[] p = Native.cacheProgress();
                if (holder.getParent() != root || isDestroyed()) return;
                long now = android.os.SystemClock.uptimeMillis();
                boolean loaded = p[0] == 2;
                if (loaded && gameRuns()) alone += now - last;
                last = now;
                if (loaded && (Native.gameShown() || alone > LoadingPage.ALONE_MS)) {
                    gameShows();
                    if (page == null) root.removeView(holder);
                    else holder.animate().alpha(0).setDuration(LoadingPage.LEAVE_MS).withEndAction(() -> root.removeView(holder));
                    return;
                }
                if (there()) {
                    if (loaded) page.full();
                    else if (LoadingPage.loading(p)) page.show(p);
                }
                h.postDelayed(this, resumed && (loaded || page == null) ? 30 : 150);
            }
        }
        Loading loading = new Loading();
        root.getViewTreeObserver().addOnPreDrawListener(loading);
        loading.run();
    }

    // savestate.cpp slot_path: slot 1..5, auto 6..7, last session 8, the shortcut's 9, the moment before it loaded 10
    static final int LAST_SLOT = 8, QUICK_SLOT = 9, BEFORE_SLOT = 10, ALL_SLOTS = 10;

    static File stateFile(File base, int slot, String ext) {
        String name = slot == BEFORE_SLOT ? "before" : slot == QUICK_SLOT ? "quick" : slot == LAST_SLOT ? "last" : slot > 5 ? "auto" + (slot - 5) : "slot" + slot;
        return new File(Folders.states(base), name + "." + ext);
    }

    static boolean hasStates(File base) {
        for (int slot = 1; slot <= ALL_SLOTS; slot++) if (stateFile(base, slot, "bin").exists()) return true;
        return false;
    }

    static long progressTime(File f) {
        long t = f.lastModified() / 1000;
        File[] in = f.listFiles();
        if (in != null) for (File x : in) t = Math.max(t, progressTime(x));
        return t;
    }

    static int continueSlot(String[][] slots, long progress, String save, long now, String skip) {
        int newest = 0;
        long at = 0, last = 0;
        for (int i = 0; i < slots.length; i++) {
            long t = Long.parseLong(slots[i][5]);
            if (!slots[i][0].equals("1") || t <= 0 || i + 1 == BEFORE_SLOT) continue;
            String key = slots[i].length > 9 ? slots[i][8] : "0";
            long order = slots[i].length > 9 ? Long.parseLong(slots[i][9]) : 0;
            boolean known = !key.equals("0") && !save.equals("0");
            if (known ? !key.equals(save) : t < progress || t > now) continue;
            if (newest > 0 && (order > 0 && last > 0 ? order < last : t < at)) continue;
            newest = i + 1;
            at = t;
            last = order;
        }
        return newest == 0 || progress == 0 || at > now || slots[newest - 1][5].equals(skip) ? 0 : slots[newest - 1][1].equals("1") ? newest : -1;
    }

    static int startSlot(SharedPreferences prefs, String[][] slots, long progress, String save) {
        String skip = prefs.getString("start_skip", "");
        int slot = continueSlot(slots, progress, save, System.currentTimeMillis() / 1000, skip);
        String state = slot > 0 ? slots[slot - 1][5] : "";
        boolean fresh = prefs.getBoolean("start_fresh", false), crashed = slot > 0 && state.equals(prefs.getString("start_trying", ""));
        if (slot > 0 && (fresh || crashed)) skip = state;
        if (fresh) slot = 0;
        else if (crashed) slot = -1;
        prefs.edit().remove("start_fresh").putString("start_skip", skip).putString("start_trying", slot > 0 ? state : "").commit();
        return slot;
    }

    private void continueWhereLeft(long progress, String save) {
        final android.os.Handler h = new android.os.Handler(android.os.Looper.getMainLooper());
        h.post(new Runnable() {
            @Override
            public void run() {
                int st = Native.startHoldState();
                if (st == 0) return;
                if (st == 1) { h.postDelayed(this, 100); return; }
                String[][] slots = new String[ALL_SLOTS][];
                for (int i = 0; i < slots.length; i++) slots[i] = Native.saveSlotInfo(i + 1);
                int slot = startSlot(prefs, slots, progress, save);
                if (slot > 0) {
                    loadState(slot);
                    android.widget.Toast.makeText(MainActivity.this, R.string.start_last_loading, android.widget.Toast.LENGTH_SHORT).show();
                    h.postDelayed(MainActivity.this::continued, 20000);
                    return;
                }
                if (slot != 0) android.widget.Toast.makeText(MainActivity.this, R.string.start_last_unusable, android.widget.Toast.LENGTH_LONG).show();
                Native.setStartHold(false);
            }
        });
    }

    private void continued() { if (!safeStart) prefs.edit().remove("start_trying").commit(); }

    private void hideSystemBars() {
        WindowInsetsController c = getWindow().getInsetsController();
        if (c == null) return;
        c.hide(WindowInsets.Type.systemBars());
        c.setSystemBarsBehavior(WindowInsetsController.BEHAVIOR_SHOW_TRANSIENT_BARS_BY_SWIPE);
    }

    int shadows() { return prefs.getInt("shadows", prefs.getBoolean("distant_shadows", true) ? 2 : 1); }

    private void applyOptions() {
        SafeStart.option("bloom_strength", prefs.getInt("bloom_strength", Native.getOption("bloom_strength")));
        for (String key : LOOKS) SafeStart.option(key, look(key));
        SafeStart.option("fsr", prefs.getBoolean("fsr", false) ? 1 : 0);
        SafeStart.option("smaa", prefs.getBoolean("smaa", false) ? 1 : 0);
        SafeStart.option("edge_smoothing", prefs.getBoolean("edge_smoothing", true) ? 1 : 0);
        SafeStart.option("depth_of_field", prefs.getBoolean("depth_of_field", true) ? 1 : 0);
        SafeStart.option("shadows", shadows());
        SafeStart.option("sharp_shadows", prefs.getBoolean("sharp_shadows", false) ? 1 : 0);
        SafeStart.option("hdr_white", prefs.getInt("hdr_white", 0));
        SafeStart.option("aniso", prefs.getBoolean("aniso", Native.getOption("aniso") != 0) ? 1 : 0);
        Native.setOption("vsync", prefs.getBoolean("vsync", false) ? 1 : 0);
        sendAspect();
        Native.setOption(FrameRate.KEY_FPS, nativeFps());
        Native.setOption("one_picture", drcDisplay != null && wantedPictures().one() ? 1 : 0);
        Native.setOption("drc_shape", drcShape());
        Native.setOption("easy_buttons", easyButtons() ? 1 : 0);
        tellButtonMarks();
        SafeStart.option("title_once", 1);
        SafeStart.option("dyn_res_min", prefs.getInt("dyn_res_min", 0) > 0 ? DYN_RES_MIN : 0);
        applyGameOptions();
    }

    private static final String[][] MOD_CONFLICTS = {
            {"cheat_cards", "challenge_unpainted"},
            {"cheat_kamek", "challenge_kamek_hide"},
            {"cheat_kamek", "challenge_kamek_purple"},
            {"cheat_hp", "challenge_enemy_dmg"},
            {"cheat_hp", "challenge_hp_drain"},
            {"cheat_block", "challenge_unblockable"},
            {"cheat_one_hit", "challenge_enemy_hp"},
            {"cheat_paint", "challenge_thing_paint"},
            {"cheat_coins", "challenge_no_roshambo_coins"},
            {"cheat_coins", "challenge_defeat_coins"},
    };

    static void sanitizeModConflicts(SharedPreferences prefs) {
        SharedPreferences.Editor ed = null;
        for (String[] pair : MOD_CONFLICTS) {
            if (prefs.getBoolean(pair[0], false) && prefs.getBoolean(pair[1], false)) {
                if (ed == null) ed = prefs.edit();
                ed.putBoolean(pair[1], false);
            }
        }
        if (ed != null) ed.commit();
    }

    /** Up to v0.8.0 the volume of the effects was theirs too: they start with it. */
    static void splitVolumes(SharedPreferences prefs) {
        SharedPreferences.Editor ed = prefs.edit();
        for (String key : new String[] {"background_volume", "gamepad_volume"})
            if (!prefs.contains(key)) ed.putInt(key, prefs.getInt("effects_volume", 100));
        ed.commit();
    }

    void applyGameOptions() {
        splitVolumes(prefs);
        if (!safeStart) {
            if (!prefs.getBoolean("unused_cards_migrated", false)) {
                SharedPreferences.Editor ed = prefs.edit().putBoolean("unused_cards_migrated", true);
                if (!prefs.getBoolean("cheats", false) && prefs.getBoolean("unused_cards", OptionsMenu.UNUSED_CARDS))
                    ed.putBoolean("unused_cards", false);
                ed.commit();
            }
            sanitizeModConflicts(prefs);
        }
        SafeStart.option("intro_skip", prefs.getBoolean("intro_skip", false) ? 1 : 0);
        SafeStart.option("skip_opening", prefs.getBoolean("skip_opening", false) ? 1 : 0);
        SafeStart.option("shuffle_number", prefs.getInt("shuffle_number", 0));
        SafeStart.option("shuffle_cards", prefs.getBoolean("shuffle_cards", false) ? 1 : 0);
        SafeStart.option("instant_text", prefs.getBoolean("instant_text", false) ? 1 : 0);
        SafeStart.option("talk_on", prefs.getBoolean("talk_on", false) ? 1 : 0);
        SafeStart.option("auto_flick", prefs.getBoolean("auto_flick", false) ? 1 : 0);
        SafeStart.option("fast_cards", prefs.getBoolean("fast_cards", false) ? 1 : 0);
        SafeStart.option("battle_speed", prefs.getInt("battle_speed", 1));
        SafeStart.option("hp_bars", prefs.getBoolean("hp_bars", false) ? 1 : 0);
        SafeStart.option("show_damage", prefs.getBoolean("show_damage", false) ? 1 : 0);
        SafeStart.option("show_stats", prefs.getBoolean("show_stats", false) ? 1 : 0);
        SafeStart.option("fast_shaders", prefs.getBoolean("fast_shaders", false) ? 1 : 0);
        SafeStart.option("card_piles", prefs.getBoolean("card_piles", true) ? 1 : 0);
        SafeStart.option("card_upgrades", prefs.getBoolean("card_upgrades", true) ? 1 : 0);
        SafeStart.option("auto_state", prefs.getInt("auto_state", 0));
        SafeStart.option("challenges", prefs.getBoolean("challenges", false) ? 1 : 0);
        SafeStart.option("challenge_enemy_dmg", prefs.getBoolean("challenge_enemy_dmg", false) ? 1 : 0);
        SafeStart.option("challenge_enemy_hp", prefs.getBoolean("challenge_enemy_hp", false) ? 1 : 0);
        SafeStart.option("challenge_boss_paint", prefs.getBoolean("challenge_boss_paint", false) ? 1 : 0);
        SafeStart.option("challenge_battle_sets", prefs.getBoolean("challenge_battle_sets", false) ? 1 : 0);
        SafeStart.option("challenge_unpainted", prefs.getBoolean("challenge_unpainted", false) ? 1 : 0);
        SafeStart.option("challenge_thing_paint", prefs.getBoolean("challenge_thing_paint", false) ? 1 : 0);
        SafeStart.option("challenge_sleep_hammer", prefs.getBoolean("challenge_sleep_hammer", false) ? 1 : 0);
        SafeStart.option("challenge_kamek_hide", prefs.getBoolean("challenge_kamek_hide", false) ? 1 : 0);
        SafeStart.option("challenge_kamek_purple", prefs.getBoolean("challenge_kamek_purple", false) ? 1 : 0);
        SafeStart.option("challenge_fewer_1up", prefs.getBoolean("challenge_fewer_1up", false) ? 1 : 0);
        SafeStart.option("challenge_no_roshambo_coins", prefs.getBoolean("challenge_no_roshambo_coins", false) ? 1 : 0);
        SafeStart.option("challenge_faster", prefs.getBoolean("challenge_faster", false) ? 1 : 0);
        SafeStart.option("challenge_feints", prefs.getBoolean("challenge_feints", false) ? 1 : 0);
        SafeStart.option("challenge_unblockable", prefs.getBoolean("challenge_unblockable", false) ? 1 : 0);
        SafeStart.option("challenge_ambushes", prefs.getBoolean("challenge_ambushes", false) ? 1 : 0);
        SafeStart.option("challenge_hp_drain", prefs.getBoolean("challenge_hp_drain", false) ? 1 : 0);
        SafeStart.option("challenge_defeat_coins", prefs.getBoolean("challenge_defeat_coins", false) ? 1 : 0);
        SafeStart.option("cheats", prefs.getBoolean("cheats", false) ? 1 : 0);
        SafeStart.option("cheat_coins", prefs.getBoolean("cheat_coins", false) ? 1 : 0);
        SafeStart.option("cheat_paint", prefs.getBoolean("cheat_paint", false) ? 1 : 0);
        SafeStart.option("cheat_shop", prefs.getBoolean("cheat_shop", false) ? 1 : 0);
        SafeStart.option("cheat_stock", prefs.getBoolean("cheat_stock", false) ? 1 : 0);
        SafeStart.option("cheat_scraps", prefs.getInt("cheat_scraps", 1));
        SafeStart.option("cheat_card_slots", prefs.getInt("cheat_card_slots", 1));
        SafeStart.option("cheat_cards", prefs.getBoolean("cheat_cards", false) ? 1 : 0);
        SafeStart.option("cheat_things", prefs.getBoolean("cheat_things", false) ? 1 : 0);
        SafeStart.option("cheat_kamek", prefs.getBoolean("cheat_kamek", false) ? 1 : 0);
        SafeStart.option("cheat_spin", prefs.getBoolean("cheat_spin", false) ? 1 : 0);
        SafeStart.option("cheat_strike", prefs.getBoolean("cheat_strike", false) ? 1 : 0);
        SafeStart.option("cheat_hearts", prefs.getBoolean("cheat_hearts", false) ? 1 : 0);
        SafeStart.option("cheat_mushrooms", prefs.getBoolean("cheat_mushrooms", false) ? 1 : 0);
        SafeStart.option("cheat_hp", prefs.getBoolean("cheat_hp", false) ? 1 : 0);
        SafeStart.option("cheat_keep", prefs.getBoolean("cheat_keep", false) ? 1 : 0);
        SafeStart.option("cheat_replicas", prefs.getBoolean("cheat_replicas", false) ? 1 : 0);
        SafeStart.option("cheat_copies", prefs.getBoolean("cheat_copies", false) ? 1 : 0);
        SafeStart.option("cheat_spin_things", prefs.getBoolean("cheat_spin_things", false) ? 1 : 0);
        SafeStart.option("cheat_attack", prefs.getBoolean("cheat_attack", false) ? 1 : 0);
        SafeStart.option("cheat_block", prefs.getBoolean("cheat_block", false) ? 1 : 0);
        SafeStart.option("cheat_level_damage", prefs.getBoolean("cheat_level_damage", false) ? 1 : 0);
        SafeStart.option("cheat_no_oneshot", prefs.getBoolean("cheat_no_oneshot", false) ? 1 : 0);
        SafeStart.option("cheat_boss_partners", prefs.getBoolean("cheat_boss_partners", false) ? 1 : 0);
        SafeStart.option("cheat_partner_dmg", prefs.getBoolean("cheat_partner_dmg", false) ? 1 : 0);
        SafeStart.option("cheat_boss_spin", prefs.getBoolean("cheat_boss_spin", false) ? 1 : 0);
        SafeStart.option("cheat_level_paint", prefs.getBoolean("cheat_level_paint", false) ? 1 : 0);
        SafeStart.option("cheat_fast_mario", prefs.getBoolean("cheat_fast_mario", false) ? 1 : 0);
        SafeStart.option("cheat_leave_level", prefs.getBoolean("cheat_leave_level", false) ? 1 : 0);
        SafeStart.option("cheat_flee", prefs.getBoolean("cheat_flee", false) ? 1 : 0);
        SafeStart.option("cheat_one_hit", prefs.getBoolean("cheat_one_hit", false) ? 1 : 0);
        SafeStart.option("detailed_log", prefs.getBoolean("detailed_log", false) ? 1 : 0);
        Native.setOption("audio_boost_db", prefs.getInt("audio_boost_db", 0));
        SafeStart.option("surround_sound", prefs.getBoolean("surround_sound", false) ? 1 : 0);
        Native.setOption("music_volume", prefs.getInt("music_volume", 100));
        Native.setOption("effects_volume", prefs.getInt("effects_volume", 100));
        Native.setOption("background_volume", prefs.getInt("background_volume", 100));
        Native.setOption("gamepad_volume", prefs.getInt("gamepad_volume", 100));
        SafeStart.option("unused_cards", prefs.getBoolean("unused_cards", OptionsMenu.UNUSED_CARDS) ? 1 : 0);
    }

    void applyControlsAppearance() {
        if (controls == null) return;
        // Controls > On-screen controls (back for #63; its own pref: the old switch's controls_visible stays ignored)
        boolean off = tvShows() && drcOnOwnDisplay() && controllerConnected();
        controls.touchPage(touchPage());
        boolean visible = !off && OnscreenControls.visible(prefs, tv, autoHidden) && onTv() == tv && !controls.touchPage;
        controls.setTouchless(onTv() || off);
        darkCover.cover(putDown() && tvShows());
        controls.setVisibility(picture || controls.editing() ? View.VISIBLE : View.INVISIBLE);
        controls.setAppearance(visible, prefs.getFloat("controls_scale", 1f), prefs.getFloat("controls_opacity", 0.45f));
        boolean flexible = prefs.getInt("controls_style", 0) == 1;
        controls.setStyle(flexible);
        controls.setTvBackdrop(prefs.getInt("controls_tv_backdrop", 50) / 100f);  // (the TV shows the TV picture: the TV picture behind the controls here)
        controls.setStickFollows(prefs.getBoolean("stick_follows", true));
        if (drcDisplay != null) drcDisplay.setMenuPlace(menuPlace());
        if (!controls.editing()) controls.setLayoutString(controlsLayout());
        updateLayout();
    }

    private static boolean controllerConnected() { return firstController() != null; }

    /** the first connected controller, or null */
    static InputDevice firstController() {
        for (int id : InputDevice.getDeviceIds()) {
            InputDevice d = InputDevice.getDevice(id);
            if (d != null && !d.isVirtual() && InputMapper.isController(d)) return d;
        }
        return null;
    }

    /** the controller whose assignment is in use while it is connected (null: none) */
    private InputDevice padInUse() {
        InputDevice d = mapper.mapUser < 0 ? null : InputDevice.getDevice(mapper.mapUser);
        return InputMapper.isController(d) ? d : null;
    }

    private InputDevice mapController() {
        InputDevice d = padInUse();
        return d != null ? d : firstController();
    }

    // ------------------------------------------------------------------ surface and screen layout
    @Override
    public void surfaceCreated(SurfaceHolder holder) {}

    @Override
    public void surfaceChanged(SurfaceHolder holder, int format, int w, int h) {
        boolean laidOut = surface != null && surface.getWidth() > 0 && surface.getHeight() > 0;
        ownSurface = holder.getSurface();
        surfaceSized(laidOut ? surface.getWidth() : w, laidOut ? surface.getHeight() : h);
    }

    private void surfaceSized(int w, int h) {
        surfaceW = w;
        surfaceH = h;
        updateBufferSize();  // may ask for another size: surfaceChanged again
        updateLayout();
        routePictures();
    }

    @Override
    public void surfaceDestroyed(SurfaceHolder holder) {
        ownSurface = null;
        routePictures();
    }

    private android.view.Surface ownSurface;
    private boolean ownGamePad, backdropTv, heldUnseen;

    private boolean replaced() { return instance != null && instance != this; }

    void padWindow(android.view.Surface s, int w, int h) {
        if (replaced()) return;
        if (s == null) Native.drcSurfaceChanged(null);
        Native.setDrcPhysical(w, h);
        if (s == null) return;
        tellHdrDisplay();
        Native.drcSurfaceChanged(s);
    }

    void routePictures() {
        if (!libraryLoaded || replaced()) return;
        boolean away = tvShows(), pad = away && ownSurface != null && ownShows() == Pictures.PAD, unseen = started && resumed && !away && ownSurface == null;
        if (unseen != heldUnseen) {
            heldUnseen = unseen;
            if (unseen) holdMenuPause();
            else releaseMenuPause();
        }
        if (ownGamePad && !pad) {
            Native.setOption("drc_window_tv", 0);
            padWindow(null, 0, 0);
        }
        ownGamePad = pad;
        tellHdrDisplay();
        if (away) {
            Native.setTvPhysical(tvOutput.width(), tvOutput.height());
            Native.surfaceChanged(tvOutput.surface());
        } else if (ownSurface != null) {
            Native.setTvPhysical(output(surfaceW), output(surfaceH));
            Native.surfaceChanged(ownSurface);
        } else {
            Native.setTvPhysical(0, 0);
            if (!hasSecondDisplay()) Native.setDrcPhysical(0, 0);
            Native.surfaceDestroyed();
        }
        if (!pad) return;
        sendBackdropTv();
        padWindow(ownSurface, output(surfaceW), output(surfaceH));
    }

    void setBackdropTv(boolean on) {
        backdropTv = on;
        sendBackdropTv();
    }

    private void sendBackdropTv() {
        boolean on = backdropTv && (Native.gameState & Native.STATE_OFF_TV) == 0;
        Native.setBackdropTv(on);
        if (ownGamePad) Native.setOption("drc_window_tv", on ? 1 : 0);
    }

    private TvOutput tvOutput;
    private String shownOn;
    private int dpi;

    private String shownOn() {
        if (!tvOutput.elsewhere()) return "";
        android.graphics.Rect r = getWindowManager().getMaximumWindowMetrics().getBounds();
        return Math.max(r.width(), r.height()) + "x" + Math.min(r.width(), r.height());
    }

    @Override
    public void onConfigurationChanged(android.content.res.Configuration c) {
        super.onConfigurationChanged(c);
        applyOrientation(this, prefs);
        boolean moved = shownOn != null && !shownOn.equals(shownOn());
        if (!moved && AppDensity.dpi(this) == dpi) {
            windowChanged();
            return;
        }
        recreate();
    }

    int tvRole() { return Displays.role(prefs.getInt("tv_role", Displays.IN_HAND)); }

    void setTvRole(int role) {
        prefs.edit().putInt("tv_role", role).apply();
        updateDrcDisplay();
    }

    boolean tvConnected() { return tvOutput != null && tvOutput.display() != null; }

    private boolean gameOnTv() { return tvConnected() && (tvOutput.elsewhere() || pictures != null && pictures.tv != Pictures.NOTHING); }

    boolean tvShows() { return tvOutput != null && tvOutput.showing(); }

    boolean onTv() { return tv || tvOutput != null && (tvOutput.elsewhere() || putDown()); }

    void tvChanged() {
        if (isDestroyed()) return;
        updateDrcDisplay();
        if (libraryLoaded && !replaced()) tellHdrDisplay();
    }

    void tvShown() {
        applyControlsAppearance();
        routePictures();
        if (!libraryLoaded) return;
        Native.setOption(FrameRate.KEY_FPS, nativeFps());
        Native.setOption("fps_generated", builtinMultiplier());
    }

    private DarkCover darkCover;

    private boolean putDown() { return pictures != null && pictures.tv == Pictures.ONE; }

    int tvLines(int displayLines) { return Displays.lines(displayLines, SafeStart.used("res_scale", scalePercent(prefs.getString("res_scale", "auto")))); }

    int tvMode(android.view.Display d) {
        android.view.Display.Mode cur = d.getMode();
        return DisplayModeChoice.pick(modes(d), cur.getPhysicalWidth(), cur.getPhysicalHeight(),
                FrameRate.displayMode(runRate(hz(d), rates(d, cur)), true));
    }

    private GameDialog padLost;
    private boolean padThere = controllerConnected();
    private final android.hardware.input.InputManager.InputDeviceListener padWatch = new android.hardware.input.InputManager.InputDeviceListener() {
        @Override
        public void onInputDeviceAdded(int id) {
            padThere = controllerConnected();
            if (padThere && padLost != null) padLost.dismiss();
            if (padThere && questionStands()) questionMain.requestFocusFromTouch();
            showWorkSetup();
        }

        @Override public void onInputDeviceChanged(int id) {}

        @Override
        public void onInputDeviceRemoved(int id) {
            if (mapper.deviceGone(id)) pushInput();
            if (lastController != null && lastController.getId() == id) inputSource(null);
            showWorkSetup();
            boolean lost = padThere && !controllerConnected();
            padThere = controllerConnected();
            if (!lost || !started || !resumed || padLost != null || !putDown() && !tvOutput.elsewhere()) return;
            slowHint.hide();
            if (menusOpen == 0 && topDialog() == null) onMenu();
            GameDialog d = new GameDialog(MainActivity.this).title(R.string.pad_lost_title).message(R.string.pad_lost_text).button(R.string.opt_ok, null);
            d.setOnDismissListener(x -> padLost = null);
            padLost = d;
            keyHandler.post(d::show);
        }
    };

    /** a rect of aspect `a` letterboxed in r (as the renderer draws it) */
    private static RectF fit(RectF r, float a) {
        RectF o = new RectF(r);
        if (r.width() / r.height() > a) {
            float w = r.height() * a;
            o.left += (r.width() - w) / 2;
            o.right = o.left + w;
        } else {
            float h = r.width() / a;
            o.top += (r.height() - h) / 2;
            o.bottom = o.top + h;
        }
        return o;
    }

    // ------------------------------------------------------------------ GamePad on a second display
    // dual-screen devices: the GamePad picture on the second screen (DrcDisplay), the TV picture
    // alone in the main window; the option "GamePad screen" in Graphics (on by default)
    private DrcDisplay drcDisplay;

    static void applyOrientation(Activity act, android.content.SharedPreferences p) {
        int o = MenuRules.orientation(p.getInt("screen_orientation", -1), secondDisplay(act, p));
        act.setRequestedOrientation(o == MenuRules.ORIENT_AUTO && anyWayUp(act) ? android.content.pm.ActivityInfo.SCREEN_ORIENTATION_FULL_USER
                : o == MenuRules.ORIENT_LANDSCAPE ? android.content.pm.ActivityInfo.SCREEN_ORIENTATION_LANDSCAPE
                : o == MenuRules.ORIENT_UPSIDE_DOWN ? android.content.pm.ActivityInfo.SCREEN_ORIENTATION_REVERSE_LANDSCAPE
                : android.content.pm.ActivityInfo.SCREEN_ORIENTATION_SENSOR_LANDSCAPE);
    }

    private static boolean anyWayUp(Activity act) {
        if (!(act instanceof MainActivity) || isTv(act) || Displays.second(act, android.view.Display.DEFAULT_DISPLAY) != null) return false;
        android.graphics.Rect r = act.getWindowManager().getMaximumWindowMetrics().getBounds();
        return (Pictures.roomForBoth(r.width(), r.height()) || Pictures.roomForBoth(r.height(), r.width())) && AppDensity.large(act);
    }

    static boolean secondDisplay(android.content.Context c, SharedPreferences p) {
        return Pictures.second(Displays.second(c, android.view.Display.DEFAULT_DISPLAY) != null, p.getInt("single_screen", 0) == Pictures.SINGLE_ON, false);
    }

    int screenOrientation() { return orientationOf(prefs.getInt("screen_orientation", -1)); }

    int orientationOf(int saved) { return MenuRules.orientation(saved, secondDisplay(this, prefs)); }

    void setScreenOrientation(int o) {
        prefs.edit().putInt("screen_orientation", MenuRules.pick(o, MenuRules.ORIENT_UPSIDE_DOWN + 1, MenuRules.ORIENT_AUTO)).apply();
        applyOrientation(this, prefs);
    }

    void setTextSize(int step) { prefs.edit().putInt("text_size", step).apply(); }

    void testRumble() { rumbler().test(); }

    boolean canRumble() { return rumbler().canVibrate(); }

    MenuLineup.View setupLineup() { return drcDisplay == null ? null : drcDisplay.setupLineup(); }

    boolean hasSecondDisplay() { return pictures != null && pictures.padOn != Pictures.NO_DISPLAY; }

    private Pictures pictures;

    boolean singleSetting() { return prefs.getInt("single_screen", 0) == Pictures.SINGLE_ON; }

    boolean singleOffered() { return secondDisplay() != null && !tvOutput.elsewhere(); }

    void setSingle(boolean on) {
        prefs.edit().putInt("single_screen", on ? Pictures.SINGLE_ON : 0).apply();
        applyOrientation(this, prefs);
        updateDrcDisplay();
    }

    private int hereId() { return getDisplay() == null ? android.view.Display.DEFAULT_DISPLAY : getDisplay().getDisplayId(); }

    private android.view.Display secondDisplay() { return Displays.second(this, hereId()); }

    private android.view.Display tvDisplay() { return Displays.tv(this, hereId()); }

    private Pictures wantedPictures() {
        return Pictures.wanted(secondDisplay() != null, tvDisplay() != null, tvOutput.elsewhere(), singleSetting(), tvRole(), below());
    }

    private boolean roomForBoth() {
        android.graphics.Rect r = getWindowManager().getCurrentWindowMetrics().getBounds();
        return Pictures.roomForBoth(r.width(), r.height()) && AppDensity.large(this);
    }

    boolean bothOffered() { return !safeStart && !tv && !tvOutput.elsewhere() && tvDisplay() == null && secondDisplay() == null && roomForBoth(); }

    boolean bothSetting() { return prefs.getBoolean("both_below", bothUsual()); }

    boolean bothUsual() {
        android.graphics.Rect r = getWindowManager().getCurrentWindowMetrics().getBounds();
        return Pictures.bothAtFirst(r.width(), r.height());
    }

    void setBoth(boolean on) {
        prefs.edit().putBoolean("both_below", on).apply();
        updateDrcDisplay();
    }

    private boolean below() { return bothOffered() && SafeStart.used("both_below", bothSetting()); }

    private void windowChanged() {
        if (drcDisplay != null && !isDestroyed() && split != below()) updateDrcDisplay();
        if (openMenu != null) openMenu.displaysChanged();
    }

    boolean singleMode() { return drcDisplay != null && wantedPictures().one(); }

    private int ownShows() { return pictures == null ? Pictures.NOTHING : pictures.ownNow(tvShows(), drcOnOwnDisplay()); }

    void gameStateChanged() {
        if (drcDisplay != null) drcDisplay.settingsWanted();
        updateDrcDisplay();
        updateLayout();
        showFastScene();
        showSlowHint();
        if (controls != null) {
            boolean line = (Native.gameState & Native.STATE_CUT_LINE) != 0;
            controls.cutting = padShown && (line || cutOnTop());
            cutLine(line);
            if (controls.touchPage(touchPage())) applyControlsAppearance();
        }
    }

    int drcShape() { return shapeHere(SafeStart.used("drc_shape", drcShapeSetting())); }

    private int shapeHere(int shape) { return ownShows() == Pictures.PAD ? DrcShape.FIT : shape; }

    int drcShapeSetting() { return MenuRules.shape(prefs.getInt("drc_shape", DrcShape.DEFAULT), drcExtendApplies()); }

    boolean drcExtendApplies() { return hasSecondDisplay() && android.os.Build.VERSION.SDK_INT >= 33; }

    boolean padOnSecond() { return drcDisplay != null && wantedPictures().own == Pictures.GAME && wantedPictures().padOn == Pictures.SECOND; }

    boolean padOnBottom() { return drcDisplay != null && wantedPictures().padOn == Pictures.SECOND; }

    boolean menuButtonMoves() { return padWindowWanted() && wantedPictures().padOn != Pictures.TV && drcShapeSetting() != DrcShape.EXTEND; }

    boolean padWindowWanted() { return drcDisplay != null && wantedPictures().padOn != Pictures.NO_DISPLAY; }

    private void sendDrcShape() {
        int shape = drcShape();
        boolean both = shape == DrcShape.EXTEND && (Native.gameState & Native.STATE_OFF_TV) != 0;
        Native.setOption("drc_shape", both ? DrcShape.FIT : shape);
    }

    void setDrcShape(int shape) {
        prefs.edit().putInt("drc_shape", MenuRules.pick(shape, DrcShape.EXTEND + 1, DrcShape.DEFAULT)).apply();
        sendDrcShape();
        if (drcDisplay != null) drcDisplay.menuChanged();
    }

    boolean aspectOnTv() { return tvDisplay() != null && wantedPictures().tv != Pictures.NOTHING; }

    boolean aspectMatters() {
        android.view.Display.Mode m = aspectOnTv() ? tvDisplay().getMode() : null;
        android.graphics.Rect r = getWindowManager().getCurrentWindowMetrics().getBounds();
        int w = m != null ? m.getPhysicalWidth() : r.width(), h = m != null ? m.getPhysicalHeight() : r.height();
        return !Pictures.wide(w, wantedPictures().padOn == Pictures.BELOW ? Pictures.gameLines(w, h) : h);
    }

    // without the row in the settings the choice changes nothing: it may have been made on the other side of a foldable
    private void sendAspect() { SafeStart.option("tv_aspect", tvOutput == null || aspectMatters() ? prefs.getInt("tv_aspect", 0) : 0); }

    boolean onePicture() { return wantedPictures().one(); }

    String displaysNow() {
        return wantedPictures() + ", now " + pictures + ", second " + (secondDisplay() != null) + ", TV " + (tvDisplay() != null) + ", both " + bothOffered() + ", aspect " + aspectMatters();
    }

    boolean cutTopSetting() { return prefs.getBoolean("cut_top", true); }

    boolean cutTopApplies() { return drcDisplay != null && wantedPictures().cutsSwap(); }

    void setCutTop(boolean on) {
        prefs.edit().putBoolean("cut_top", on).apply();
        sendCutTop();
    }

    private void sendCutTop() { Native.setOption("cut_top", pictures != null && pictures.cutsSwap() && !tvShows() && SafeStart.used("cut_top", cutTopSetting()) ? 1 : 0); }

    boolean cutOnTop() { return (Native.gameState & Native.STATE_CUT_TOP) != 0; }

    boolean levelMapApplies() { return !singleMode() && hasSecondDisplay() && DrcExtend.applies(shapeHere(drcShapeSetting()), false); }

    void setLevelMap(String key, boolean on) {
        prefs.edit().putBoolean(key, on).apply();
        if (drcDisplay != null) drcDisplay.mapChanged();
    }

    private int[] menuCard() {
        android.view.Display[] all = getSystemService(android.hardware.display.DisplayManager.class).getDisplays();
        int[][] sizes = new int[all.length][];
        for (int i = 0; i < all.length; i++) {
            android.graphics.Point p = new android.graphics.Point();
            all[i].getRealSize(p);
            sizes[i] = new int[] {p.x, p.y};
        }
        return MenuBackground.cardSize(sizes);
    }

    void menuBackground() {
        if (started) MenuBackground.build(getFilesDir(), gameDir(), menuCard());
    }

    private void updateDrcDisplay() {
        if (drcDisplay == null) {
            tvOutput = new TvOutput(this);
            shownOn = shownOn();
            drcDisplay = new DrcDisplay(this, active -> {
                routePictures();
                applyControlsAppearance();
            });
            drcDisplay.setMenuPlace(menuPlace());
            if (tvOutput.elsewhere()) applyControlsAppearance();
        }
        android.view.Display second = secondDisplay(), tv = tvDisplay();
        Pictures was = pictures, wanted = wantedPictures();
        if (was == null && started && wanted.padOn == Pictures.BELOW && (Native.gameState & Native.STATE_OFF_TV) != 0) was = Pictures.whole();
        pictures = Pictures.next(was, wanted, started, was != null && was.possible(second != null, tv != null) && (was.padOn != Pictures.BELOW || bothOffered()),
                (Native.gameState & Native.STATE_OFF_TV) != 0);
        if (libraryLoaded && (resumed || !started)) Native.setOption("one_picture", wanted.one() ? 1 : 0);
        tvOutput.update(pictures.tvWindow(started, resumed, menusOpen > 0 || topDialog() != null) != Pictures.NOTHING ? tv : null);
        if (libraryLoaded) {
            sendDrcShape();
            sendCutTop();
        }
        int pad = pictures.padWindow(started, resumed), art = pictures.artWindow(started, resumed);
        boolean both = pictures.padOn == Pictures.BELOW || wanted.padOn == Pictures.BELOW && (split || Pictures.leavesOne(Native.gameState));
        if (both != split) {
            split = both;
            if (gameRoot != null) gameRoot.requestLayout();
        }
        drcDisplay.show(pad == Pictures.SECOND ? second : pad == Pictures.TV ? tv : null, art == Pictures.SECOND ? second : art == Pictures.TV ? tv : null,
                split ? padPlace : null, pad == Pictures.BELOW);
        if (!pictures.equals(was)) tvShown();
        watchFaceDown();
        if (openMenu != null) openMenu.displaysChanged();
    }

    private boolean oneDisplay, padShown;

    boolean oneDisplay() { return oneDisplay; }

    private boolean checkOneDisplay() {
        return pictures != null && !hasSecondDisplay() && !drcOnOwnDisplay() && !screenRemote();
    }

    private boolean touchPage() {
        if (cutOnTop() && (Native.gameState & Native.STATE_CUT_LINE) != 0) return true;
        return checkOneDisplay() && (Native.gameState & (Native.STATE_GAME_MENU | Native.STATE_CHOOSING | Native.STATE_LOOKING | Native.STATE_CARDS_LEAVING)) != 0;
    }

    void displaysChanged() {
        updateDrcDisplay();
        if (checkOneDisplay() != oneDisplay) updateLayout();
    }

    private boolean drcOnOwnDisplay() { return drcDisplay != null && drcDisplay.active(); }

    void updateLayout() {
        if (replaced()) return;
        preferDisplayMode();
        oneDisplay = checkOneDisplay();
        if (surfaceW == 0 || surfaceH == 0 || controls == null) return;
        sendAspect();
        boolean down = tvShows() && putDown();
        int shown = down ? Pictures.ONE : ownShows();
        float W = down ? tvOutput.width() : surfaceW, H = down ? tvOutput.height() : surfaceH;
        RectF full = new RectF(0, 0, W, H);
        boolean dark = ownShows() == Pictures.DARK;
        boolean cut = cutOnTop() && shown == Pictures.GAME && !tvShows();
        padShown = !cut && Pictures.padPicture(shown, Native.gameState, Native.STATE_OFF_TV);
        surface.setVisibility(dark ? View.INVISIBLE : View.VISIBLE);
        controls.setDrcBackdrop(screenRemote());
        RectF tv = padShown ? new RectF(0, 0, -1, -1) : full, drc = padShown ? full : null;
        sendBackdropTv();
        boolean pad = tvShows() && !down ? Pictures.padPicture(Pictures.GAME, Native.gameState, Native.STATE_OFF_TV) : padShown;
        Native.setLayout(pad ? new float[] {0, 0, -1, -1} : new float[4], pad ? new float[4] : null, pad);
        if (drc != null && shown != Pictures.GAME && (!tvShows() || down)) Native.setDrcPhysical(down ? (int) W : output(surfaceW), down ? (int) H : output(surfaceH));
        if (down && drc != null) drc = new RectF(drc.left * surfaceW / W, drc.top * surfaceH / H, drc.right * surfaceW / W, drc.bottom * surfaceH / H);
        padShown |= cut;
        controls.setDrcRect(cut ? fit(full, DRC_ASPECT) : drc);
        controls.setTvRect(dark || cut || tv.right < 0 ? null : fit(tv, TV_ASPECT));
        controls.setPerfHud(SafeStart.used("perf_hud", prefs.getBoolean("perf_hud", false)));
        controls.setPerfItems(prefs.getInt("perf_items", PerfLine.USUAL));
        loadButtonMap();
        controls.perfSettings = this::perfSettingsLines;
        controls.perfElsewhere = () -> drcDisplay != null && drcDisplay.perfHere();
        controls.perfChanged = () -> { if (drcDisplay != null) drcDisplay.perfChanged(); };
        controls.setPerfPosition(prefs.getFloat("perf_line_x", -1), prefs.getFloat("perf_line_y", -1));
        showMenuChoice();
        if (slowHint.shown()) controls.post(this::renewSlowHint);
    }

    private boolean plusHeld, minusHeld, touchMinus;
    private int easyHeld;

    boolean easyButtons() { return prefs.getBoolean("easy_buttons", true); }

    private int easyInput() {
        int own = Native.PLUS | Native.MINUS, held = mapper.held(), fresh = held & own & ~easyHeld;
        easyHeld = held & own;
        if ((fresh & Native.PLUS) != 0) controls.post(this::openSettings);
        else if (fresh != 0) controls.post(() -> { if (started) tapToGame(Native.easySelect()); });
        return held & ~own | mapper.pulsed() | ((held & (Native.UP | Native.DOWN)) != 0 ? Native.EASY : 0);
    }

    private void openSettings() { if (started && topDialog() == null) onMenu(); }

    static volatile boolean muted;
    private int actionsHeld, touchedBefore;

    private void shortcut(int which) {
        if (!started || topDialog() != null || Native.startHoldState() != 0) return;
        switch (which) {
            case InputMapper.SAVE_STATE:
                whenStateDone(1, 30000, () -> Native.saveState(QUICK_SLOT), r -> say(stateResult(QUICK_SLOT, r[2])));
                break;
            case InputMapper.LOAD_STATE:
                if (Native.saveSlotInfo(QUICK_SLOT)[0].equals("1")) loadState(QUICK_SLOT, true);
                else say(slotLabel(QUICK_SLOT) + ": " + getString(R.string.opt_slot_empty));
                break;
            case InputMapper.MUTE:
                muted = !muted;
                Native.setOption("muted", muted ? 1 : 0);
                say(getString(muted ? R.string.sound_off : R.string.sound_on));
                break;
            case InputMapper.PERF: setPerfHud(!prefs.getBoolean("perf_hud", false)); break;
            default: break;
        }
    }

    private void say(String words) {
        if (!isFinishing() && !isDestroyed()) android.widget.Toast.makeText(this, words, android.widget.Toast.LENGTH_SHORT).show();
    }

    private void pushInput() {
        if (controls == null) return;
        int actions = mapper.actions | mapper.keyActions, fresh = actions & ~actionsHeld;
        actionsHeld = actions;
        for (int i = InputMapper.SAVE_STATE; i < InputMapper.SLOTS; i++) {
            int which = i;
            if ((fresh & InputMapper.ACTIONS & InputMapper.BITS[i]) != 0) controls.post(() -> shortcut(which));
        }
        int b = controls.buttons() | mapper.keyButtons, pad = easyButtons() ? easyInput() : mapper.padButtons;
        boolean minus = ((mapper.keyButtons | pad) & Native.MINUS) != 0;
        int touched = controls.buttons();
        if ((touched & ~touchedBefore) != 0 && prefs.getBoolean("touch_buzz", false)) rumbler().tap();
        touchedBefore = touched;
        boolean touch = (touched & Native.MINUS) != 0;
        if (touch != touchMinus) {
            touchMinus = touch;
            if (touch) selectPressed();
            else if (selectReleased()) controls.post(this::selectTapped);
        }
        if (minus && !minusHeld) controls.post(this::selectTapped);
        minusHeld = minus;
        boolean plus = (b & Native.PLUS) != 0;
        if (plus && !plusHeld && (controls.buttons() & Native.PLUS) != 0 && easyButtons() && !Native.canLeaveLevel()) controls.post(this::openSettings);
        else if (plus != plusHeld) startButton(plus, 0, Native.PLUS);
        plusHeld = plus;
        // − is this app's (selectTapped): never sent
        b = (b & ~Native.PLUS | pad) & ~Native.MINUS;
        float lx = pick(controls.stickX(0), mapper.lx, mapper.keyLX());
        float ly = pick(controls.stickY(0), mapper.ly, mapper.keyLY());
        float rx = pick(controls.stickX(1), mapper.rx, mapper.keyRX());
        float ry = pick(controls.stickY(1), mapper.ry, mapper.keyRY());
        if (mapper.keyLX() != 0 && mapper.keyLY() != 0) { lx *= 0.7071f; ly *= 0.7071f; }
        pointerX = mapper.rx + mapper.keyRX();
        pointerY = mapper.ry + mapper.keyRY();
        pointerDown = (b & Native.A) != 0;
        int dirs = b & (Native.UP | Native.DOWN | Native.LEFT | Native.RIGHT);
        pointerWalk = StickPointer.moves(lx, ly) || dirs != 0;
        pointer.pad = pointer.line && dirs != 0;
        if (pointer.pad) {
            pointerX = ((dirs & Native.RIGHT) != 0 ? 1 : 0) - ((dirs & Native.LEFT) != 0 ? 1 : 0);
            pointerY = ((dirs & Native.UP) != 0 ? 1 : 0) - ((dirs & Native.DOWN) != 0 ? 1 : 0);
        } else if (pointer.line && Math.hypot(lx, ly) > Math.hypot(pointerX, pointerY)) {
            pointerX = lx;
            pointerY = ly;
        }
        if ((StickPointer.moves(pointerX, pointerY) || pointer.line && pointerDown) && pointerAllowed()) runPointer();
        if (pointer.steers(pointerWalk)) {
            b &= ~dirs;
            lx = ly = 0;
        }
        Native.setPad(pointer.buttons(b), lx, ly, rx, ry);
    }

    private final StickPointer pointer = new StickPointer();
    private final android.view.Choreographer.FrameCallback pointerCallback = this::pointerFrame;
    private float pointerX, pointerY;
    private boolean pointerDown, pointerWalk, pointerRuns, fingerBelow;

    private boolean lineBelow() { return pointer.line && !padShown && drcOnOwnDisplay(); }

    private boolean pointerAllowed() { return started && resumed && (padShown || lineBelow()) && !screenRemote() && !micHint.shown() && topDialog() == null; }

    private void runPointer() {
        if (pointerRuns) return;
        pointerRuns = true;
        android.view.Choreographer.getInstance().postFrameCallback(pointerCallback);
    }

    private void cutLine(boolean on) {
        if (on == pointer.line) return;
        pointer.auto = on && controllerConnected() && !controls.controlsVisible();
        pointer.line(on, pointer.auto ? Native.cutStart() : null);
        pushInput();
        runPointer();
    }

    private void pointerFrame(long nanos) {
        boolean shown = pointer.visible, was = pointer.down;
        float x = pointer.x, y = pointer.y;
        if (pointer.line) pointer.home(fingerBelow ? null : Native.cutStart(), Native.cutLine(false), Native.cutLine(true));
        if (pointerAllowed()) pointer.step(nanos / 1000000, pointerX, pointerY, pointerDown, pointerWalk);
        else pointer.hide();
        if (pointer.down || was) Native.setDrcTouch(pointer.down, pointer.down ? pointer.x : x, pointer.down ? pointer.y : y);
        boolean there = tvShows() && putDown(), below = lineBelow();
        controls.setPointer(pointer.visible && !there && !below, pointer.down, pointer.x, pointer.y);
        tvOutput.setPointer(pointer.visible && there && !below, pointer.down, pointer.x, pointer.y);
        if (drcDisplay != null) drcDisplay.setPointer(pointer.visible && below && !fingerBelow, pointer.down, pointer.x, pointer.y);
        pointerRuns = resumed && pointer.runs();
        if (pointer.visible != shown || pointer.down != was) pushInput();
        if (pointerRuns) android.view.Choreographer.getInstance().postFrameCallback(pointerCallback);
    }

    void touchBelow(boolean down, float x, float y) {
        if (controls == null) return;
        if (down && !fingerBelow) lastInput(TOUCH);
        fingerBelow = down;
        boolean cut = cutOnTop();
        if (cut) {
            float[] start = down || !pointer.line ? null : Native.cutStart();
            pointer.put(start != null ? start : new float[] {x, y});
        }
        if (!pointerRuns) controls.setPointer(down && cut, down, x, y);
    }

    void showMenuChoice() {
        if (controls == null || tvOutput == null) return;
        float[] box = pointer.visible ? null : Native.menuChoice;
        boolean there = tvShows() && putDown(), below = !padShown && drcOnOwnDisplay();
        controls.setChoice(there || below ? null : box);
        tvOutput.setChoice(there && !below ? box : null);
        if (drcDisplay != null) drcDisplay.setChoice(below ? box : null);
    }

    ControlsView controlsView() { return controls; }

    private static float pick(float a, float b, float c) {
        float v = a;
        if (Math.abs(b) > Math.abs(v)) v = b;
        if (Math.abs(c) > Math.abs(v)) v = c;
        return v;
    }

    private static float pick(float a, float b, float c, float d) { return pick(pick(a, b, c), d, 0); }

    private Rumble rumble;
    private InputDevice lastController;

    void setRumble(boolean on) {
        prefs.edit().putBoolean("rumble", on).apply();
        rumbler().enabled = on;
        if (on) rumbler().confirm();
        else rumbler().stop();
    }

    int rumbleStrength() { return MenuRules.pick(prefs.getInt("rumble_strength", Rumble.NORMAL), 3, Rumble.NORMAL); }

    void setRumbleStrength(int which) {
        prefs.edit().putInt("rumble_strength", which).apply();
        rumbler().strength(which);
        rumbler().confirm();
    }

    Rumble rumbler() {
        if (rumble == null) {
            rumble = new Rumble(this);
            rumble.enabled = prefs.getBoolean("rumble", true);
            rumble.strength(rumbleStrength());
            rumble.setController(lastController);
        }
        return rumble;
    }

    // the input source changed: a controller (or touch, null)
    private void inputSource(InputDevice d) {
        if (d != null) usePadMap(d);  // (a page of the menu may have turned to another one)
        if (d == lastController || (d != null && lastController != null && d.getId() == lastController.getId())) return;
        if (debuggable()) Log.d(TAG, "input source: " + (d == null ? "touch" : d.getName()));
        lastController = d;
        rumbler().setController(lastController);
    }

    private void controllerUsed(InputDevice d) {
        if (d != null && InputMapper.isController(d)) {
            maybeOfferSetup(d);
            inputSource(d);
        }
        controllerUsed();
    }

    void setOnscreenMode(int mode) {
        OnscreenControls.setMode(prefs, mode);
        autoHidden = false;
        applyControlsAppearance();
    }

    private static final int TOUCH = 0, PAD = 1, KEYS = 2;
    private int lastInput;

    private void lastInput(int input) {
        if (input == lastInput) return;
        boolean keys = input == KEYS || lastInput == KEYS;
        lastInput = input;
        tellInput();
        if (keys) tellButtonMarks();
        else renewHints();
    }

    private void tellInput() { Native.inputUsed(lastInput, lastInput == KEYS ? InputMapper.keyMark(mapper.keys[8]) : ""); }

    void assignKey(int slot, int code) {
        mapper.assignKey(slot, code);
        keysChanged(mapper.keysString());
    }

    void resetKeys() {
        mapper.loadKeys("");
        keysChanged("");
    }

    private void keysChanged(String stored) {
        prefs.edit().putString("key_map", stored).apply();
        tellInput();
        tellButtonMarks();
    }

    private final java.util.ArrayDeque<Integer> wheel = new java.util.ArrayDeque<>();  // notches still to be pressed, the first one is being pressed
    private static final int NOTCHES = 3;
    private static final long NOTCH_MS = 50;

    private boolean mouse(MotionEvent e) {
        int button = InputMapper.mouseButton(e), notch = InputMapper.wheel(e);
        if (notch != 0) {
            if (!mapper.hasKey(notch)) return false;
            if (wheel.size() < NOTCHES) {
                wheel.add(notch);
                if (wheel.size() == 1) pressNotch();
            }
            return true;
        }
        if (button == 0 || !mapper.key(button, e.getActionMasked() == MotionEvent.ACTION_BUTTON_PRESS)) return false;
        lastInput(KEYS);
        pushInput();
        return true;
    }

    private void pressNotch() {
        if (wheel.isEmpty()) return;
        int code = wheel.peek();
        mapper.key(code, true);
        lastInput(KEYS);
        pushInput();
        keyHandler.postDelayed(() -> {
            mapper.key(code, false);
            pushInput();
            keyHandler.postDelayed(() -> {
                wheel.poll();
                pressNotch();
            }, NOTCH_MS);
        }, NOTCH_MS);
    }

    private boolean ownClick;  // until the button is up again

    private String[] buttonNames;  // of the pictures the game shows; null: the Wii U's own

    /** the name of what presses the Wii U's button i now: a key, the touch control if it is there, a controller's button; null: nothing */
    private String button(int i, boolean touch) {
        if (lastInput == KEYS) return mapper.keys[i] == 0 ? null : InputMapper.keyName(this, mapper.keys[i]);
        if (buttonNames == null || lastInput != PAD && touch) return new String[] {"A", "B", "X", "Y", "L", "R", "ZL", "ZR", "−", "+", "L3", "R3", "↑", "↓", "←", "→"}[i];
        return buttonNames[i].isEmpty() ? null : buttonNames[i];
    }

    private String shown(String button) { return button == null ? "—" : GameFont.sign(InputMapper.word(this, button)); }

    String leaveMark() { return shown(button(9, controls.controlsVisible())); }

    /** the controller button that selects in the menus */
    String selectMark() {
        InputDevice d = padInUse();
        return d == null ? "A" : shown(mapper.name(InputMapper.menuSelect(d)));
    }

    String talkMark() { return shown(button(0, controls.controlsVisible())); }

    private void controllerUsed() {
        lastInput(PAD);
        if (!autoHidden && OnscreenControls.mode(prefs, tv) == OnscreenControls.UNTIL_TOUCHED && controls != null && controls.controlsVisible()) {
            autoHidden = true;
            applyControlsAppearance();
        }
    }

    @Override
    public void onControlsChanged() { pushInput(); }


    private void selectTapped() { selectAction(false); }

    private void selectAction(boolean held) {
        if (PadRules.select(held) == PadRules.GAME_MENU) gameMenu();
        else openSettings();
    }

    private void gameMenu() { if (started && Native.gameMenu()) tapToGame(Native.B); }

    /** the on-screen controls' layout editor (ControlsView); the menu closes for it */
    void editControls() {
        if (controls == null) return;
        controls.setEditing(true);
        applyControlsAppearance();
    }

    void setMenuPlace(int place) {
        prefs.edit().putInt("menu_place", MenuRules.pick(place, MenuRules.PLACES, DrcMenu.DEFAULT_PLACE)).apply();
        applyControlsAppearance();
    }

    int menuPlace() { return MenuRules.pick(prefs.getInt("menu_place", DrcMenu.DEFAULT_PLACE), MenuRules.PLACES, DrcMenu.DEFAULT_PLACE); }

    // Classic and Flexible each keep their own layout; Flexible starts from the layout both shared before
    private String controlsLayoutKey() {
        return prefs.getInt("controls_style", 0) == 1 ? "controls_layout_flex" : "controls_layout";
    }

    private String controlsLayout() {
        String k = controlsLayoutKey();
        return prefs.getString(k, k.equals("controls_layout") ? "" : prefs.getString("controls_layout", ""));
    }

    @Override
    public void onLayoutEdited(String layout, float opacity) {
        prefs.edit().putString(controlsLayoutKey(), layout).putFloat("controls_opacity", opacity).apply();
        applyControlsAppearance();
    }

    @Override
    public void onOverlayMoved(float fx, float fy) {
        prefs.edit().putFloat("perf_line_x", fx).putFloat("perf_line_y", fy).apply();
    }

    // ------------------------------------------------------------------ performance overlay
    // shown or not, which values, and where (dragged; "Move" also lets it move over the controls)
    static final int[] PERF_BITS = {PerfLine.FPS, PerfLine.FRAME, PerfLine.CPU,
            PerfLine.GPU, PerfLine.TEMP_CPU, PerfLine.TEMP_GPU, PerfLine.TEMP_BAT,
            PerfLine.BATTERY, PerfLine.POWER, PerfLine.SETTINGS};
    static final int[] PERF_LABELS = {R.string.perf_fps, R.string.perf_frame, R.string.perf_cpu, R.string.perf_gpu,
            R.string.perf_temp_cpu, R.string.perf_temp_gpu, R.string.perf_temp_bat, R.string.perf_battery, R.string.perf_watts, R.string.perf_settings};

    /** the overlay's settings lines: the picture quality settings not at their default (the resolution and the driver are in ControlsView) */
    java.util.List<String> perfSettingsLines() {
        java.util.List<String> l = PerfLine.quality(Native.getOption("edge_smoothing") != 0, Native.getOption("depth_of_field") != 0,
                Native.getOption("bloom_strength"), Native.getOption("shadows"), Native.getOption("sharp_shadows") != 0, Native.getOption("aniso") != 0,
                Native.getOption("fast_shaders") != 0);
        if (SafeStart.used("fsr", prefs.getBoolean("fsr", false) ? 1 : 0) != 0) l.add("FSR 1");
        if (SafeStart.used("smaa", prefs.getBoolean("smaa", false) ? 1 : 0) != 0 && Native.getOption("edge_smoothing") != 0) l.add("SMAA");
        int sharp = SafeStart.used("sharpening", look("sharpening"));
        if (sharp > 0) l.add("Sharpened " + sharp + "%");
        for (String key : LOOKS)
            if (!key.equals("sharpening") && SafeStart.used(key, look(key)) != 100) {
                l.add("Own colors");
                break;
            }
        return l;
    }

    // "Qualcomm Adreno driver v762.24 (07/17/24)" -> "Qualcomm v762.24",
    // "turnip Mesa driver Mesa 26.3.0-devel (git-...)" -> "Turnip Mesa 26.3.0-devel"
    static String shortDriverName(String d) {
        int p = d.indexOf(" (");
        if (p > 0) d = d.substring(0, p);
        d = d.replace(" Adreno driver", "").replace("turnip Mesa driver Mesa", "Turnip Mesa").replace("Mesa driver Mesa", "Mesa");
        return d.length() > 32 ? d.substring(0, 29) + "..." : d;
    }

    // ---- used by the performance overlay page of OptionsMenu
    void setPerfHud(boolean on) {
        prefs.edit().putBoolean("perf_hud", on).apply();
        controls.setPerfHud(SafeStart.used("perf_hud", on));
    }

    void setPerfItem(int bit, boolean on) {
        int b = prefs.getInt("perf_items", PerfLine.USUAL);
        b = on ? b | bit : b & ~bit;
        prefs.edit().putInt("perf_items", b).apply();
        controls.setPerfItems(b);
    }

    boolean perfBottom() { return prefs.getInt("perf_screen", 0) == 1; }

    void setPerfScreen(int screen) {
        prefs.edit().putInt("perf_screen", screen).apply();
        controls.setPerfMoveMode(false);
    }

    // drag mode: the overlay follows the finger until a tap elsewhere
    void movePerfOverlay() {
        if (!prefs.getBoolean("perf_hud", false)) setPerfHud(true);
        controls.setPerfMoveMode(perfMovable());
    }

    boolean perfMovable() { return !(perfBottom() && drcDisplay != null && drcDisplay.perfHere()); }

    void resetPerfOverlay() {
        prefs.edit().remove("perf_line_x").remove("perf_line_y").apply();
        controls.setPerfPosition(-1, -1);
    }

    @Override
    public boolean dispatchTouchEvent(MotionEvent e) {
        if (e.getActionMasked() == MotionEvent.ACTION_DOWN) {
            awayTouch = awayHint.shown();
            setAway(false);
        }
        if (awayTouch) return true;
        if (e.getActionMasked() == MotionEvent.ACTION_DOWN) ownClick = started && mapper.ownClick(e);
        if (ownClick) return true;
        if (putDown()) return super.dispatchTouchEvent(e);
        // hidden because a controller is in use: touching the screen brings the controls back (not on the GamePad
        // view with the game elsewhere while a controller is connected: a phone in a controller clamp, its touches
        // are the GamePad screen's)
        if (autoHidden && e.getActionMasked() == MotionEvent.ACTION_DOWN && !(screenRemote() && controllerConnected()) && !onPadPlace(e)) {
            autoHidden = false;
            applyControlsAppearance();
        }
        if (e.getActionMasked() == MotionEvent.ACTION_DOWN) lastInput(TOUCH);
        if (e.getActionMasked() == MotionEvent.ACTION_DOWN && lastController != null) inputSource(null);  // playing by touch
        return super.dispatchTouchEvent(e);
    }

    @Override
    public boolean dispatchKeyEvent(KeyEvent e) {
        if (manual != null) return manual.key(e) || super.dispatchKeyEvent(e);
        if (!started && e.getAction() == KeyEvent.ACTION_DOWN) setupKeys = InputMapper.keyboard(e.getDevice()) || setupKeys && !InputMapper.isController(e.getDevice());
        if (!started) {  // the start page: a controller's A / B as in the menus; its back button does nothing (it left the app)
            boolean work = workCancel != null && workCancel.isAttachedToWindow() && workCancel.isEnabled();
            if (work && e.getAction() == KeyEvent.ACTION_DOWN && InputMapper.isController(e.getDevice())) {
                inputSource(e.getDevice());
                if (questionStands()) offerWorkSetup();
                if (ControllerSetup.active) return true;
            }
            KeyEvent k = prefs == null ? e : InputMapper.pageKey(prefs, e, work);
            if (work && k != null && k.getKeyCode() == KeyEvent.KEYCODE_BACK) {
                if (k.getAction() == KeyEvent.ACTION_UP && workBackDown) workCancel.performClick();
                workBackDown = k.getAction() == KeyEvent.ACTION_DOWN && (workBackDown || k.getRepeatCount() == 0);
                return true;
            }
            return k == null || SetupMusic.key(k) || super.dispatchKeyEvent(k);
        }
        int code = e.getKeyCode();
        boolean controller = InputMapper.isController(e.getDevice()) || KeyEvent.isGamepadButton(code);
        if (code == KeyEvent.KEYCODE_BACK && !controller && mapper.ownBack(e)) return true;
        if (code == KeyEvent.KEYCODE_BACK && !controller) {  // the menu's shortcut, in the + menu a step back instead
            if (e.getAction() == KeyEvent.ACTION_UP) onMenu();
            return true;
        }
        if (code == KeyEvent.KEYCODE_VOLUME_UP || code == KeyEvent.KEYCODE_VOLUME_DOWN || code == KeyEvent.KEYCODE_VOLUME_MUTE)
            return super.dispatchKeyEvent(e);
        if (!controller && e.getAction() == KeyEvent.ACTION_DOWN && e.getRepeatCount() == 0 && !mapper.hasKey(code) && hotkey(code)) return true;
        if (controller && e.getAction() == KeyEvent.ACTION_DOWN && InputMapper.isController(e.getDevice())) {
            inputSource(e.getDevice());
            maybeOfferSetup(e.getDevice());
        }
        if (controller && ControllerSetup.active) return true;
        boolean select = controller && (code == KeyEvent.KEYCODE_BUTTON_SELECT || code == KeyEvent.KEYCODE_BACK), easy = easyButtons();
        if (select && !easy && mapper.forGame(code)) {
            selectButton(e);
            return true;
        }
        if (controller && !easy && (mapper.bitFor(code) & Native.PLUS) != 0) {
            plusButton(e);
            return true;
        }
        if (controller && code == KeyEvent.KEYCODE_BUTTON_MODE) {  // Home / Guide, where the system passes it on
            if (e.getAction() == KeyEvent.ACTION_UP) homeButton();
            return true;
        }
        if (mapper.onKey(e)) {
            if (controller) controllerUsed(e.getDevice());
            else if (code < KeyEvent.KEYCODE_DPAD_UP || code > KeyEvent.KEYCODE_DPAD_RIGHT) lastInput(KEYS);  // (a remote has these too)
            pushInput();
            return true;
        }
        return select || super.dispatchKeyEvent(e);
    }

    private boolean workBackDown;

    private static final long HOLD_MS = 600;
    private final android.os.Handler keyHandler = new android.os.Handler(android.os.Looper.getMainLooper());
    private boolean selectDown, selectOpenedMenu;
    private final Runnable selectHeld = () -> {
        if (!selectDown) return;
        selectOpenedMenu = true;
        selectAction(true);
    };


    private boolean plusDown;
    private int plusCode, plusBits;
    private final Runnable menuOnHold = () -> {
        if (!plusDown) return;
        plusDown = false;
        startAction(true);
    };

    private void startAction(boolean held) {
        if (PadRules.start(held) == PadRules.GAME) tapToGame(plusBits);
        else openSettings();
    }

    private void plusButton(KeyEvent e) {
        controllerUsed(e.getDevice());
        int code = e.getKeyCode();
        if (e.getAction() == KeyEvent.ACTION_DOWN && e.getRepeatCount() == 0) startButton(true, code, mapper.bitFor(code));
        else if (e.getAction() == KeyEvent.ACTION_UP) startButton(false, code, 0);
    }

    private void startButton(boolean down, int code, int bits) {
        if (down && !plusDown) {
            plusDown = true;
            plusCode = code;
            plusBits = bits;
            keyHandler.postDelayed(menuOnHold, HOLD_MS);
        } else if (!down && plusDown && code == plusCode) {
            plusDown = false;
            keyHandler.removeCallbacks(menuOnHold);
            startAction(false);
        }
    }

    private void tapToGame(int bits) {
        mapper.pulse(bits, true);
        pushInput();
        keyHandler.postDelayed(() -> {
            mapper.pulse(bits, false);
            pushInput();
        }, 80);
    }

    private void keepScreenOn() {
        boolean down = faceDown != null && faceDown.down(), lying = down && !lyingLong, on = down ? lying : resumed && menusOpen == 0;
        for (android.app.Dialog d : openDialogs)
            if (d.getWindow() != null) d.getWindow().setFlags(lying ? WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON : 0, WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON);
        getWindow().setFlags(on ? WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON : 0, WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON);
        if (drcDisplay != null) drcDisplay.setKeepScreenOn(on);
        if (tvOutput != null) tvOutput.setKeepScreenOn(on);
    }

    /** Home / Guide only ever pauses: Android may leave the app with the same press, so it must not let the game go on */
    private void homeButton() {
        if (openMenu == null || !openMenu.isShowing()) onMenu();
    }

    private void selectButton(KeyEvent e) {
        controllerUsed(e.getDevice());
        if (e.getAction() == KeyEvent.ACTION_DOWN) {
            if (e.getRepeatCount() > 0) return;
            selectPressed();
        } else if (e.getAction() == KeyEvent.ACTION_UP) {
            if (selectReleased()) tapToGame(mapper.bitFor(KeyEvent.KEYCODE_BUTTON_SELECT));  // the − unless assigned otherwise
        }
    }

    private void selectPressed() {
        selectDown = true;
        selectOpenedMenu = false;
        keyHandler.removeCallbacks(selectHeld);
        keyHandler.postDelayed(selectHeld, HOLD_MS);
    }

    private boolean selectReleased() {
        // the press must have been ours: holding Select also closes the menu, and that release
        // arrives here after the menu is gone
        boolean pressedHere = selectDown;
        selectDown = false;
        keyHandler.removeCallbacks(selectHeld);
        return pressedHere && !selectOpenedMenu;
    }

    // single-key shortcuts as in the macOS build (debug builds only): N anisotropic filtering, P capture
    private boolean hotkey(int code) {
        if (!debuggable()) return false;
        switch (code) {
            case KeyEvent.KEYCODE_N: setBool("aniso", Native.getOption("aniso") == 0); return true;
            case KeyEvent.KEYCODE_P: case KeyEvent.KEYCODE_F12: Native.setOption("capture", 1); return true;
            default: return false;
        }
    }

    @Override
    public boolean dispatchGenericMotionEvent(MotionEvent e) {
        if (manual != null) return manual.motion(e) || super.dispatchGenericMotionEvent(e);
        if (!started) SetupMusic.motion(e);
        if (started && mouse(e)) return true;
        if (started && mapper.onMotion(e)) {
            if (ControllerSetup.active) mapper.reset();
            else if (mapper.motionActive) controllerUsed(e.getDevice());
            pushInput();
            return true;
        }
        return super.dispatchGenericMotionEvent(e);
    }

    @Override
    public void onWindowFocusChanged(boolean hasFocus) {
        super.onWindowFocusChanged(hasFocus);
        windowFocusMoved(hasFocus);
        if (hasFocus && notificationsPending) askNotifications();
        if (hasFocus) offerWorkSetup();
        if (hasFocus) hideSystemBars();
        else if (started) {
            mapper.reset();
            pushInput();
        }
    }

    // ------------------------------------------------------------------ lifecycle
    private boolean resumed, userLeaves;

    @Override
    protected void onUserLeaveHint() {
        super.onUserLeaveHint();
        userLeaves = true;
    }

    private boolean atFront;
    private FaceDown faceDown;
    private static final long FACE_DOWN_AWAKE_MS = 10 * 60_000;
    private boolean lyingLong;
    private final Runnable faceDownSleep = () -> {
        lyingLong = true;
        keepScreenOn();
        brightness(WindowManager.LayoutParams.BRIGHTNESS_OVERRIDE_OFF);
        faceDown.sleep();
    };

    private void brightness(float value) {
        WindowManager.LayoutParams lp = getWindow().getAttributes();
        if (lp.screenBrightness == value) return;
        lp.screenBrightness = value;
        getWindow().setAttributes(lp);
    }

    boolean faceDownOffered() {
        if (faceDown == null) faceDown = new FaceDown(this, down -> {
            keyHandler.removeCallbacks(faceDownSleep);
            lyingLong = false;
            brightness(WindowManager.LayoutParams.BRIGHTNESS_OVERRIDE_NONE);
            if (down) keyHandler.postDelayed(faceDownSleep, FACE_DOWN_AWAKE_MS);
            if (!atFront) return;
            if (down) leaveGame();
            else backToGame();
        });
        return faceDown.possible() && secondDisplay() == null;
    }

    void setFaceDown(boolean on) {
        prefs.edit().putBoolean("face_down", on).apply();
        watchFaceDown();
    }

    private void watchFaceDown() {
        boolean here = atFront && started && !tv && prefs.getBoolean("face_down", false) && secondDisplay() == null && tvDisplay() == null
                && !tvOutput.elsewhere();
        if (faceDown == null && !here) return;
        faceDownOffered();
        faceDown.run(here);
    }

    @Override
    protected void onPause() {
        super.onPause();
        atFront = false;
        markFront();
        watchFaceDown();
        leaveGame();
    }

    private void leaveGame() {
        resumed = false;
        slowHint.hide();
        keyHandler.removeCallbacks(awayCheck);
        setAway(false);
        if (started && Native.startHoldState() == 0) continued();
        keepScreenOn();
        // Android may end the app any time once it's in the background, without a word: the moment it
        // leaves is the last chance for a state (taken now while the game still runs, written after)
        if (!leaveSaved || Native.leaveStateOutcome() > STATE_SAVED) saveOnLeave();
        updateDrcDisplay();
        menuMusic();
        if (!isChangingConfigurations()) SetupMusic.stop(this, false);
        if (started) Native.setPaused(true);
        if (started && (Native.saveWriting() || Native.stateWritesPending() != 0)) WorkService.keepForLastSession(this);
        if (userLeaves || !getSystemService(android.os.PowerManager.class).isInteractive() || atFront) settingsForReturn();
        userLeaves = false;
        if (rumble != null) rumble.stop();
    }

    @Override
    protected void onStop() {
        super.onStop();
        settingsForReturn();
    }

    private void settingsForReturn() {
        if (started && menusOpen == 0 && topDialog() == null && (controls == null || !controls.editing()) && !isFinishing()) onMenu();
    }

    private boolean leaveSaved;
    private boolean sessionOver;
    private final Runnable leaveCheck = () -> {
        if (leaveSaved || hasWindowFocus()) return;
        for (android.app.Dialog d : openDialogs)
            if (d.isShowing() && d.getWindow() != null && d.getWindow().getDecorView().hasWindowFocus()) return;
        saveOnLeave();
    };

    void windowFocusMoved(boolean has) {
        keyHandler.removeCallbacks(leaveCheck);
        if (has) leaveSaved = false;
        else keyHandler.postDelayed(leaveCheck, 200);
    }

    private void saveOnLeave() {
        if (!started || sessionOver || !leaveState()) return;
        leaveSaved = true;
        WorkService.keepForLastSession(this);
        Native.saveStateOnLeave();
    }

    @Override
    protected void onResume() {
        super.onResume();
        atFront = true;
        markFront();
        backToGame();
        if (prepared) checkAndStart();
        updater.resumed();
        WorkService.Work.takeFinished(this);
        watchFaceDown();
    }

    private void backToGame() {
        resumed = true;
        if (pointer.runs()) runPointer();
        leaveSaved = false;
        keyHandler.postDelayed(awayCheck, AWAY_RESUME_MS);
        menuPace();
        updateDrcDisplay();
        keepScreenOn();
        menuMusic();
        setupMusicGoesOn();
        if (started && !switching) Native.setPaused(false);
        hideSystemBars();
        Runnable waiting = onceInFront;
        onceInFront = null;
        if (waiting != null) waiting.run();
    }

    @Override
    protected void onDestroy() {
        if (prefs != null) prefs.unregisterOnSharedPreferenceChangeListener(profileWatch);
        saveWait.removeCallbacksAndMessages(null);
        cancelMenuWaits();
        frontHandler.removeCallbacks(frontPoll);
        for (android.app.Dialog d : new ArrayList<>(openDialogs)) if (openedHere(d)) d.dismiss();
        if (manual != null) manual.close();
        if (heldUnseen) releaseMenuPause();
        if (drcDisplay != null) drcDisplay.release();
        if (tvOutput != null) tvOutput.release();
        android.view.Choreographer.getInstance().removeFrameCallback(pointerCallback);
        getSystemService(android.hardware.input.InputManager.class).unregisterInputDeviceListener(padWatch);
        if (instance == this) {
            MenuSounds.release();
            MenuMusic.play(this, false);
            instance = null;
        }
        super.onDestroy();
    }

    // ------------------------------------------------------------------ menu
    /** Auto save states: every `minutes` of play into the two auto slots, 0 off. */
    void setAutoState(int minutes) {
        SafeStart.option("auto_state", minutes);
        prefs.edit().putInt("auto_state", minutes).apply();
    }

    // ---- controller buttons (OptionsMenu's Controller buttons page)
    InputMapper inputMapper() { return mapper; }

    void assignButton(int wiiuIndex, int code) {
        mapper.assign(wiiuIndex, code);
        savePadMap();
    }

    // Each controller keeps its own assignment (pad_map@<InputDevice descriptor>, its name at pad_name@...); one
    // without starts from pad_map (the one assignment of the builds before, else the default), as does editing with
    // no controller connected. The map in use is the controller's last used, else the first connected one's.
    private String padKey;  // the descriptor of the controller whose map is in use; null: pad_map

    private void loadButtonMap() {
        mapper.loadMap(padKey == null ? prefs.getString("pad_map", "") : prefs.getString("pad_map@" + padKey, mapper.thorLetters ? "" : prefs.getString("pad_map", "")));
        mapper.loadKeys(prefs.getString("key_map", ""));
        mapper.loadSticks(prefs.getString(padKey == null ? "pad_sticks" : "pad_sticks@" + padKey, prefs.getString("pad_sticks", "")));
        tellButtonMarks();
    }

    int buttonPictures() { return MenuRules.pick(prefs.getInt("button_pictures", 0), InputMapper.PICTURES, 0); }

    private void tellButtonMarks() {
        InputDevice d = padInUse();
        int chosen = buttonPictures();
        buttonNames = chosen != 0 ? mapper.marks(chosen - 1, easyButtons()) : d != null ? mapper.marks(d, easyButtons()) : null;
        if (chosen == 0 && lastInput == KEYS) {
            StringBuilder marks = new StringBuilder();
            for (int i = 0; i < InputMapper.WIIU.length; i++) marks.append(i == 0 ? "" : ",").append(InputMapper.keyMark(mapper.keys[i]).replace(",", ""));
            Native.setButtonMarks(marks.toString(), InputMapper.KEYBOARD);
        }
        else Native.setButtonMarks(buttonNames == null ? "" : String.join(",", buttonNames), chosen != 0 ? chosen - 1 : InputMapper.style(d));
        renewHints();
    }

    void setButtonPictures(int which) {
        prefs.edit().putInt("button_pictures", which).apply();
        tellButtonMarks();
    }

    void setEasyButtons(boolean on) {
        prefs.edit().putBoolean("easy_buttons", on).apply();
        Native.setOption("easy_buttons", on ? 1 : 0);
        tellButtonMarks();
    }

    /** the assignment of controller d (null: none connected) in use */
    void usePadMap(InputDevice d) {
        mapper.mapUser = d != null ? d.getId() : -1;
        String key = d != null ? d.getDescriptor() : null;
        if (java.util.Objects.equals(key, padKey)) return;
        padKey = key;
        mapper.setDevice(d);
        loadButtonMap();
        if (key != null && !java.util.Objects.equals(d.getName(), prefs.getString("pad_name@" + key, null))) prefs.edit().putString("pad_name@" + key, d.getName()).apply();
        pushInput();
    }

    /** the controller whose assignment is in use (its name for the Controller buttons page); null: none */
    String padName() { return padKey == null ? null : prefs.getString("pad_name@" + padKey, null); }

    void savePadMap() {
        prefs.edit().putString(padKey == null ? "pad_map" : "pad_map@" + padKey, mapper.mapString()).apply();
        tellButtonMarks();
    }

    void setStick(int which, int percent) {
        mapper.sticks[which] = percent;
        prefs.edit().putString(padKey == null ? "pad_sticks" : "pad_sticks@" + padKey, mapper.sticksString()).apply();
    }

    void resetButtons() {
        prefs.edit().remove(padKey == null ? "pad_map" : "pad_map@" + padKey).apply();
        loadButtonMap();
        if (mapper.isDefaultMap()) return;
        mapper.loadMap("");
        savePadMap();
    }

    void applyPadPreset(boolean letters) {
        mapper.setFace(letters);
        savePadMap();
        pushInput();
    }

    // a controller used for the first time (by its descriptor; pad_asked@... once set up or declined): the setup is
    // offered once per app start, in play or on the game's screens, not over the menu or another dialog
    private static final java.util.Set<String> setupOffered = new java.util.HashSet<>();

    private void maybeOfferSetup(InputDevice d) {
        if (!started && !workGoesOn() && !questionStands() || ControllerSetup.active || !hasWindowFocus()) return;
        String k = d.getDescriptor();
        if (prefs.getBoolean("pad_asked@" + k, false) || !setupOffered.add(k)) return;
        mapper.reset();
        pushInput();
        new ControllerSetup(this, d, null).offer();
    }

    private TextView workSetup;

    private boolean workGoesOn() {
        return !started && workSetup != null && workSetup.isAttachedToWindow() && WorkService.Work.running() != 0 && !WorkService.Work.stopping();
    }

    private View questionMain;

    private boolean questionStands() { return !started && updater.page != null && workCancel != null && workCancel.isAttachedToWindow(); }

    private void showWorkSetup() {
        boolean show = workGoesOn() && controllerConnected(), was = workSetup != null && workSetup.getVisibility() == View.VISIBLE;
        if (show != was) {
            boolean focused = workSetup.isFocused();
            workSetup.setVisibility(show ? View.VISIBLE : View.GONE);
            if (show) workSetup.requestFocus();
            else if (focused) workCancel.requestFocus();
        }
        offerWorkSetup();
    }

    private void offerWorkSetup() {
        InputDevice d = !workGoesOn() && !questionStands() || notificationsPending || notificationsOpen || topDialog() != null ? null : lastController != null ? lastController : firstController();
        if (d != null) maybeOfferSetup(d);
    }

    /** Controls > Set up controller: the controller in use, else the first connected; false: none */
    boolean startControllerSetup(Runnable done) {
        InputDevice d = lastController != null ? lastController : firstController();
        if (d == null) return false;
        new ControllerSetup(this, d, done).start();
        return true;
    }

    void setBool(String key, boolean v) {
        SafeStart.option(key, v ? 1 : 0);
        prefs.edit().putBoolean(key, v).apply();
    }

    private OptionsMenu openMenu;

    void onMenu() {
        if (openMenu != null && openMenu.isShowing()) {
            openMenu.getWindow().setWindowAnimations(0);
            openMenu.closeToGame();
            return;
        }
        if (slowHint.shown() && slowNamed) {
            followSlowHint();
            return;
        }
        slowHint.hide();
        if (menuWaiting) return;
        menuWaiting = true;
        menuWait = afterGameSave(() -> {
            menuWaiting = false;
            menuWait = null;
            if (!isFinishing() && !isDestroyed() && (openMenu == null || !openMenu.isShowing())) showMenu(new OptionsMenu(this));
        });
    }

    private boolean menuWaiting;
    private Runnable menuWait;
    private final android.os.Handler saveWait = new android.os.Handler(android.os.Looper.getMainLooper());

    private void cancelMenuWaits() {
        if (menuWait != null) saveWait.removeCallbacks(menuWait);
        menuWait = null;
        menuWaiting = false;
    }

    Runnable afterGameSave(Runnable then) {
        if (!Native.saveWriting()) {
            then.run();
            return null;
        }
        final long until = android.os.SystemClock.uptimeMillis() + 15000;
        Runnable poll = new Runnable() {
            @Override
            public void run() {
                if (Native.saveWriting() && android.os.SystemClock.uptimeMillis() < until) saveWait.postDelayed(this, 100);
                else then.run();
            }
        };
        saveWait.postDelayed(poll, 100);
        return poll;
    }

    private int menusOpen, menusPausing;

    boolean inFront() { return resumed; }

    boolean menuOpen() { return menusOpen > 0; }

    void menuShown(boolean open) { menuShown(open, true); }

    void menuShown(boolean open, boolean pause) {
        menusOpen += open ? 1 : -1;
        menuPace();
        if (pause) menusPausing += open ? 1 : -1;
        sendMenuPause();
        if (drcDisplay != null) drcDisplay.menuChanged();
        keepScreenOn();
        menuMusic();
        keyHandler.removeCallbacks(giveBackMemory);
        if (menusOpen == 0) keyHandler.postDelayed(giveBackMemory, 1000);
    }

    private final Runnable giveBackMemory = () -> {
        if (GraphicsPresets.ramMb(this) >= LOW_MEMORY_MB) return;
        OptionsMenu.forgetPictures();
        GameFont.forgetLabels();
        new Thread(() -> {
            for (int i = 0; i < 2; i++) {
                Runtime.getRuntime().gc();
                Runtime.getRuntime().runFinalization();
            }
            runOnUiThread(() -> getWindow().getDecorView().invalidate());
            Native.setOption("trim_heap", 1);
        }, "give-back-memory").start();
    };

    private void sendMenuPause() { if (!replaced()) Native.setMenuPause(menusPausing > 0); }

    void holdMenuPause() {
        menusPausing++;
        sendMenuPause();
    }

    void releaseMenuPause() {
        if (menusPausing > 0) menusPausing--;
        sendMenuPause();
    }

    void menuClosing() {
        if (drcDisplay != null) drcDisplay.menuClosing();
    }

    void menuMusic() {
        MenuMusic.play(this, menusOpen > 0 && resumed);
    }

    boolean canGoToWorldMap() { return oneDisplay && started && Native.canLeaveLevel(); }

    void goToWorldMap() {
        if (openMenu == null) return;
        worldMapWanted = true;
        openMenu.closeToGame();
    }

    private boolean worldMapWanted;

    private void showMenu(OptionsMenu m) {
        m.setOnDismissListener(x -> {
            if (openMenu != m) return;
            openMenu = null;
            if (worldMapWanted) keyHandler.postDelayed(() -> tapToGame(Native.PLUS), 100);
            worldMapWanted = false;
        });
        openMenu = m;
        m.show();
    }

    void menuAgain(OptionsMenu m) {
        if (openMenu != m || !m.isShowing() || isFinishing() || isDestroyed()) return;
        showMenu(new OptionsMenu(this).inPlaceOf(m));
    }

    // ---- actions of the in-game menu (OptionsMenu)
    static final float[] CONTROL_SIZES = {0.75f, 0.9f, 1f, 1.15f, 1.3f};

    // render targets switch to the new size as the game next draws into them
    void setResolution(int i) {
        if (RES_SCALES[i].equals(prefs.getString("res_scale", "auto"))) return;
        prefs.edit().putString("res_scale", RES_SCALES[i]).commit();
        SafeStart.option("res_scale", scalePercent(RES_SCALES[i]));
        updateBufferSize();
        controls.resetPerfAverage();
    }

    private int renderLines() { return 720 * SafeStart.used("res_scale", scalePercent(prefs.getString("res_scale", "auto"))) / 100; }

    private float outputScale() {
        int lines = renderLines();
        return lines == 0 || surfaceW <= 0 || surfaceH <= 0 ? 1 : lines / Math.min(surfaceH, surfaceW * 9 / 16f);
    }

    private int output(int size) { return scaled(size, outputScale()); }

    private static int scaled(int size, float k) { return k >= 1 ? size : Math.round(size * k / 2) * 2; }

    void setDrcResolution(int i) {
        if (RES_SCALES[i].equals(prefs.getString("res_scale_drc", "auto"))) return;
        prefs.edit().putString("res_scale_drc", RES_SCALES[i]).commit();
        SafeStart.option("res_scale_drc", scalePercent(RES_SCALES[i]));
        controls.resetPerfAverage();
    }

    static int scalePercent(String scale) {
        return "auto".equals(scale) ? 0 : Math.round(Float.parseFloat(scale) * 100);
    }

    // dynamic resolution's lowest scale in percent (540 lines; 0 = off): the Rendering resolution is its upper limit
    static final int DYN_RES_MIN = 75;

    void setDynRes(boolean on) {
        prefs.edit().putInt("dyn_res_min", on ? DYN_RES_MIN : 0).apply();
        SafeStart.option("dyn_res_min", on ? DYN_RES_MIN : 0);
        controls.resetPerfAverage();
    }


    private final SharedPreferences.OnSharedPreferenceChangeListener profileWatch = Profiles::watch;

    static final String[] LOOKS = {"sharpening", "saturation", "brightness", "contrast", "gamma"};

    int look(String key) { return prefs.getInt(key, (int) SafeStart.STOCK.get(key)); }

    void setLook(String key, int pct) {
        prefs.edit().putInt(key, pct).apply();
        SafeStart.option(key, pct);
    }

    void setBloom(int pct) {
        prefs.edit().putInt("bloom_strength", pct).apply();
        SafeStart.option("bloom_strength", pct);
    }

    void setCheatNumber(String name, int value) {
        prefs.edit().putInt(name, value).apply();
        SafeStart.option(name, value);
    }

    void setShadows(int i) {
        prefs.edit().putInt("shadows", i).apply();
        SafeStart.option("shadows", i);
    }

    void setTvAspect(int i) {
        i = MenuRules.pick(i, 4, 0);
        prefs.edit().putInt("tv_aspect", i).apply();
        updateLayout();
    }

    // a TV box with little memory (Tegra X1, 3 GB) at 4K: the game's swapchain and the options' window
    // buffers at 3840x2160 cost ~250 MB more than at 1080p, and opening the options (+145 MB at once) got
    // the game killed (user 2026-11-02). While the app is in front the display runs a 1080p mode (same
    // refresh rate if there is one); the TV enlarges it, and Android goes back to its own mode on leaving.
    private void displayMode1080() {
        android.view.Display d = getWindowManager().getDefaultDisplay();
        android.view.Display.Mode cur = d.getMode(), best = null;
        if (Math.min(cur.getPhysicalWidth(), cur.getPhysicalHeight()) <= 1080) return;
        for (android.view.Display.Mode m : d.getSupportedModes()) {
            if (Math.min(m.getPhysicalWidth(), m.getPhysicalHeight()) > 1080) continue;
            // the same shape as the display's own mode (a 4K TV also lists 2560x1080 ultrawide)
            float shape = (float) m.getPhysicalWidth() / m.getPhysicalHeight(), curShape = (float) cur.getPhysicalWidth() / cur.getPhysicalHeight();
            if (Math.abs(shape - curShape) > 0.02f * curShape) continue;
            if (best == null) {
                best = m;
                continue;
            }
            boolean sameHz = Math.abs(m.getRefreshRate() - cur.getRefreshRate()) < 0.5f;
            boolean bestSameHz = Math.abs(best.getRefreshRate() - cur.getRefreshRate()) < 0.5f;
            long px = (long) m.getPhysicalWidth() * m.getPhysicalHeight(), bestPx = (long) best.getPhysicalWidth() * best.getPhysicalHeight();
            if ((sameHz && !bestSameHz) || (sameHz == bestSameHz && (px > bestPx || (px == bestPx && m.getRefreshRate() > best.getRefreshRate()))))
                best = m;
        }
        if (best == null) return;
        android.view.WindowManager.LayoutParams lp = getWindow().getAttributes();
        lp.preferredDisplayModeId = best.getModeId();
        ownMode = best;
        getWindow().setAttributes(lp);
        Log.i(TAG, "little memory: display mode " + best.getPhysicalWidth() + "x" + best.getPhysicalHeight() + " " + best.getRefreshRate()
                + " Hz instead of " + cur.getPhysicalWidth() + "x" + cur.getPhysicalHeight());
    }

    private static int[][] modes(android.view.Display d) {
        android.view.Display.Mode[] modes = d.getSupportedModes();
        int[][] m = new int[modes.length][4];
        for (int i = 0; i < modes.length; i++) {
            m[i][0] = modes[i].getModeId();
            m[i][1] = modes[i].getPhysicalWidth();
            m[i][2] = modes[i].getPhysicalHeight();
            m[i][3] = Math.round(modes[i].getRefreshRate());
        }
        return m;
    }

    private android.view.Display.Mode ownMode;

    void preferDisplayMode() { preferDisplayMode(FrameRate.displayMode(runRate(displayHz(), displayRates()), started && (!screenRemote() || tvShows()))); }

    void preferDisplayMode(int hz) {
        android.view.Display d = getDisplay();
        if (d == null) return;
        int[][] m = modes(d);
        android.view.Display.Mode cur = ownMode != null ? ownMode : d.getMode();
        int id = DisplayModeChoice.pick(m, cur.getPhysicalWidth(), cur.getPhysicalHeight(), hz);
        if (id == 0 && ownMode != null) id = ownMode.getModeId();
        android.view.WindowManager.LayoutParams lp = getWindow().getAttributes();
        if (lp.preferredDisplayModeId == id) return;
        lp.preferredDisplayModeId = id;
        getWindow().setAttributes(lp);
        Log.i(TAG, "display mode asked for: " + (id == 0 ? "the display's own" : id + " (" + hz + " fps)"));
    }

    /** the surface buffer's size (see bufW) */
    void updateBufferSize() {
        if (surface == null || surfaceW <= 0 || surfaceH <= 0) return;
        float k = outputScale();
        String test = null;
        try {
            test = Os.getenv("PAINTSPLASH_SURFACE_SCALE");
        } catch (Exception ignored) {
        }
        if (test != null) {
            try {
                k = Float.parseFloat(test);
            } catch (NumberFormatException ignored) {
            }
        }
        // little memory: the game's picture at most 1080 lines (the screen enlarges it)
        if (test == null && GraphicsPresets.ramMb(this) < VERY_LOW_MEMORY_MB) k = Math.min(k, 1080f / Math.min(surfaceW, surfaceH));
        k = Math.max(0.25f, Math.min(1f, k));
        int w = k >= 1 ? 0 : scaled(surfaceW, k), h = k >= 1 ? 0 : scaled(surfaceH, k);
        if (w == bufW && h == bufH) return;
        bufW = w;
        bufH = h;
        SurfaceHolder holder = surface.getHolder();
        if (k >= 1) holder.setSizeFromLayout();
        else holder.setFixedSize(w, h);
        Log.i(TAG, "display resolution: buffer " + (k >= 1 ? "full" : w + "x" + h)
                + " for " + surfaceW + "x" + surfaceH);
    }

    void askClearShaders() {
        new GameDialog(this).title(R.string.opt_shaders).message(R.string.clear_shaders_text)
                .button(R.string.opt_cancel, null)
                .button(R.string.clear_shaders_restart, () -> restartApp(true)).destructive().show();
    }

    // with "Continue where I left off" the last session is saved first (as onPause would, which
    // never runs here) and the app waits until the file is written (seconds: it is written gently)
    void quitApp() {
        continued();
        if (started && !sessionOver && leaveState()) Native.saveStateOnLeave();
        whenWritten(R.string.opt_quit, this::exitNow);
    }

    private GameDialog savingBox;

    private void whenWritten(int title, Runnable then) {
        if (Native.stateWritesPending() == 0 && !Native.saveWriting()) {
            then.run();
            return;
        }
        savingBox = new GameDialog(this).title(title).message(R.string.quit_saving).cancelable(false);
        savingBox.show();
        final long until = android.os.SystemClock.uptimeMillis() + 60000;
        final android.os.Handler h = new android.os.Handler(android.os.Looper.getMainLooper());
        h.postDelayed(new Runnable() {
            @Override
            public void run() {
                if ((Native.stateWritesPending() != 0 || Native.saveWriting()) && android.os.SystemClock.uptimeMillis() < until) h.postDelayed(this, 200);
                else then.run();
            }
        }, 200);
    }

    private void exitNow() {
        FrontMark.put(this, prefs, false);
        finishAndRemoveTask();
        System.exit(0);
    }

    // ------------------------------------------------------------------ resolution
    static final String[] RES_SCALES = {"auto", "0.5", "0.75", "1", "1.5", "2", "3", "4"};

    int pictureLines(boolean gamePad) {
        android.view.Display second = !gamePad || pictures == null ? null : pictures.padOn == Pictures.SECOND ? secondDisplay() : pictures.padOn == Pictures.TV ? tvDisplay() : null;
        boolean there = second != null;
        android.view.Display.Mode m = (there ? second : !gamePad && gameOnTv() ? tvOutput.display() : getWindowManager().getDefaultDisplay()).getMode();
        int w = Math.max(m.getPhysicalWidth(), m.getPhysicalHeight()), h = Math.min(m.getPhysicalWidth(), m.getPhysicalHeight());
        if (gamePad && pictures != null && pictures.padOn == Pictures.BELOW) return h - Pictures.gameLines(w, h);
        int aspect = gamePad ? 0 : prefs.getInt("tv_aspect", 0);
        if (aspect == TV_TALLER) return Math.min(h, w * 10 / 16);
        boolean whole = gamePad ? there && drcShape() == DrcShape.STRETCH : aspect != 0;
        return whole ? h : Math.min(h, w * 9 / 16);
    }

    String resolutionLabel(String scale, int guestH) {
        if ("auto".equals(scale)) return getString(R.string.res_auto);
        float f;
        try {
            f = Float.parseFloat(scale);
        } catch (NumberFormatException e) {
            f = 1;
        }
        String view = Math.round(guestH * f) + "p";
        return f == 1 ? getString(R.string.res_original, view) : view;
    }

    // ------------------------------------------------------------------ save states
    // 5 slots (runtime/src/savestate.cpp): the whole running game, kept in files/states
    void saveState(int slot) {
        final GameDialog saving = new GameDialog(this).title(slotLabel(slot)).message(R.string.state_saving).cancelable(false);
        saving.show();
        whenStateDone(700, 30000, () -> Native.saveState(slot), r -> {
            if (isFinishing() || isDestroyed()) return;
            boolean saved = r[2] == 1;
            GameDialog done = new GameDialog(this).message(stateResult(slot, r[2])).button(R.string.opt_ok, null);
            if (saved) done.title(slotLabel(slot));
            done.show();
            saving.dismiss();
        });
    }

    private static final int[] STATE_RESULTS = {R.string.state_saved, R.string.state_loaded, R.string.state_no_memory, R.string.state_not_saved,
            R.string.state_not_written, R.string.state_not_loaded, R.string.why_no_memory, R.string.why_busy, R.string.why_not_written};

    String stateResult(int slot, int result) { return getString(STATE_RESULTS[result - 1], slotLabel(slot)); }

    String slotLabel(int slot) {
        return slot == BEFORE_SLOT ? getString(R.string.opt_before_slot) : slot == QUICK_SLOT ? getString(R.string.opt_quick_slot) : slot == LAST_SLOT ? getString(R.string.opt_last_slot) : slot > 5 ? getString(R.string.opt_auto_slot, slot - 5) : getString(R.string.opt_slot, slot);
    }

    // the save or load happens at the next frame boundary: show its result when it's there
    void loadState(int slot) { loadState(slot, false); }

    private void loadState(int slot, boolean keepMoment) {
        whenStateDone(0, 15000, () -> Native.loadState(slot, keepMoment), r -> {
            if (r[2] >= STATE_UNKEPT) loadUnkept(r[1], r[2]);
            else if (r[2] != 0) android.widget.Toast.makeText(this, stateResult(r[1], r[2]), android.widget.Toast.LENGTH_SHORT).show();
        });
    }

    private GameDialog unkept;

    private void loadUnkept(int slot, int result) {
        if (isFinishing() || isDestroyed() || unkept != null && unkept.isShowing()) return;
        GameDialog d = new GameDialog(this).title(R.string.act_load_state).message(getString(R.string.state_not_kept, stateResult(slot, result)))
                .button(R.string.opt_cancel, null).button(R.string.load_anyway, () -> loadState(slot)).destructive();
        holdMenuPause();
        d.setOnDismissListener(x -> releaseMenuPause());
        d.show();
        unkept = d;
    }

    private static final int STATE_SAVED = 1, STATE_NOT_SAVED = 4, STATE_NOT_WRITTEN = 5, STATE_UNKEPT = 7;

    private void whenStateDone(long atLeast, long atMost, Runnable start, java.util.function.Consumer<int[]> then) {
        final int before = Native.saveStateResult()[0];
        final long begun = android.os.SystemClock.uptimeMillis();
        start.run();
        final android.os.Handler h = new android.os.Handler(android.os.Looper.getMainLooper());
        h.postDelayed(new Runnable() {
            @Override
            public void run() {
                int[] r = Native.saveStateResult();
                long passed = android.os.SystemClock.uptimeMillis() - begun;
                if (r[0] == before ? passed < atMost : passed < atLeast) h.postDelayed(this, 200);
                else then.accept(r[0] != before ? r : new int[] {before, 0, atLeast > 0 ? STATE_NOT_SAVED : 0});
            }
        }, 200);
    }

    void pickArchiveFiles() {
        Intent i = new Intent(Intent.ACTION_OPEN_DOCUMENT);
        i.addCategory(Intent.CATEGORY_OPENABLE);
        i.setType("*/*");
        i.putExtra(Intent.EXTRA_ALLOW_MULTIPLE, true);
        startPicker(inDownload(i), PICK_ARCHIVE_FILES);
    }

    private static Intent inDownload(Intent i) {
        return i.putExtra(android.provider.DocumentsContract.EXTRA_INITIAL_URI,
                android.provider.DocumentsContract.buildDocumentUri("com.android.externalstorage.documents", "primary:" + android.os.Environment.DIRECTORY_DOWNLOADS));
    }

    boolean hasTreePicker() { return opens(this, new Intent(Intent.ACTION_OPEN_DOCUMENT_TREE)); }

    private void pickArchiveFolder() { startPicker(inDownload(new Intent(Intent.ACTION_OPEN_DOCUMENT_TREE)), PICK_ARCHIVE_FOLDER); }

    private void extractFromFolder(android.net.Uri tree) {
        new Thread(() -> {
            List<String[]> files = new ArrayList<>(); String err = null;
            try { String[] f = findWua(tree, android.provider.DocumentsContract.getTreeDocumentId(tree), 0); if (f != null) files.add(f); } catch (RuntimeException e) { err = String.valueOf(e.getMessage()); }
            final String msg = err; runOnUiThread(() -> { if (isFinishing() || isDestroyed()) return; if (msg != null) showProblem(R.string.setup_extract, msg); else extractFrom(files); });
        }, "folder").start();
    }

    private String[] findWua(android.net.Uri tree, String id, int depth) {
        if (depth > 64) return null;
        try (android.database.Cursor c = getContentResolver().query(android.provider.DocumentsContract.buildChildDocumentsUriUsingTree(tree, id), new String[] {android.provider.DocumentsContract.Document.COLUMN_DOCUMENT_ID, android.provider.DocumentsContract.Document.COLUMN_DISPLAY_NAME, android.provider.DocumentsContract.Document.COLUMN_MIME_TYPE}, null, null, null)) {
            while (c != null && c.moveToNext()) {
                String child = c.getString(0), name = c.getString(1);
                if (child == null || name == null) continue;
                String[] f = android.provider.DocumentsContract.Document.MIME_TYPE_DIR.equals(c.getString(2)) ? findWua(tree, child, depth + 1)
                        : name.toLowerCase(java.util.Locale.ROOT).endsWith(".wua") ? new String[] {name, android.provider.DocumentsContract.buildDocumentUriUsingTree(tree, child).toString()} : null;
                if (f != null) return f;
            }
        }
        return null;
    }

    // the files the user picked (instead of a folder)
    private void startExtraction(List<android.net.Uri> uris) {
        List<String[]> files = new ArrayList<>();
        for (android.net.Uri u : uris)
            if ("file".equals(u.getScheme())) files.add(new String[] {u.getLastPathSegment(), u.toString()});
            else try (android.database.Cursor c = getContentResolver().query(u, new String[] {android.provider.OpenableColumns.DISPLAY_NAME}, null, null, null)) {
                if (c != null && c.moveToFirst() && c.getString(0) != null) files.add(new String[] {c.getString(0), u.toString()});
            }
        extractFrom(files);
    }

    private static List<String[]> extractFiles;
    private static long extractSpace;

    private boolean extractSpaceShort() {
        long free = new android.os.StatFs(unpackingDir().getAbsolutePath()).getAvailableBytes();
        if (extractFiles == null || free >= extractSpace) return false;
        List<String[]> files = extractFiles;
        new GameDialog(this).title(R.string.space_title).message(spaceText(extractSpace, free)).cancelable(false)
                .button(R.string.opt_cancel, null)
                .button(R.string.compile_continue, () -> extractFrom(files)).show();
        return true;
    }

    private void extractFrom(List<String[]> files) {
        android.content.ContentResolver cr = getContentResolver();
        android.net.Uri archive = null;
        for (String[] f : files) {
            String lower = f[0].toLowerCase(java.util.Locale.ROOT);
            if (lower.endsWith(".wua") && archive == null) archive = android.net.Uri.parse(f[1]);
        }
        if (archive == null) {
            showProblem(R.string.setup_extract, getString(R.string.extract_missing, "✗"));
            return;
        }
        int fd;
        try {
            android.os.ParcelFileDescriptor pfd = cr.openFileDescriptor(archive, "r");
            if (pfd == null) throw new IOException("cannot open the archive");
            fd = pfd.detachFd();
        } catch (IOException | SecurityException e) {
            Log.w(TAG, "archive", e);
            showProblem(R.string.setup_extract, getString(R.string.setup_extract_bad));
            return;
        }
        extractFiles = files;
        extractSpace = Native.archiveSpace(fd) + SETUP_SPACE;
        if (extractSpaceShort()) {
            try {
                android.os.ParcelFileDescriptor.adoptFd(fd).close();
            } catch (IOException ignored) {
            }
            return;
        }
        runExtraction(fd);
    }

    private void useUnpacked(File game) {
        if (!game.equals(Folders.game(baseDir())) && Folders.use(this, Folders.GAME, game)) Folders.load(this);
    }

    private void runExtraction(int fd) {
        File base = unpackingDir(), work = new File(base, "game-extracting"), game = Folders.in(Folders.GAME, base);
        File keep = new File(base, "game-before-extract");
        askNotifications();
        boolean ok = WorkService.Work.start(this, WorkService.Work.EXTRACT, () -> {
            String err = !game.exists() && keep.exists() && !keep.renameTo(game) ? "cannot restore the previous game folder" : null;
            Backup.deleteTree(work);
            if (err != null) { try { android.os.ParcelFileDescriptor.adoptFd(fd).close(); } catch (IOException ignored) {} return err; }
            SetupArt.Import art = new SetupArt.Import(this);
            err = Native.extractArchive(fd, work.getAbsolutePath(), art.dir(), SetupArt.files(), art::ready, codeDir().getAbsolutePath());
            if (err == null && hasGameFiles()) err = Native.checkGame(work.getAbsolutePath());
            if (err == null && GameCheck.keepPresent(work, game)) {
                art.discard();
                Backup.deleteTree(work);
                useUnpacked(game);
                return null;
            }
            if (err == null) {
                boolean hadGame = false;
                if (game.exists()) { Backup.deleteTree(keep); hadGame = game.renameTo(keep); }
                if (!work.renameTo(game)) {
                    err = "cannot move the extracted files into place";
                    if (hadGame) keep.renameTo(game);
                    Backup.deleteTree(work);
                } else if (hadGame) Backup.deleteTree(keep);
            } else {
                Backup.deleteTree(work);
            }
            if (err != null) Native.compileCancel();
            if (err == null) {
                useUnpacked(game);
                art.finish(game.getPath());
                MenuBackground.make(getFilesDir(), game.getPath(), menuCard());
            } else {
                art.discard();
            }
            return err;
        });
        if (ok) showWorkScreen(WorkService.Work.EXTRACT);
        else try { android.os.ParcelFileDescriptor.adoptFd(fd).close(); } catch (IOException ignored) {}
    }

    // ------------------------------------------------------------------ extraction and compile screens
    // The work runs in WorkService.Work (with a notification, so it continues in the background);
    // this screen shows its progress, also when the app is opened again while it runs.
    void setupArtReady() {
        boolean fade = !SetupArt.soon();
        if (drcDisplay != null) drcDisplay.setupArt(fade);
        boolean work = WorkService.Work.running() != 0;
        if (started || !work && updater.page == null || work && (workCancel == null || !workCancel.isAttachedToWindow())) return;
        android.view.ViewGroup window = findViewById(android.R.id.content);
        View before = window.getChildAt(0);
        boolean stop = work && workCancel.isFocused(), setup = work && workSetup != null && workSetup.isFocused();
        java.util.function.Consumer<View> show = !fade ? this::setContentView : page -> {
            window.addView(page);
            page.requestApplyInsets();
            SetupArt.fadeIn(page, () -> window.removeView(before));
        };
        if (work) showWorkScreen(WorkService.Work.running(), show);
        else updater.page.accept(show);
        if (stop || setup) workCancel.post((stop ? workCancel : workSetup)::requestFocus);
        for (android.app.Dialog d : openDialogs) if (d instanceof GameDialog) ((GameDialog) d).lookArrived(fade);
    }

    void showWorkScreen(int kind) { showWorkScreen(kind, this::setContentView); }

    private void showWorkScreen(int kind, java.util.function.Consumer<View> show) {
        boolean extract = kind == WorkService.Work.EXTRACT, copy = kind == WorkService.Work.COPY, update = kind == WorkService.Work.UPDATE;
        SetupArt.Look look = SetupArt.look();
        LinearLayout box = new LinearLayout(this);
        box.setOrientation(LinearLayout.VERTICAL);
        TextView t = cardText();
        t.setText(update ? updater.runningTitle() : getString(extract ? R.string.extract_running : copy ? R.string.folder_copying : R.string.compile_running));
        TextView detail = look == null ? cardText() : SetupPage.text(this);
        PaintProgressBar bar = new PaintProgressBar(this);
        bar.setMax(1000);
        Runnable stop = () -> {
            WorkService.Work.markCancelled();
            if (extract) Native.extractCancel();
            else if (copy) Native.folderStop();
            else if (update) Updater.stop(this);
            else Native.compileCancel();
            showStopping();
        };
        GameUi.OutlinedText cancel = GameUi.barButton(this, getString(update ? R.string.update_play : android.R.string.cancel), v -> {
            if (update) stop.run();
            else askStopWork(kind, stop);
        });
        workCancel = cancel;
        GameUi.OutlinedText pad = GameUi.barButton(this, getString(R.string.cs_title), v -> startControllerSetup(null));
        pad.setFocusedByDefault(true);
        pad.setVisibility(!copy && !update && !WorkService.Work.stopping() && controllerConnected() ? View.VISIBLE : View.GONE);
        workSetup = copy || update ? null : pad;
        View screen;
        if (look == null) {
            box.addView(statusLine(t, detail));
            if (update) {
                TextView more = cardText();
                more.setText(updater.runningText());
                box.addView(more);
            }
            GameUi.redButton(cancel);
            GameUi.artButton(pad, false);
            screen = bannerScreen(box, workFooter(bar, pad, cancel));
        } else {
            screen = setupPage(SetupPage.work(this, look, t.getText().toString(), detail, bar, pad, cancel));
            if (update) {
                cancel.getLayoutParams().width = GameUi.px(this, 280);
                cancel.setPadding(GameUi.px(this, 18), 0, GameUi.px(this, 18), 0);
            }
            if (tv) cancel.post((pad.getVisibility() == View.VISIBLE ? pad : cancel)::requestFocus);
        }
        if (WorkService.Work.stopping()) showStopping();
        setupMusic(look == null ? null : screen);
        show.accept(withInfo(screen, () -> showInfo(extract ? R.string.extract_info : copy ? R.string.folder_copy_info : update ? R.string.update_info : R.string.compile_info), false));
        SetupArt.awaited(getWindow().getDecorView());
        screen.post(this::offerWorkSetup);
        final View myRoot = screenRoot;
        final android.os.Handler h = new android.os.Handler(android.os.Looper.getMainLooper());
        h.post(new Runnable() {
            @Override
            public void run() {
                if (WorkService.Work.running() != kind || screenRoot != myRoot) return;
                long[] p = extract ? Native.extractProgress() : copy ? Native.folderProgress() : update ? Updater.progress() : Native.compileProgress();
                long s = WorkService.Work.elapsedSeconds();
                if (update) {
                    bar.setProgress((int) (p[0] * 1000 / p[1]));
                    boolean on = Updater.canStop() && !WorkService.Work.stopping();
                    cancel.setEnabled(on);
                    cancel.setAlpha(on ? 1f : 0.5f);
                    detail.setText((Updater.installing() ? getString(R.string.update_installing) : getString(R.string.extract_detail_short, p[0] >> 20, (p[1] + (1 << 20) - 1) >> 20))
                            + (look == null ? "" : "\n\n" + updater.runningText()));
                } else if (p[1] > 0) {
                    bar.setProgress((int) (p[0] * 1000 / p[1]));
                    detail.setText(getString(R.string.work_detail, WorkService.percent(p), s / 60, s % 60));
                } else if (!extract && !copy) {  // (the first seconds, before the recompiler knows its parts: no "0 of 0")
                    detail.setText(getString(R.string.compile_detail_split, s / 60, s % 60));
                }
                musicShown();
                h.postDelayed(this, 500);
            }
        });
    }

    private TextView workCancel;

    private void showStopping() {
        workCancel.setEnabled(false);
        workCancel.setAlpha(0.5f);
        workCancel.setText(R.string.compile_stopping);
        showWorkSetup();
    }

    private View setupPage(SetupPage page) {
        screenRoot = page;
        bannerDialogBox = null;
        checkButtons("page", page);
        return page;
    }

    private GameDialog stopDialog;

    private void askStopWork(int kind, Runnable stop) {
        boolean extract = kind == WorkService.Work.EXTRACT, copy = kind == WorkService.Work.COPY;
        if (stopDialog != null && stopDialog.isShowing()) return;
        stopDialog = new GameDialog(this).title(extract ? R.string.extract_stop_title : copy ? R.string.folder_stop_title : R.string.compile_stop_title)
                .message(extract ? R.string.extract_stop_text : copy ? R.string.folder_stop_text : R.string.compile_stop_text)
                .button(R.string.work_keep_going, null)
                .button(R.string.work_stop, stop).destructive();
        stopDialog.show();
    }

    /** A job of WorkService.Work finished (called on the main thread, possibly in a later activity). */
    void workFinished(int kind, String err, boolean cancelled) {
        if (stopDialog != null) {
            stopDialog.dismiss();
            stopDialog = null;
        }
        if (kind == WorkService.Work.COPY) {
            folderPage.copied(err);
            return;
        }
        if (kind == WorkService.Work.UPDATE) {
            updater.finished(err, cancelled);
            return;
        }
        if (kind == WorkService.Work.EXTRACT) {
            if (cancelled) err = null;
            if (err == null) GameCheck.afterSetup(this, this::checkAndStart);  // checks the extracted executable against this build
            else if (err.startsWith("cannot ") && extractSpaceShort()) showSetup("", false);
            else showSetup(getString(R.string.extract_failed, err), true);
        } else if (err == null && !cancelled) {
            prepared = GraphicsPresets.ramMb(this) < LOW_MEMORY_MB;
            checkAndStart();
        } else {
            String full = err == null || err.equals("cancelled") ? null : compileSpaceText();
            showCompileStopped(full != null ? full : err == null || err.equals("cancelled") ? getString(R.string.compile_cancelled) : getString(R.string.compile_failed, err));
        }
    }


    // the progress notification needs the permission on Android 13+ (the work runs without it); asked once
    private boolean notificationsAsked, notificationsPending, notificationsOpen;

    private void askNotifications() {
        if (tv || android.os.Build.VERSION.SDK_INT < 33 || notificationsAsked
                || checkSelfPermission(android.Manifest.permission.POST_NOTIFICATIONS) == android.content.pm.PackageManager.PERMISSION_GRANTED) return;
        if (!hasWindowFocus()) {
            notificationsPending = true;
            return;
        }
        notificationsAsked = true;
        notificationsPending = false;
        notificationsOpen = true;
        requestPermissions(new String[] {android.Manifest.permission.POST_NOTIFICATIONS}, 7);
    }

    @Override
    public void onRequestPermissionsResult(int request, String[] permissions, int[] results) {
        super.onRequestPermissionsResult(request, permissions, results);
        if (request != 7) return;
        notificationsOpen = false;
        offerWorkSetup();
    }

    private static final long COMPILE_SPACE = 150L << 20, SETUP_SPACE = 300L << 20;

    String spaceText(long need, long free) {
        Log.w(TAG, "[space] " + need / 1048576 + " MB needed, " + free / 1048576 + " MB free");
        long needs = (need + 1048575) / 1048576, has = free / 1048576;
        return getString(R.string.space_text, needs, has, Math.max(1, needs - has));
    }

    private String compileSpaceText() {
        long free = new android.os.StatFs(getNoBackupFilesDir().getAbsolutePath()).getAvailableBytes();
        return free < COMPILE_SPACE ? getString(R.string.space_title) + "\n\n" + spaceText(COMPILE_SPACE, free) : null;
    }

    // ------------------------------------------------------------------ game code
    // Builds that contain no game code recompile it on the device (once per app version and game
    // files); the runtime loads it from here at every start.
    File codeDir() { return new File(getNoBackupFilesDir(), "codecache"); }

    private void runCompile() {
        String game = gameDir(), dir = codeDir().getAbsolutePath();
        String full = compileSpaceText();
        if (full != null) {
            showCompileStopped(full);
            return;
        }
        askNotifications();
        SetupArt.show(this);
        if (WorkService.Work.start(this, WorkService.Work.COMPILE, () -> Native.compileGame(game, dir)))
            showWorkScreen(WorkService.Work.COMPILE);
    }

    void showLicenses() {
        TextView t = new TextView(this);
        t.setTextSize(13);
        t.setTextColor(GameUi.INK);
        t.setLinkTextColor(0xFF1F5FA8);
        t.setTextIsSelectable(!tv);
        String copy = gameCopy();
        t.setText(getString(R.string.app_name) + " " + CrashLogs.versionAndBuild(this) + (copy.isEmpty() ? "" : "\n" + copy) + "\n\n" + Native.licenses());
        if (!tv) android.text.util.Linkify.addLinks(t, android.text.util.Linkify.WEB_URLS);
        GameDialog d = new GameDialog(this).title(R.string.menu_about).content(t).within(screenRoot != null ? bannerDialogBox : null);
        java.util.List<File> logs = CrashLogs.list(this, prefs);
        d.button(tv ? R.string.crash_save : R.string.crash_share_all, () -> CrashLogs.share(this, prefs, logs, () -> {}, () -> {}), !logs.isEmpty());
        d.button(R.string.game_log_share, () -> CrashLogs.askGameLog(this, prefs, Native.gameRelease(gameDir())));
        d.button(R.string.opt_ok, null).show();
    }

    private void showProblem(int title, String message) {
        new GameDialog(this).title(title).message(message).within(screenRoot != null ? bannerDialogBox : null).button(R.string.opt_ok, null).show();
    }

    private static void clippedViews(View v, List<String> out) {
        if (v.getVisibility() != View.VISIBLE) return;
        if (v instanceof ScrollView) {
            View c = ((ScrollView) v).getChildAt(0);
            if (c instanceof android.view.ViewGroup && ((android.view.ViewGroup) c).getChildCount() > 0) {
                View first = ((android.view.ViewGroup) c).getChildAt(0);
                if (first.getBottom() > v.getHeight()) out.add("scroll viewport " + v.getHeight() + " < first row " + first.getBottom());
            }
            return;
        } else if (v instanceof TextView) {
            android.graphics.Rect r = new android.graphics.Rect();
            if (v.getHeight() > 0 && (!v.getGlobalVisibleRect(r) || r.height() < v.getHeight())) out.add(String.valueOf(((TextView) v).getText()));
            else if (GameUi.textCut((TextView) v)) out.add(((TextView) v).getText() + " (cut)");
        }
        if (v instanceof android.view.ViewGroup) {
            android.view.ViewGroup g = (android.view.ViewGroup) v;
            for (int i = 0; i < g.getChildCount(); i++) clippedViews(g.getChildAt(i), out);
        }
    }

    static void checkButtons(String where, View root) { checkButtons(where, root, false); }

    static boolean buttonCheck() { return Os.getenv("PAINTSPLASH_BUTTONCHECK") != null; }

    static void checkButtons(String where, View root, boolean rows) {
        if (!buttonCheck()) return;
        root.post(() -> {
            List<TextView> all = new ArrayList<>();
            if (rows) GameUi.rowControls((android.view.ViewGroup) root, all);
            else GameUi.buttons(root, all);
            List<String> bad = new ArrayList<>();
            for (TextView b : all) if (!GameUi.isArtButton(b) || !GameUi.hasArtArrows(b)) bad.add(String.valueOf(b.getText()));
            List<String> clipped = new ArrayList<>();
            clippedViews(root, clipped);
            Log.i("ButtonCheck", (bad.isEmpty() && clipped.isEmpty() && !all.isEmpty() ? "PASS " : "FAIL ") + where + " buttons=" + all.size() + " plain=" + bad + " clipped=" + clipped);
        });
    }

    private void showCompileStopped(String message) {
        setupMusic(null);
        SetupArt.Look look = SetupArt.look();
        if (look != null) {
            GameUi.OutlinedText remove = GameUi.barButton(this, getString(R.string.opt_remove_game), v -> askRemoveGame()),
                    quit = GameUi.barButton(this, getString(R.string.opt_quit), v -> quitApp()),
                    go = GameUi.barButton(this, getString(R.string.compile_continue), v -> checkAndStart());
            GameUi.gamePill(remove, GameIcons.QUIT, GameIcons.QUIT_DOWN, GameUi.CORAL.dark);
            GameUi.gamePill(quit, GameIcons.BACK, GameIcons.BACK_DOWN, 0xFF1E1E1E);
            setContentView(withInfo(setupPage(SetupPage.message(this, look, message, remove, quit, go)), () -> showInfo(R.string.compile_info), false));
            if (tv) go.post(go::requestFocus);
            return;
        }
        LinearLayout box = new LinearLayout(this);
        box.setOrientation(LinearLayout.VERTICAL);
        TextView t = cardText();
        t.setText(message);
        box.addView(t);
        if (Backup.hasGameFiles(baseDir(), getFilesDir(), getNoBackupFilesDir()))
            box.addView(GameUi.redButton(cardButton(getText(R.string.opt_remove_game), v -> askRemoveGame(), false)));
        box.addView(cardButton(getText(R.string.opt_quit), v -> quitApp(), false));
        box.addView(cardButton(getText(R.string.compile_continue), v -> checkAndStart()));
        setContentView(withInfo(bannerScreen(box), () -> showInfo(R.string.compile_info), false));
    }

    // ------------------------------------------------------------------ frame generation
    // Lossless Scaling's frame generation (LSFG 3), with the shaders from the user's own copy of
    // Lossless.dll, which the file picker copies into the app's private storage.
    private static final int PICK_DLL = 1;
    private static final long DLL_MAX = 16L << 20;
    static final String[] FG_FLOW_SCALES = {"0.25", "0.5", "0.75", "1"};

    String flowScale() {
        Object v = prefs.getAll().get("fg_flow_scale");
        return java.util.Arrays.asList(FG_FLOW_SCALES).contains(v) ? (String) v : "0.5";
    }

    static File frameGenDll(android.content.Context c) { return new File(new File(c.getFilesDir(), "lsfg"), "Lossless.dll"); }

    private boolean frameGenOn() { return SafeStart.used("fg_enabled", prefs.getBoolean("fg_enabled", false)) && frameGenDll(this).exists() && frameGenAllowed(); }

    // Mali GPUs: frame generation can hang the GPU there; it runs only after the player accepted a
    // warning (asked each time it's switched on; before the library loads, the renderer checks it itself)
    private static boolean frameGenRiskyGpu() { return libraryLoaded && Native.frameGenRiskyGpu(); }

    private boolean frameGenAllowed() { return !frameGenRiskyGpu() || prefs.getBoolean("fg_risk_ok", false); }

    /** the setting as the menu shows it (on, and on these GPUs accepted) */
    boolean frameGenSwitchedOn() { return prefs.getBoolean("fg_enabled", false) && frameGenAllowed(); }

    /** switches frame generation on, on these GPUs after the warning; `after` runs either way */
    void enableFrameGen(Runnable after) {
        if (frameGenAllowed()) {
            setFrameGen("fg_enabled", true);
            if (after != null) after.run();
            return;
        }
        new GameDialog(this).title(R.string.fg_risk_title).message(getString(R.string.fg_risk_text, PerfStats.gpuName()))
                .button(R.string.fg_risk_keep_off, () -> {
                    setFrameGen("fg_enabled", false);
                    if (after != null) after.run();
                })
                .button(R.string.fg_risk_accept, () -> {
                    prefs.edit().putBoolean("fg_risk_ok", true).commit();
                    Native.setFrameGenRiskAccepted(true);
                    setFrameGen("fg_enabled", true);
                    if (after != null) after.run();
                }).show();
    }

    void setFpsGenerated(boolean on) {
        setBuiltinRate(!on ? FrameRate.OFF : generatedRate());
    }

    int chosenNativeFps() { return prefs.getBoolean(FrameRate.KEY_60, false) ? prefs.getInt(FrameRate.KEY_FPS, 60) : 30; }

    void setNativeFps(int fps) {
        prefs.edit().putBoolean(FrameRate.KEY_60, fps > 30).putInt(FrameRate.KEY_FPS, Math.max(fps, 60)).apply();
        Native.setOption(FrameRate.KEY_FPS, nativeFps());
    }

    private int nativeFps() {
        return FrameRate.nativeFps(SafeStart.used(FrameRate.KEY_60, true) ? chosenNativeFps() : 30, displayHz(), displayRates());
    }

    private boolean native60() { return nativeFps() >= 60; }

    private int frameGenMultiplier() { return native60() ? 2 : FrameRate.fit(prefs.getInt("fg_multiplier", 2), frameRates()); }

    private int generatedRate() { return FrameRate.generated(prefs.getBoolean(FrameRate.KEY_90, false), prefs.getBoolean(FrameRate.KEY_120, false)); }

    void setBuiltinRate(int rate) {
        prefs.edit().putBoolean("fps_generated", FrameRate.builtin(rate)).putBoolean(FrameRate.KEY_90, rate == FrameRate.BUILTIN_90).putBoolean(FrameRate.KEY_120, rate == FrameRate.BUILTIN_120).apply();
        Native.setOption("fps_generated", builtinMultiplier());
        preferDisplayMode();
    }

    private int builtinMultiplier() {
        if (!SafeStart.used("fps_generated", prefs.getBoolean("fps_generated", false)) || displayHz() < 45) return 0;
        if (native60()) return FrameRate.offers(2 * nativeFps(), displayHz()) ? 1 : 0;
        return FrameRate.shows(generatedRate(), displayHz(), displayRates()) ? Math.max(FrameRate.times(generatedRate()), 2) : 1;
    }

    private void applyFrameGenSettings() {
        // the renderer generates frames only if the display can show them (also when switched on later)
        float hz = displayHz();
        setenv("PAINTSPLASH_DISPLAY_HZ", String.valueOf(Math.round(hz)));
        setenv("PAINTSPLASH_LSFG_RISK_OK", prefs.getBoolean("fg_risk_ok", false) ? "1" : "0");
        if (!frameGenOn()) return;
        setenv("PAINTSPLASH_LSFG_DLL", frameGenDll(this).getAbsolutePath());
        setenv("PAINTSPLASH_LSFG_MULTIPLIER", String.valueOf(frameGenMultiplier()));
        setenv("PAINTSPLASH_LSFG_QUALITY", prefs.getBoolean("fg_quality", false) ? "1" : "0");
        setenv("PAINTSPLASH_LSFG_FLOW_SCALE", flowScale());
        setenv("PAINTSPLASH_LSFG_UI_DETECTION", prefs.getBoolean("fg_ui_detection", true) ? "1" : "0");
    }

    int frameRate(int[] rates) { return frameRate(rates, FrameRate.nativeFps(chosenNativeFps(), displayHz(), displayRates())); }

    private int frameRate(int[] rates, int nativeFps) {
        return FrameRate.current(nativeFps, prefs.getBoolean("fps_generated", false), generatedRate(), frameGenSwitchedOn() && hasFrameGenDll(), prefs.getInt("fg_multiplier", 2), rates);
    }

    int[] frameRates() { return FrameRate.values(hasFrameGenDll(), displayHz(), displayRates()); }

    private int runRate(float hz, float[] rates) {
        return SafeStart.used("frame_rate", frameRate(FrameRate.values(hasFrameGenDll(), hz, rates), FrameRate.nativeFps(chosenNativeFps(), hz, rates)));
    }

    static final int[] MAP_RATES = {60, 30};

    int mapRate() { return prefs.getInt("map_fps", MAP_RATES[0]) == MAP_RATES[1] ? 1 : 0; }

    void setMapRate(int i) {
        prefs.edit().putInt("map_fps", MAP_RATES[i]).apply();
        menuPace();
    }

    void menuPace() {
        MenuArt.bottomFps = MAP_RATES[mapRate()];
        MenuArt.fps = menuOpen() ? MenuArt.SETTINGS_FPS : FrameRate.menuFps(runRate(displayHz(), displayRates()), displayHz());
    }

    /** all refresh rates of a display at the resolution of this mode */
    private static float[] rates(android.view.Display d, android.view.Display.Mode cur) {
        android.view.Display.Mode[] modes = d.getSupportedModes();
        float[] rates = new float[modes.length + 1];
        rates[0] = cur.getRefreshRate();
        int n = 1;
        for (android.view.Display.Mode m : modes)
            if (m.getPhysicalWidth() == cur.getPhysicalWidth() && m.getPhysicalHeight() == cur.getPhysicalHeight()) rates[n++] = m.getRefreshRate();
        return java.util.Arrays.copyOf(rates, n);
    }

    private static float hz(android.view.Display d) {
        float hz = 0;
        for (float r : rates(d, d.getMode())) hz = Math.max(hz, r);
        return hz;
    }

    private float[] displayRates() {
        android.view.Display d = gameOnTv() ? tvOutput.display() : getWindowManager().getDefaultDisplay();
        return rates(d, ownMode != null && !gameOnTv() ? ownMode : d.getMode());
    }

    float displayHz() {
        if (gameOnTv()) return hz(tvOutput.display());
        float hz = 60;
        for (android.view.Display.Mode m : getWindowManager().getDefaultDisplay().getSupportedModes())
            hz = Math.max(hz, m.getRefreshRate());
        return hz;
    }

    /** the frame generation settings as they are now, applied from the game's next frame on */
    private void applyFrameGenNow() {
        Native.applyFrameGen(frameGenOn(), frameGenDll(this).getAbsolutePath(), prefs.getBoolean("fg_quality", false),
                Float.parseFloat(flowScale()), frameGenMultiplier(),
                prefs.getBoolean("fg_ui_detection", true));
    }

    String frameGenLabel() {
        if (!frameGenDll(this).exists()) return getString(R.string.fg_no_dll);
        if (!frameGenSwitchedOn()) return getString(R.string.opt_off);
        if (!Native.frameGenError().isEmpty()) return getString(R.string.fg_not_working);
        return "×" + frameGenMultiplier();
    }

    // ---- used by the frame generation page of OptionsMenu
    boolean hasFrameGenDll() { return frameGenDll(this).exists(); }

    private long dllStamp = -1;
    private boolean dllTested;

    boolean frameGenDllTested() {
        File f = frameGenDll(this);
        long stamp = f.lastModified() * 31 + f.length();
        if (stamp != dllStamp) {
            dllTested = Native.frameGenDllTested(f.getAbsolutePath());
            dllStamp = stamp;
        }
        return dllTested;
    }

    void setFrameGenMultiplier(int m) {
        if (m == prefs.getInt("fg_multiplier", 2)) return;
        prefs.edit().putInt("fg_multiplier", m).commit();
        frameGenChanged();
    }

    void setFrameGenFlow(String scale) {
        if (scale.equals(flowScale())) return;
        prefs.edit().putString("fg_flow_scale", scale).commit();
        frameGenChanged();
    }

    void removeFrameGenDll() {
        Backup.deleteTree(frameGenDll(this).getParentFile());
        prefs.edit().putBoolean("fg_enabled", false).commit();
        frameGenChanged();
    }

    void setFrameGen(String key, boolean v) {
        prefs.edit().putBoolean(key, v).commit();
        if (key.equals("fg_enabled") && !v) {  // the warning comes again next time
            prefs.edit().remove("fg_risk_ok").commit();
            Native.setFrameGenRiskAccepted(false);
        }
        frameGenChanged();
    }

    // applied while the game runs (the renderer rebuilds the network at its next frame)
    private void frameGenChanged() {
        applyFrameGenNow();
        preferDisplayMode();
    }

    void pickDll() {
        Intent i = new Intent(Intent.ACTION_OPEN_DOCUMENT);
        i.addCategory(Intent.CATEGORY_OPENABLE);
        i.setType("*/*");
        startPicker(i, PICK_DLL);
    }

    // ------------------------------------------------------------------ import / export
    // the game save (files/save) and the save states (files/states) to and from a folder the user picks
    static final int PICK_FOLDER = 14, ALLOW_FOLDERS = 15, ALLOW_FILES = 16;
    static final int PICK_EXPORT = 2, PICK_ARCHIVE_FILES = 6, PICK_ARCHIVE_FOLDER = 12, PICK_CEMU = 19;
    private boolean exportSave = true, exportStates = true, exportSettings = true;

    void backUp() {
        long bytes = 0;
        File[] files = Folders.states(baseDir()).listFiles((dir, n) -> Backup.STATE_FILE.matcher(n).matches());
        if (files != null) for (File f : files) bytes += f.length();
        String[] saves = new File(Folders.save(baseDir()), "user").list();
        boolean[] on = {saves != null && saves.length > 0, bytes > 0, true};
        GameDialog d = new GameDialog(this).title(R.string.opt_export);
        if (on[0]) d.toggle(getString(R.string.backup_save), true, v -> on[0] = v);
        if (on[1]) d.toggle(getString(R.string.backup_states, Math.round(bytes / 1048576.0)), true, v -> on[1] = v);
        d.toggle(getString(R.string.backup_settings), true, v -> on[2] = v);
        d.button(R.string.opt_cancel, null).button(R.string.backup_save_file, () -> pickExportFile(on[0], on[1], on[2])).needsToggle().show();
    }

    private void pickExportFile(boolean save, boolean states, boolean settings) {
        exportSave = save;
        exportStates = states;
        exportSettings = settings;
        Intent i = new Intent(Intent.ACTION_CREATE_DOCUMENT);
        i.addCategory(Intent.CATEGORY_OPENABLE);
        i.setType("application/zip");
        i.putExtra(Intent.EXTRA_TITLE, Backup.exportName(this, save, states, settings));
        startPicker(i, PICK_EXPORT);
    }

    // the backup's files picked themselves (some devices' folder picker shows no folders)
    private static final int PICK_IMPORT_FILES = 8;

    // ---- mod packs (ModPacks): zip files with Cemu graphic packs; changes apply after a restart
    private static final int PICK_PACKS = 9;
    private static List<String> packsLoaded = new ArrayList<>(), packsAsked;

    boolean packsChanged() { return !ModPacks.loading(baseDir(), prefs).equals(packsLoaded); }

    boolean statesWontLoad() {
        return statesLoad() && !ModPacks.codePacks(this, baseDir(), gameDir(), prefs, packsLoaded)
                .equals(ModPacks.codePacks(this, baseDir(), gameDir(), prefs, ModPacks.loading(baseDir(), prefs)));
    }

    private static boolean statesLoad() {
        for (int slot = 1; slot <= ALL_SLOTS; slot++) if (Native.saveSlotInfo(slot)[1].equals("1")) return true;
        return false;
    }

    private static boolean taskPerfLoaded = true;

    void setTaskPerf(boolean on, Runnable done) {
        Runnable set = () -> {
            prefs.edit().putBoolean("cs_task_perf", on).apply();
            done.run();
        };
        if (on == taskPerfLoaded || !statesLoad()) set.run();
        else new GameDialog(this).title(R.string.opt_cs_task_perf).message(R.string.cs_task_perf_ask)
                .button(R.string.opt_cancel, null).button(R.string.opt_ok, set).show();
    }

    // leaving the mod packs or the menu with changes that need a restart: offer it once per change;
    // returns false (and runs nothing) when there is nothing to ask, else `later` runs on "Later"
    boolean askRestartForPacks(Runnable later) {
        List<String> now = ModPacks.loading(baseDir(), prefs);
        if (now.equals(packsLoaded) || now.equals(packsAsked) || isFinishing() || isDestroyed()) return false;
        packsAsked = now;
        new GameDialog(this).title(R.string.opt_packs).message(getString(R.string.packs_restart_ask) + (statesWontLoad() ? "\n\n" + getString(R.string.packs_states_note) : "")).cancelable(false)
                .button(R.string.res_restart_later, later)
                .button(R.string.packs_restart, this::restartForPacks).show();
        return true;
    }
    private Runnable afterPackImport;

    void pickPacks(Runnable after) {
        afterPackImport = after;
        Intent i = new Intent(Intent.ACTION_OPEN_DOCUMENT);
        i.addCategory(Intent.CATEGORY_OPENABLE);
        i.setType("*/*");
        i.putExtra(Intent.EXTRA_ALLOW_MULTIPLE, true);
        startPicker(i, PICK_PACKS);
    }

    private void importPacks(List<android.net.Uri> uris) {
        withProgressLines(getString(R.string.packs_importing), progress -> {
            StringBuilder ok = new StringBuilder(), bad = new StringBuilder();
            for (android.net.Uri u : uris) {
                String name = u.getLastPathSegment();
                try (android.database.Cursor c = getContentResolver().query(u, new String[] {android.provider.OpenableColumns.DISPLAY_NAME}, null, null, null)) {
                    if (c != null && c.moveToFirst() && c.getString(0) != null) name = c.getString(0);
                }
                try {
                    progress.at(name);
                    for (String f : ModPacks.importArchive(this, baseDir(), gameDir(), getContentResolver(), u, name, progress))
                        ok.append("\n• ").append(f);
                } catch (IOException | RuntimeException e) {
                    bad.append("\n• ").append(name).append(": ").append(e.getMessage());
                }
            }
            ModPacks.writeEnabled(baseDir(), prefs);
            String msg = "";
            if (ok.length() > 0) msg += getString(R.string.packs_imported) + ok;
            if (bad.length() > 0) msg += (msg.isEmpty() ? "" : "\n\n") + getString(R.string.packs_import_failed) + bad;
            return msg;
        }, res -> {
            new GameDialog(this).title(R.string.opt_packs).message(res.startsWith("!") ? res.substring(1) : res).button(R.string.opt_ok, null).show();
            if (afterPackImport != null) afterPackImport.run();
        });
    }

    void restartForPacks() { restartFresh(); }

    void restore() {
        new GameDialog(this).title(R.string.opt_import).message(getString(R.string.backup_import_how) + (hasPicker() ? " " + getString(R.string.backup_import_more) : ""))
                .button(R.string.opt_cancel, null)
                .button(R.string.backup_choose_files, () -> {
                    Intent i = new Intent(Intent.ACTION_OPEN_DOCUMENT);
                    i.addCategory(Intent.CATEGORY_OPENABLE);
                    i.setType("*/*");
                    i.putExtra(Intent.EXTRA_ALLOW_MULTIPLE, true);
                    startPicker(i, PICK_IMPORT_FILES);
                }).show();
    }

    void bringBack(File kept) { runImport(Backup.fromKept(kept), true, false, false); }

    void pickCemuFolder() { startPicker(new Intent(Intent.ACTION_OPEN_DOCUMENT_TREE), PICK_CEMU); }

    private void importCemu(android.net.Uri tree) {
        final CemuSave.Found[] found = {null};
        String title = GameCheck.title(new File(gameDir()));
        java.util.concurrent.atomic.AtomicBoolean stop = new java.util.concurrent.atomic.AtomicBoolean();
        withProgress(R.string.backup_scanning, stop, () -> {
            found[0] = CemuSave.look("file".equals(tree.getScheme()) ? new CemuSave.Folder(new File(tree.getPath())) : new CemuSave.Document(getContentResolver(), tree), title, stop::get);
            return "";
        }, r -> {
            if (r.startsWith("!")) info(getString(R.string.backup_failed, r.substring(1)));
            else if (found[0].saves.isEmpty()) info(getString(found[0].cutShort ? R.string.backup_cemu_limit : R.string.backup_cemu_none));
            else if (found[0].saves.size() == 1) takeCemu(found[0].saves.get(0), found[0].cutShort);
            else {
                if (openMenu == null || !openMenu.isShowing()) showMenu(new OptionsMenu(this));
                openMenu.chooseSave(found[0]);
            }
        });
    }

    void takeCemu(CemuSave save, boolean cutShort) {
        if (!save.whole) {
            info(getString(R.string.backup_cemu_damaged));
            return;
        }
        String title = GameCheck.title(new File(gameDir())), about = getString(R.string.backup_saved_on, savedOn(save.saved));
        if (save.account != null) about += "\n" + getString(R.string.backup_cemu_account, save.account);
        if (!save.title.isEmpty() && !save.title.equals(title)) about += "\n\n" + getString(R.string.backup_cemu_region, region(save.title), region(title));
        if (cutShort) about += "\n\n" + getString(R.string.backup_cemu_limit);
        chooseWhatToImport(Backup.fromCemu(save), about + "\n\n");
    }

    /** the account, and the version of the game where it is another one */
    String whose(CemuSave save) {
        String who = save.account == null ? "" : getString(R.string.backup_cemu_account, save.account);
        if (!save.title.isEmpty() && !save.title.equals(GameCheck.title(new File(gameDir())))) who += (who.isEmpty() ? "" : ", ") + region(save.title);
        return who;
    }

    String savedOn(long at) { return OptionsMenu.date(this, at, "yMMMdHHmmss"); }

    private String region(String title) {
        return getString(title.equals(GameCheck.TITLE_IDS[0]) ? R.string.region_jpn : title.equals(GameCheck.TITLE_IDS[1]) ? R.string.region_usa : R.string.region_eur);
    }

    private void importFiles(List<android.net.Uri> uris) {
        List<String> names = new ArrayList<>();
        List<android.net.Uri> kept = new ArrayList<>();
        for (android.net.Uri u : uris)
            try (android.database.Cursor c = getContentResolver().query(u, new String[] {android.provider.OpenableColumns.DISPLAY_NAME}, null, null, null)) {
                if ("file".equals(u.getScheme())) {
                    names.add(u.getLastPathSegment());
                    kept.add(u);
                } else if (c != null && c.moveToFirst() && c.getString(0) != null) {
                    names.add(c.getString(0));
                    kept.add(u);
                }
            }
        // a backup zip (Export): read it through for what it holds
        for (int i = 0; i < names.size(); i++) {
            if (!names.get(i).toLowerCase(java.util.Locale.ROOT).endsWith(".zip")) continue;
            android.net.Uri zip = kept.get(i);
            String name = names.get(i);
            final Backup.Found[] found = {null};
            withProgress(R.string.backup_scanning, () -> {
                try {
                    found[0] = Backup.scanZip(getContentResolver(), zip, name);
                } catch (IOException e) {
                    throw backupError(e);
                }
                return "";
            }, r -> {
                if (r.startsWith("!")) info(getString(R.string.backup_failed, r.substring(1)));
                else chooseWhatToImport(found[0], "");
            });
            return;
        }
        chooseWhatToImport(Backup.fromFiles(names, kept, getString(R.string.backup_picked_files)), "");
    }

    /** runs `work` off the UI thread behind a progress dialog; `done` gets null or an error */
    /** work on a thread of its own with a dialog showing `message`; work's progress lines replace it while it runs */
    void withProgressLines(String message, java.util.function.Function<ModPacks.Progress, String> work, java.util.function.Consumer<String> done) {
        GameDialog progress = new GameDialog(this).message(message).cancelable(false);
        progress.show();
        // (lines come quickly: the newest one is shown)
        final String[] latest = {null};
        final boolean[] posted = {false};
        ModPacks.Progress p = text -> {
            synchronized (latest) {
                latest[0] = text;
                if (posted[0]) return;
                posted[0] = true;
            }
            runOnUiThread(() -> {
                String t;
                synchronized (latest) {
                    t = latest[0];
                    posted[0] = false;
                }
                progress.setMessage(message + "\n\n" + t);
            });
        };
        new Thread(() -> {
            String r;
            try {
                r = work.apply(p);
            } catch (Exception e) {
                r = "!" + e.getMessage();
            }
            final String res = r;
            runOnUiThread(() -> {
                if (isFinishing() || isDestroyed()) return;
                progress.dismiss();
                done.accept(res);
            });
        }, "progress").start();
    }

    void withProgress(int message, java.util.concurrent.Callable<String> work, java.util.function.Consumer<String> done) { withProgress(message, null, work, done); }

    /** `stop`: the dialog has a Cancel that sets it, and `done` is not called then */
    private void withProgress(int message, java.util.concurrent.atomic.AtomicBoolean stop, java.util.concurrent.Callable<String> work, java.util.function.Consumer<String> done) {
        GameDialog progress = new GameDialog(this).message(message).cancelable(false);
        if (stop != null) progress.button(R.string.opt_cancel, () -> stop.set(true));
        progress.show();
        new Thread(() -> {
            String r;
            try {
                r = work.call();
            } catch (Exception e) {
                r = "!" + e.getMessage();
            }
            final String res = r;
            runOnUiThread(() -> {
                if (isFinishing() || isDestroyed() || stop != null && stop.get()) return;
                progress.dismiss();
                done.accept(res);
            });
        }, "backup").start();
    }

    private void info(String msg) {
        new GameDialog(this).title(R.string.backup_title).message(msg).button(R.string.opt_ok, null).show();
    }

    private IOException backupError(IOException e) {
        Log.w(TAG, "backup", e);
        return Backup.text(e) == 0 ? e : new IOException(getString(Backup.text(e)));
    }

    private void doExport(android.net.Uri file) {
        withProgress(R.string.backup_exporting, () -> {
            try {
                Backup.export(getContentResolver(), file, getCacheDir(), baseDir(), exportSave, exportStates, exportSettings, prefs);
            } catch (IOException e) {
                throw backupError(e);
            }
            return displayName(file);
        }, r -> info(r.startsWith("!") ? getString(R.string.backup_failed, r.substring(1)) : getString(R.string.backup_exported, r)));
    }

    void saveFiles(List<File> files, Runnable saved, Runnable cancelled) {
        chooseFile(R.string.folder_choose, null, true, folder -> {
            if (folder == null) {
                cancelled.run();
                return;
            }
            withProgress(R.string.folder_copying, () -> {
                for (File f : files)
                    try (InputStream in = new java.io.FileInputStream(f); OutputStream out = new FileOutputStream(new File(folder, f.getName()))) {
                        android.os.FileUtils.copy(in, out);
                    } catch (IOException e) {
                        Log.w(TAG, "copy " + f + " to " + folder, e);
                        return "!";
                    }
                return folderPage.shown(folder);
            }, r -> new GameDialog(this).title(R.string.backup_save_file)
                    .message(r.startsWith("!") ? getString(R.string.folder_not_written) : getString(R.string.folder_now, r)).cancelable(false)
                    .button(R.string.opt_ok, r.startsWith("!") ? cancelled : saved).show());
        });
    }

    private String displayName(android.net.Uri u) {
        try (android.database.Cursor c = getContentResolver().query(u, new String[] {android.provider.OpenableColumns.DISPLAY_NAME}, null, null, null)) {
            if (c != null && c.moveToFirst() && c.getString(0) != null) return c.getString(0);
        }
        return u.getLastPathSegment();
    }

    // what to import: the game save and/or the save states found
    private void chooseWhatToImport(Backup.Found f, String about) {
        List<Integer> slots = f.slots();
        if (f.empty()) {
            info(getString(R.string.backup_nothing_files));
            return;
        }
        String[] mine = new File(Folders.save(baseDir()), "user").list();
        boolean hasSave = mine != null && mine.length > 0;
        boolean[] on = {!f.saveUser.isEmpty() && (!hasSave || slots.isEmpty() && !f.hasSettings), !slots.isEmpty(), f.hasSettings};
        GameDialog d = new GameDialog(this).title(R.string.backup_import_title);
        if (!f.saveUser.isEmpty() || f.hasSettings) d.message(about + getString(R.string.backup_import_note));
        if (!f.saveUser.isEmpty()) d.toggle(getString(hasSave ? R.string.backup_import_save : R.string.backup_save), on[0], v -> on[0] = v);
        if (on[1]) d.toggle(getString(R.string.backup_import_states, android.text.TextUtils.join(", ", slots)), true, v -> on[1] = v);
        if (on[2]) d.toggle(getString(R.string.backup_import_settings), true, v -> on[2] = v);
        d.button(R.string.opt_cancel, null).button(R.string.backup_import_go, () -> runImport(f, on[0], on[1], on[2])).needsToggle().show();
    }

    private void runImport(Backup.Found f, boolean save, boolean states, boolean settings) {
        sessionOver |= save;
        int[][] skipped = {new int[Backup.SKIPPED_TEXT.length]};
        withProgress(R.string.backup_importing, () -> {
            long gameId = Native.stateGameId(gameDir());
            try {
                skipped[0] = Backup.restore(getContentResolver(), f, baseDir(), save, states, settings, prefs, gameId);
            } catch (IOException e) {
                throw backupError(e);
            }
            return "";
        }, r -> {
            if (r.startsWith("!")) {
                String failed = getString(R.string.backup_failed, r.substring(1));
                if (Backup.unfinished(baseDir())) {
                    restartAfterImport(failed);
                    return;
                }
                sessionOver = false;
                info(failed);
                return;
            }
            String msg = settings ? getString(R.string.backup_imported_settings) : "";
            if (save) msg += (msg.isEmpty() ? "" : "\n") + getString(R.string.backup_imported_save);
            if (states) {
                String why = "";
                int left = f.slots().size();
                for (int i = 1; i < Backup.SKIPPED_TEXT.length; i++) {
                    left -= skipped[0][i];
                    if (skipped[0][i] > 0) why += "\n" + getString(Backup.SKIPPED_TEXT[i]);
                }
                msg += (msg.isEmpty() ? "" : "\n") + (left > 0 || why.isEmpty() ? getString(R.string.backup_imported_states) + why : why.substring(1));
            }
            if (save || settings) {
                restartAfterImport(msg);
            } else {
                info(msg);
            }
        });
    }

    private void restartAfterImport(String msg) {
        new GameDialog(this).title(R.string.backup_title).message(msg + "\n" + getString(R.string.backup_restarts)).cancelable(false)
                .button(R.string.res_restart_now, this::restartFresh).show();
    }

    @Override
    protected void onActivityResult(int request, int result, Intent data) {
        super.onActivityResult(request, result, data);
        if (request == ALLOW_FILES) {
            if (filePage != null) filePage.show();
            return;
        }
        if (request == PICK_FOLDER || request == ALLOW_FOLDERS) {
            folderPage.back(request == PICK_FOLDER, result == RESULT_OK && data != null ? data.getData() : null);
            return;
        }
        if (request == Updater.ALLOW || request == Updater.INSTALL) {
            updater.back(request, result);
            return;
        }
        if (request == PICK_DRIVER) {
            if (result == RESULT_OK && data != null && data.getData() != null) installDriver(data.getData());
            else driverPickDone();  // cancelled: continue (the start after a GPU hang)
            return;
        }
        if (request == PICK_ARCHIVE_FILES && result == RESULT_OK && data != null) {
            List<android.net.Uri> uris = new ArrayList<>();
            if (data.getClipData() != null)
                for (int i = 0; i < data.getClipData().getItemCount(); i++) uris.add(data.getClipData().getItemAt(i).getUri());
            else if (data.getData() != null)
                uris.add(data.getData());
            startExtraction(uris);
            return;
        }
        if (request == PICK_ARCHIVE_FOLDER && result == RESULT_OK && data != null && data.getData() != null) {
            extractFromFolder(data.getData());
            return;
        }
        if (request == PICK_CEMU) {
            if (result == RESULT_OK && data != null && data.getData() != null) importCemu(data.getData());
            return;
        }
        if (request == PICK_IMPORT_FILES) {
            if (result == RESULT_OK && data != null) {
                List<android.net.Uri> uris = new ArrayList<>();
                if (data.getClipData() != null)
                    for (int i = 0; i < data.getClipData().getItemCount(); i++) uris.add(data.getClipData().getItemAt(i).getUri());
                else if (data.getData() != null)
                    uris.add(data.getData());
                if (!uris.isEmpty()) importFiles(uris);
            }
            return;
        }
        if (request == PICK_PACKS) {
            if (result == RESULT_OK && data != null) {
                List<android.net.Uri> uris = new ArrayList<>();
                if (data.getClipData() != null)
                    for (int i = 0; i < data.getClipData().getItemCount(); i++) uris.add(data.getClipData().getItemAt(i).getUri());
                else if (data.getData() != null)
                    uris.add(data.getData());
                if (!uris.isEmpty()) importPacks(uris);
            }
            return;
        }
        if (request == PICK_EXPORT && result == RESULT_OK && data != null && data.getData() != null) {
            doExport(data.getData());
            return;
        }
        if (request != PICK_DLL || result != RESULT_OK || data == null || data.getData() == null) return;
        File dir = frameGenDll(this).getParentFile();
        //noinspection ResultOfMethodCallIgnored
        dir.mkdirs();
        File tmp = new File(dir, "Lossless.dll.tmp");
        String problem;
        try (InputStream in = getContentResolver().openInputStream(data.getData());
             OutputStream out = new FileOutputStream(tmp)) {
            if (in == null) throw new IOException("no data");
            byte[] buf = new byte[1 << 16];
            long size = 0;
            for (int n; (n = in.read(buf)) > 0; ) {
                if ((size += n) > DLL_MAX) throw new IOException("too large for Lossless.dll");
                out.write(buf, 0, n);
            }
            out.close();
            problem = Native.checkFrameGenDll(tmp.getAbsolutePath());
        } catch (IOException e) {
            problem = e.getMessage();
        }
        if (problem != null) {
            //noinspection ResultOfMethodCallIgnored
            tmp.delete();
            new GameDialog(this).title(R.string.fg_title).message(getString(R.string.fg_bad_dll, problem))
                    .button(R.string.opt_ok, null).show();
            return;
        }
        //noinspection ResultOfMethodCallIgnored
        tmp.renameTo(frameGenDll(this));
        enableFrameGen(() -> {
            if (!frameGenSwitchedOn()) return;  // (the warning for this GPU declined)
            setNativeFps(30);
            setFpsGenerated(false);
            setFrameGenMultiplier(FrameRate.fit(prefs.getInt("fg_multiplier", 2), FrameRate.values(true, displayHz(), displayRates())));
            new GameDialog(this).title(R.string.fg_title)
                    .message(Native.frameGenDllTested(frameGenDll(this).getAbsolutePath()) ? R.string.fg_dll_ok : R.string.fg_dll_untested)
                    .button(R.string.opt_ok, null).show();
        });
    }

    // the resolution applies to render targets as the game creates them: start a fresh process
    void restartApp() { restartApp(false); }

    void restartFresh() {
        prefs.edit().putBoolean("start_fresh", true).commit();
        restartApp();
    }

    private void restartApp(boolean clearShaders) { restartApp(clearShaders, null, false); }

    /** restarts the game; `deleteAfter`: a file to delete once this process has ended */
    private void restartApp(boolean clearShaders, File deleteAfter, boolean safe) {
        Native.setPaused(true);  // also writes the pipeline cache
        File[] drivers = GpuDrivers.supported() ? GpuDrivers.root(this).listFiles(File::isDirectory) : null;
        if (drivers != null) for (File d : drivers) new File(d, ".probe").delete();
        afterGameSave(() -> { if (!isFinishing() && !isDestroyed()) restartNow(clearShaders, deleteAfter, safe); });
    }

    private void restartNow(boolean clearShaders, File deleteAfter, boolean safe) {
        continued();
        sessionOver = true;
        markFront();
        android.content.Intent i = new android.content.Intent(this, RestartActivity.class);
        i.putExtra(RestartActivity.EXTRA_PID, android.os.Process.myPid());
        i.putExtra(RestartActivity.EXTRA_CLEAR_SHADERS, clearShaders);
        i.putExtra(RestartActivity.EXTRA_SAFE, safe);
        if (deleteAfter != null) i.putExtra(RestartActivity.EXTRA_DELETE, deleteAfter.getAbsolutePath());
        startActivity(i);
    }

    void askRemoveGame() {
        new GameDialog(this).title(R.string.remove_game_title).message(R.string.remove_game_text)
                .button(R.string.opt_cancel, null)
                .button(R.string.remove_game_go, () -> removeData(false)).destructive().show();
    }

    static final String[] KEPT_ON_RESET = {Profiles.NEW_LOOK, "game_release", "device_id", "crash_seen_ms", "exit_seen_ms",
            "fg_risk_ok", "start_trying", "start_skip", "pack_order"};

    static boolean keptOnReset(String key) {
        if (key.startsWith("pack_on_") || key.startsWith("pack_sel_")) return true;
        for (String k : KEPT_ON_RESET) if (k.equals(key)) return true;
        return false;
    }

    void askResetSettings() {
        new GameDialog(this).title(R.string.reset_settings_title).message(R.string.reset_settings_text)
                .button(R.string.opt_cancel, null)
                .button(R.string.reset_settings_go, () -> {
                    prefs.unregisterOnSharedPreferenceChangeListener(profileWatch);
                    SharedPreferences.Editor e = prefs.edit();
                    for (String k : prefs.getAll().keySet()) if (!keptOnReset(k)) e.remove(k);
                    e.putString(GraphicsPresets.STATE, GraphicsPresets.RESET);
                    e.commit();
                    restartApp();
                }).destructive().show();
    }

    void askDeleteSave() {
        new GameDialog(this).title(R.string.delete_save_title).message(R.string.delete_save_text)
                .button(R.string.opt_cancel, null)
                .button(R.string.delete_save_go, () -> removeData(true)).destructive().show();
    }

    void askNewGame() {
        new GameDialog(this).title(R.string.new_game_title).message(R.string.new_game_text)
                .button(R.string.opt_cancel, null)
                .button(R.string.new_game_go, () -> {
                    if (WorkService.Work.running() != 0) {
                        new GameDialog(this).title(R.string.new_game_title).message(R.string.remove_busy).button(R.string.opt_ok, null).show();
                        return;
                    }
                    try {
                        Backup.requestRemoval(getNoBackupFilesDir(), Backup.NEW_GAME);
                    } catch (IOException e) {
                        new GameDialog(this).title(R.string.new_game_title).message(getString(R.string.backup_failed, e.getMessage())).button(R.string.opt_ok, null).show();
                        return;
                    }
                    restartFresh();
                }).show();
    }

    private void startAnew() {
        boolean ok = Folders.startAnew(this);
        Backup.cancelRemoval(getNoBackupFilesDir());
        if (ok) checkAndStart();
        else new GameDialog(this).title(R.string.new_game_title).message(getString(R.string.backup_failed, getString(R.string.files_not_written)))
                .cancelable(false).button(R.string.opt_ok, this::checkAndStart).show();
    }

    private void removeData(boolean save) {
        int title = save ? R.string.delete_save_title : R.string.remove_game_title;
        if (WorkService.Work.running() != 0) {
            new GameDialog(this).title(title).message(R.string.remove_busy).button(R.string.opt_ok, null).show();
            return;
        }
        try {
            Backup.requestRemoval(getNoBackupFilesDir(), save ? Backup.REMOVE_SAVE : Backup.REMOVE_GAME);
        } catch (IOException e) {
            new GameDialog(this).title(title).message(getString(R.string.remove_error, e.getMessage())).button(R.string.opt_ok, null).show();
            return;
        }
        if (started) restartApp();
        else removeNow(save);
    }

    private void removeNow(boolean save) {
        String title = getString(save ? R.string.delete_save_title : R.string.remove_game_title);
        withProgressLines(title, p -> {
            Backup.Counter c = (done, total) -> p.at(getString(R.string.remove_progress, done, total));
            List<String> failed;
            try {
                failed = Backup.runRemoval(this, baseDir(), getFilesDir(), getNoBackupFilesDir(), c);
            } catch (IOException e) {
                return "!" + e.getMessage();
            }
            Log.i(TAG, (save ? "save" : "game files") + " removed, " + failed.size() + " not: " + failed);
            if (failed.isEmpty()) return "";
            return getResources().getQuantityString(R.plurals.remove_failed, failed.size(), failed.size(),
                    android.text.TextUtils.join("\n", failed.subList(0, Math.min(8, failed.size()))));
        }, res -> {
            String msg = res.startsWith("!") ? getString(R.string.remove_error, res.substring(1))
                    : !res.isEmpty() ? res : getString(save ? R.string.delete_save_done : R.string.remove_game_done);
            new GameDialog(this).title(title).message(msg).cancelable(false).button(R.string.opt_ok, this::checkAndStart).show();
        });
    }

    // ------------------------------------------------------------------ the game's manual
    private ManualView manual;
    private boolean manualOpening;

    /** the game opened its manual at `link`; it waits until the player closes it, as on the console */
    void showManual(String link) {
        if (manualOpening || manual != null) return;
        manualOpening = true;
        mapper.reset();
        pushInput();
        holdMenuPause();
        File archive = new File(gameDir(), "meta/Manual.bfma");
        String page = ManualBook.page(link), language = AppLanguage.locale(prefs).getLanguage();
        new Thread(() -> {
            ManualBook book = null;
            try {
                if (page != null) book = ManualBook.open(archive, language);
            } catch (java.io.IOException e) {
                Log.w(TAG, "manual: " + e);
            }
            final ManualBook b = book;
            runOnUiThread(() -> showManual(b, page));
        }, "manual").start();
    }

    private void showManual(ManualBook book, String page) {
        manualOpening = false;
        if (isFinishing() || isDestroyed()) return;
        if (book != null) {
            FrameLayout drc = drcDisplay == null ? null : drcDisplay.pictureWindow();
            try {
                manual = new ManualView(this, book, page, drc, () -> {
                    manual = null;
                    releaseMenuPause();
                });
                return;
            } catch (RuntimeException e) {
                Log.w(TAG, "manual", e);
            }
        }
        GameDialog d = new GameDialog(this).message(R.string.manual_missing).button(R.string.receiver_close, null);
        d.setOnDismissListener(x -> releaseMenuPause());
        d.show();
    }

    private final MicHint micHint = new MicHint(), plusHint = new MicHint();

    private void showPlusHint() {
        if (prefs.getBoolean("plus_hint", false) || !resumed || micHint.shown() || topDialog() != null || !gameShown
                || controls == null || !controls.plusShown() || !(surface.getParent() instanceof FrameLayout)) return;
        prefs.edit().putBoolean("plus_hint", true).apply();
        plusHint.show((FrameLayout) surface.getParent(), getString(easyButtons() ? R.string.plus_hint_easy : R.string.plus_hint));
        keyHandler.postDelayed(() -> plusHint.show(null, null), 8000);
    }

    private final MicHint awayHint = new MicHint();
    private boolean topResumed = true, awayTouch;
    private FrameLayout awayCover;
    private final Runnable awayCheck = () -> setAway(started && resumed && !topResumed && !isFinishing());

    @Override
    public void onTopResumedActivityChanged(boolean top) {
        super.onTopResumedActivityChanged(top);
        topResumed = top;
        markFront();
        keyHandler.removeCallbacks(awayCheck);
        keyHandler.postDelayed(awayCheck, AWAY_MS);
    }

    private static final long AWAY_MS = 300, AWAY_RESUME_MS = 1000;

    private void setAway(boolean on) {
        android.app.Dialog top = topDialog();
        View over = top != null && top.getWindow() != null ? top.getWindow().getDecorView() : surface == null ? null : (View) surface.getParent();
        boolean frame = over instanceof FrameLayout;
        if (on == awayHint.shown() || on && !frame) return;
        if (on) holdMenuPause();
        else releaseMenuPause();
        if (awayCover != null) ((android.view.ViewGroup) awayCover.getParent()).removeView(awayCover);
        awayCover = null;
        if (on && top != null) {
            awayCover = new FrameLayout(this);
            awayCover.setOnTouchListener((v, e) -> {
                if (e.getActionMasked() == MotionEvent.ACTION_DOWN) setAway(false);
                return true;
            });
            ((FrameLayout) over).addView(awayCover, -1, -1);
            over = awayCover;
        }
        awayHint.show(frame ? (FrameLayout) over : null, on ? getString(R.string.away_touch) : null);
    }

    /** the game listens to the GamePad's microphone, or stopped */
    void micListening(boolean on) {
        if (surface != null && surface.getParent() instanceof FrameLayout) micHint.show(pictureFrame(), on ? getString(R.string.mic_hold, talkMark()) : null);
    }

    /** the open hints name the button in use */
    private void renewHints() {
        if (controls == null) return;
        showFastScene();
        if (micHint.shown()) micListening(true);
        controls.post(this::renewSlowHint);
    }

    private final MicHint fastHint = new MicHint(android.view.Gravity.BOTTOM);  // speech bubbles are at the top

    private int fastShown;
    private String fastButton;

    private void showFastScene() {
        if ((Native.gameState & Native.STATE_FILM) != 0 && prefs.getBoolean("fast_scene_used", false)) prefs.edit().remove("fast_scene_used").apply();
        int now = Native.gameState & (Native.STATE_FAST | (prefs.getBoolean("fast_scene_used", false) ? 0 : Native.STATE_FAST_HINT));
        String button = now == 0 || now == Native.STATE_FAST || lastInput != KEYS && !controls.rShown() && padInUse() == null ? null : button(5, controls.rShown());
        if (now == fastShown && java.util.Objects.equals(button, fastButton) || surface == null || !(surface.getParent() instanceof FrameLayout)) return;
        fastShown = now;
        fastButton = button;
        if (now == Native.STATE_FAST) prefs.edit().putBoolean("fast_scene_used", true).apply();
        fastHint.show(pictureFrame(), now == Native.STATE_FAST ? getString(R.string.fast_scene_on) : button == null ? null : getString((Native.gameState & Native.STATE_FILM) != 0 ? R.string.film_hint : R.string.fast_scene_hint, shown(button)));
    }

    private final MicHint slowHint = new MicHint(android.view.Gravity.BOTTOM);
    private boolean slow, slowNamed;  // its line names what opens the settings

    /** "Find the best settings" for a few seconds while the game is too slow: what opens the settings, or a tap, starts it */
    private void showSlowHint() {
        boolean now = (Native.gameState & Native.STATE_SLOW) != 0;
        if (now == slow) return;
        slow = now;
        if (!now) slowHint.hide();
        else if (resumed && topDialog() == null && !controls.editing() && surface != null && surface.getParent() instanceof FrameLayout && SafeStart.used("slow_hint", prefs.getBoolean("slow_hint", true)))
            placeSlowHint();
    }

    private void placeSlowHint() {
        FrameLayout over = pictureFrame();
        boolean here = over == surface.getParent();
        String button = settingsButton();
        slowNamed = button != null;
        slowHint.show(over, getString(R.string.slow_hint, slowNamed ? button : getString(R.string.slow_hint_tap), getString(R.string.opt_best)),
                here ? surface.getWidth() : over.getWidth(), here ? surface.getHeight() : over.getHeight(),
                here && controls.getVisibility() == View.VISIBLE ? controls.taken() : java.util.List.of(), this::followSlowHint);
    }

    /** another button in use, or the touch buttons came, went or moved; not under a finger */
    private void renewSlowHint() {
        if (!slowHint.shown()) return;
        if (slowHint.pressed()) keyHandler.postDelayed(this::renewSlowHint, 100);
        else placeSlowHint();
    }

    /** null: nothing to name, the screen is touched */
    private String settingsButton() {
        if (lastInput == KEYS) return "Esc";
        if ((lastInput == PAD ? padInUse() : onTv() && !tv ? mapController() : null) != null) {
            String plus = GameFont.sign(InputMapper.word(this, mapper.name(mapper.map[InputMapper.SETTINGS])));
            return easyButtons() ? plus : getString(R.string.slow_hint_hold, plus);
        }
        return onTv() ? getString(R.string.opt_back) : null;
    }

    private void followSlowHint() {
        slowHint.hide();
        BestSettings.offer(this);
    }

    private FrameLayout pictureFrame() {
        FrameLayout tv = tvShows() && putDown() ? tvOutput.frame() : null;
        return tv != null ? tv : (FrameLayout) surface.getParent();
    }
}
