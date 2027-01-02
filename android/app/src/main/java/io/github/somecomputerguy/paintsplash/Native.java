package io.github.somecomputerguy.paintsplash;

final class Native {
    private Native() {}

    static final int A = 0x8000, B = 0x4000, X = 0x2000, Y = 0x1000;
    static final int L = 0x0020, R = 0x0010, ZL = 0x0080, ZR = 0x0040;
    static final int PLUS = 0x0008, MINUS = 0x0004, HOME = 0x0002;
    static final int UP = 0x0200, DOWN = 0x0100, LEFT = 0x0800, RIGHT = 0x0400;
    static final int STICK_R = 0x00020000, EASY = 0x00100000, STICK_L = 0x00040000, FAST = 0x00200000;

    static native String checkGame(String gameDir);
    static native void inputUsed(int input, String menuKey);
    static native void foldersStart(String list, String base);
    static native int folderFit(String list, String base, int kind, String to);
    static native boolean folderUse(String list, String base, int kind, String to);
    static native boolean folderCopyLater(String list, String base, int kind, String to);
    static native long[] folderCopyNow(String list, String base);
    static native long[] folderProgress();
    static native void folderStop();
    static native String[] foldersOld(String list, String base);
    static native boolean folderDropOld(String list, String base, int kind, String at);
    static native boolean startAnew(String list, String base);
    static native boolean folderEmpty(String list, String base, int kind);
    static native boolean folderRemoveGame(String list, String base);
    static native boolean folderOurs(String list, String base, String game);
    static native String folderBase(int kind, String chosen);
    static native boolean folderHolds(int kind, String at);
    static native long folderSize(int kind, String at);
    static native long folderChanged(int kind, String at);
    static native boolean folderWrite(String at, byte[] bytes);
    static native void setCrashInfo(String section, String text);
    static native String reportInfo();
    static native String buildCommit();
    static native long archiveSpace(int fd);
    static native String extractArchive(int fd, String outDir, String artDir, String[] artFiles, Runnable artReady, String codeDir);
    static native long[] extractProgress();
    static native void extractCancel();
    static native int[] checkFiles(String gameDir, boolean read);
    static native long[] checkProgress();
    static native void checkCancel();
    static native boolean needsCompile(String gameDir, String codeDir);
    static native String compileGame(String gameDir, String codeDir);
    static String installedFor(android.content.Context c) { return new java.io.File(c.getApplicationInfo().nativeLibraryDir).getName(); }

    static native long[] compileProgress();
    static native void compileCancel();
    static native String gameRelease(String gameDir);
    static native long stateGameId(String gameDir);
    static native String licenses();
    static native boolean extractUiFont(String gameDir, String outDir, String font);
    static native int extractUiTextures(String gameDir, String outDir, String[] files, String[] textures);
    static native boolean buildMenuBackground(String gameDir, String outDir, int width, int height);
    static native boolean buildMenuArt(String gameDir, String outDir);
    static native boolean buildMenuLineup(String gameDir, String outDir);
    static native boolean buildDrcArt(String gameDir, String outDir);
    static native boolean readMenuImage(String file, android.graphics.Bitmap bitmap, int[] box);
    static native void start(String gameDir, String saveDir, String cacheDir, String workDir);
    static native String checkFrameGenDll(String path);
    static native boolean frameGenDllTested(String path);
    static native String gpuDriverInfo();
    static native String gpuName();
    static native boolean gpuDriverFellBack();

    static native long[] cacheProgress();
    static native String frameGenError();
    static native boolean frameGenRiskyGpu();
    static native void setFrameGenRiskAccepted(boolean on);

    static native void surfaceChanged(Object surface);
    static native void surfaceDestroyed();
    static native void drcSurfaceChanged(Object surface);
    static native void setLayout(float[] tv, float[] drc, boolean drcVisible);
    static native void setBackdropTv(boolean on);

    /** SpeakerTest */
    static native void speakerTest(boolean on);
    /** Speaker of speaker_test.h */
    static native int speakerPlaying();

    /** SurroundSound */
    static native boolean surroundRuns();
    static native void surroundTaken(int frames);
    static native boolean surroundPull(java.nio.ByteBuffer to, int frames);
    static native void surroundDelay(int frames, int buffer, int underruns);
    static void surroundSound(boolean on) { SurroundSound.want(on); }

    static native void setPad(int buttons, float lx, float ly, float rx, float ry);
    static native void setTouch(boolean down, float x, float y);
    static native void setTvPhysical(int w, int h);
    static native void setDrcPhysical(int w, int h);
    static native float drcPictureAspect();
    static native float drcScreen();
    static native void drcCover(int state);
    static native int drcReady();
    static native boolean gameShown();
    static native void setDrcBack(int rgb);
    static native int drcFade();
    static native int drcCovered();
    static native int drcCut();
    static native int levelEntry(float[] circleFoldTearTravelShown);
    static native String[] levelSceneLayers(String gameDir, String level);
    static native byte[] levelSceneTexture(String gameDir, String layer, boolean torn, int[] size);

    static native int levelCourse();
    static native float drcTitleLift();
    static native int drcTitle();
    static native boolean canLeaveLevel();
    static native float[] cutStart();
    static native float[] cutLine(boolean back);
    static native boolean gameMenu();
    static native int easySelect();
    static native String menuSign();
    static native long levelPageOpen(LevelHud.Rooms rooms, String gameDir, String folder, String fonts, String language, boolean all, String[] signs, String[] names, int corner, float least);
    static native void levelPageClose(long page);
    static native void levelRoomsLook(LevelHud.Rooms rooms);  // null: the map is off
    static native int levelPageStep(long page, int w, int h);
    static native float[] levelPageDraw(long page, float seconds);
    static native float[] levelPageButton(long page, boolean game, boolean down, float l, float t, float w, float h);
    static native boolean levelPageImage(long page, int id, int[] size, android.graphics.Bitmap into);
    static native void levelPageSpare(long page);
    static native void levelPageSpots(long page, float[] gameSettingsFreeUnitSizeExpired);
    static native int levelPageTouch(long page, int action, float x, float y);
    static native void levelPageFingers(long page, float[] xy, int fingers);
    static native boolean levelPageDo(long page, int action, float a, float b);
    static native float levelPagePad(long page, boolean ready, int width, float seconds, boolean below);
    static native void levelMapClose();
    static native void setDrcTouch(boolean down, float u, float v);
    static native void setPaused(boolean paused);
    static native void setMenuPause(boolean on);
    static native void setButtonMarks(String marks, int style);

    static native void setOption(String name, int value);

    static native int getOption(String name);


    static native String[] saveSlotInfo(int slot);
    static native String saveKey(String saveDir);
    static native void saveState(int slot);
    static native boolean deleteState(int slot);
    static native boolean keepSave(String saveDir, String home);
    static native int[] aboutSave(String dir);
    static native boolean sameSave(String one, String other);
    static native boolean roomForSaves(String saveDir, String home);
    static native void loadState(int slot, boolean keepMoment);  // keepMoment: into BEFORE_SLOT, else not loaded
    static native void setStartHold(boolean on);
    static native int startHoldState();

    static native void saveStateOnLeave();
    static native int stateWritesPending();
    static native boolean saveWriting();
    static native int saveFailures();
    static native int leaveStateOutcome();
    static native int[] saveStateResult();
    static native void applyFrameGen(boolean on, String dll, boolean quality, float flowScale, int multiplier, boolean uiDetection);
    static native float[] perfStats();
    static native String[] updateAddresses();
    static native boolean updateAllowed(String url);
    static native String updateTag(String page);
    static native boolean updateNewer(String version, String than);
    static native byte[] updateFind(byte[] json, String own, boolean pre);
    static native long updateAgainAt(long now, long retryAfter, long remaining, long reset);

    @SuppressWarnings("unused")
    static void rumble(byte[] pattern, int bits) {
        MainActivity a = MainActivity.instance;
        if (a != null) a.rumbler().pattern(pattern, bits);
    }

    static final int STATE_OFF_TV = 128, STATE_GAME_MENU = 4, STATE_CHOOSING = 32, STATE_SETTINGS = 1024, STATE_FADING = 2048, STATE_WORLD_MAP = 4096, STATE_LOOKING = 8192, STATE_CUT_LINE = 32768, STATE_CARDS_LEAVING = 65536, STATE_CUT_TOP = 131072, STATE_FAST = 262144, STATE_FAST_HINT = 524288, STATE_FILM = 1048576;
    static volatile int gameState;

    @SuppressWarnings("unused")
    static void gameStateChanged(int state) {
        gameState = state;
        MainActivity a = MainActivity.instance;
        if (a != null) a.runOnUiThread(a::gameStateChanged);
    }

    static volatile boolean levelMapOpen;

    @SuppressWarnings("unused")
    static void levelMapOpened(boolean open) {
        levelMapOpen = open;
        MainActivity a = MainActivity.instance;
        if (a != null) a.runOnUiThread(a::levelMapOpened);
    }

    static volatile float[] menuChoice;

    @SuppressWarnings("unused")
    static void menuChoice(boolean on, float left, float top, float right, float bottom) {
        menuChoice = on ? new float[] {left, top, right, bottom} : null;
        MainActivity a = MainActivity.instance;
        if (a != null) a.runOnUiThread(a::showMenuChoice);
    }

    @SuppressWarnings("unused")
    static void openManual(String link) {
        MainActivity a = MainActivity.instance;
        if (a != null) a.runOnUiThread(() -> a.showManual(link));
    }

    @SuppressWarnings("unused")
    static void micListening(boolean on) {
        MainActivity a = MainActivity.instance;
        if (a != null) a.runOnUiThread(() -> a.micListening(on));
    }
}
