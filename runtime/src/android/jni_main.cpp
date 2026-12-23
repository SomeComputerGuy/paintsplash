#include <android/bitmap.h>
#include <android/native_window_jni.h>
#include <jni.h>
#include <dirent.h>
#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <climits>
#include <cmath>
#include <cstring>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "../build_info.h"
#include "../audio_out.h"
#include "../disc/wua.h"
#include "game_check.h"
#include "../gameid.h"
#include "../state_id.h"
#include "../state_save_mark.h"
#include "../crash_info.h"
#include "../cut_top.h"
#include "../drc_shown.h"
#include "../drc_turn.h"
#include "../level.h"
#include "../title_view.h"
#include "../game_menu.h"
#include "../game_state.h"
#include "../menu_pad.h"
#include "../one_picture.h"
#include "../gx2/gx2.h"
#include "../input.h"
#include "../packs.h"
#include "../platform.h"
#include "../release.h"
#include "../runtime.h"
#include "../savestate.h"
#include "../vk/lsfg.h"
#include "../vk/vk_window.h"
#include "jni_bridge.h"
#include "level_map.h"
#include "level_scene.h"
#include "menu_bg.h"
#include "recomp_table.h"
#include "ui_icons.h"

namespace gfx {
bool aniso_enabled();
void set_aniso(bool v);
bool vsync();
void set_drc_window_fps(int fps);
void set_tvout_window_fps(int fps);
void set_drc_window_tv(bool on);
void set_vsync(bool v);
int bloom_strength();
void set_bloom_strength(int pct);
bool distant_shadows();
void set_distant_shadows(bool v);
bool edge_smoothing();
void set_edge_smoothing(bool v);
bool depth_of_field();
void set_depth_of_field(bool v);
void request_capture();
}  // namespace gfx
bool fs_save_busy(std::chrono::steady_clock::time_point now);
int fs_save_failures();

void run_selftest();  // selftest.cpp

namespace {
// issue #70: earlier builds made the save folders 0755 (drwxr-s--- under Android's umask), so a sync tool running as
// another app with the storage group (Syncthing in Termux) could read the saves but not write them. Each start opens
// this app's own folders and files in save/ and states/ to the group. A folder is not chmod-ed: the app is not in
// the storage group, so the kernel would drop the setgid bit (new files would then miss the group); it is made anew
// instead (mkdir takes the parent's group and setgid bit, umask 0007 gives rwx to the group), its entries moved in.
std::vector<std::string> dir_entries(const std::string& d) {
    std::vector<std::string> out;
    if (DIR* dir = opendir(d.c_str())) {
        while (dirent* e = readdir(dir))
            if (strcmp(e->d_name, ".") && strcmp(e->d_name, "..")) out.push_back(e->d_name);
        closedir(dir);
    }
    return out;
}

void open_to_group(const std::string& path, bool parent_sgid, int depth) {
    struct stat st;
    std::string fresh = path + ".group";
    if (lstat(fresh.c_str(), &st) == 0 && S_ISDIR(st.st_mode)) {  // an earlier start stopped half-way: finish it
        if (lstat(path.c_str(), &st) == 0)
            for (const std::string& e : dir_entries(path)) rename((path + "/" + e).c_str(), (fresh + "/" + e).c_str());
        rmdir(path.c_str());
        rename(fresh.c_str(), path.c_str());
    }
    if (lstat(path.c_str(), &st) != 0) return;
    if (st.st_uid != getuid()) {  // another app's (a sync tool's or adb's): can the game use it?
        LOG("[boot] %s belongs to uid %u (mode %o): this app can%s read it, can%s write it", path.c_str(),
            (unsigned)st.st_uid, (unsigned)(st.st_mode & 07777), access(path.c_str(), R_OK) == 0 ? "" : "not",
            access(path.c_str(), W_OK) == 0 ? "" : "not");
        if (!S_ISDIR(st.st_mode)) return;
    }
    if (S_ISREG(st.st_mode)) {
        // read for others too: a sync tool's copy (same mode, its uid) must stay readable for this app
        if ((st.st_mode & 0664) != 0664) chmod(path.c_str(), (st.st_mode & 07777) | 0664);
        return;
    }
    if (!S_ISDIR(st.st_mode) || depth > 8) return;
    bool ok = st.st_uid != getuid() ||  // another app's folder: only looked into
              ((st.st_mode & S_IRWXG) == S_IRWXG && (!parent_sgid || (st.st_mode & S_ISGID)));
    if (!ok && mkdir(fresh.c_str(), 0777) == 0) {
        bool moved = true;
        for (const std::string& e : dir_entries(path))
            moved = rename((path + "/" + e).c_str(), (fresh + "/" + e).c_str()) == 0 && moved;
        if (moved && rmdir(path.c_str()) == 0 && rename(fresh.c_str(), path.c_str()) == 0) {
            LOG("[boot] %s made anew, open to the storage group (#70)", path.c_str());
            lstat(path.c_str(), &st);
        } else {
            for (const std::string& e : dir_entries(fresh)) rename((fresh + "/" + e).c_str(), (path + "/" + e).c_str());
            rmdir(fresh.c_str());
            LOG("[boot] %s: could not make it anew for the storage group", path.c_str());
        }
    }
    for (const std::string& e : dir_entries(path))
        if (e.size() < 6 || e.compare(e.size() - 6, 6, ".group")) open_to_group(path + "/" + e, st.st_mode & S_ISGID, depth + 1);
}

void open_save_folders_to_group() {
    const std::string& s = config::save_dir;
    std::string parent = s.substr(0, s.find_last_of('/'));
    struct stat st;
    bool sgid = stat(parent.c_str(), &st) == 0 && (st.st_mode & S_ISGID);
    open_to_group(s, sgid, 0);
    open_to_group(parent + "/states", sgid, 0);
}

JavaVM* g_vm = nullptr;
jclass g_native_class = nullptr;
jmethodID g_request_text = nullptr;
jmethodID g_rumble = nullptr, g_rumble_hold = nullptr, g_open_manual = nullptr, g_mic_listening = nullptr, g_game_state = nullptr, g_menu_choice = nullptr;
std::atomic<bool> g_started{false};

std::string jstr(JNIEnv* env, jstring s) {
    if (!s) return {};
    const char* c = env->GetStringUTFChars(s, nullptr);
    std::string r = c;
    env->ReleaseStringUTFChars(s, c);
    return r;
}

// a JNIEnv for the calling thread (attached for the thread's lifetime)
JNIEnv* env_for_thread() {
    JNIEnv* env = nullptr;
    if (g_vm->GetEnv((void**)&env, JNI_VERSION_1_6) == JNI_OK) return env;
    if (g_vm->AttachCurrentThread(&env, nullptr) != JNI_OK) return nullptr;
    static thread_local struct Detach {
        ~Detach() { g_vm->DetachCurrentThread(); }
    } detach;
    return env;
}
}  // namespace

namespace jni {
bool request_text_input(const std::u16string& initial, int maxLen) {
    JNIEnv* env = env_for_thread();
    if (!env || !g_request_text) return false;
    jstring s = env->NewString((const jchar*)initial.data(), (jsize)initial.size());
    env->CallStaticVoidMethod(g_native_class, g_request_text, s, (jint)maxLen);
    env->DeleteLocalRef(s);
    if (env->ExceptionCheck()) {
        env->ExceptionClear();
        return false;
    }
    return true;
}

void rumble(const uint8_t* pattern, int bits) {
    JNIEnv* env = env_for_thread();
    if (!env || !g_rumble) return;
    int bytes = bits > 0 && pattern ? (bits + 7) / 8 : 0;
    jbyteArray a = env->NewByteArray(bytes);
    if (bytes) env->SetByteArrayRegion(a, 0, bytes, (const jbyte*)pattern);
    env->CallStaticVoidMethod(g_native_class, g_rumble, a, (jint)(bytes ? bits : 0));
    env->DeleteLocalRef(a);
    if (env->ExceptionCheck()) env->ExceptionClear();
}

void rumble_hold(bool on) {
    JNIEnv* env = env_for_thread();
    if (!env || !g_rumble_hold) return;
    env->CallStaticVoidMethod(g_native_class, g_rumble_hold, (jboolean)on);
    if (env->ExceptionCheck()) env->ExceptionClear();
}

void open_manual(const std::string& link) {
    JNIEnv* env = env_for_thread();
    if (!env || !g_open_manual) return;
    jstring s = env->NewStringUTF(link.c_str());
    env->CallStaticVoidMethod(g_native_class, g_open_manual, s);
    env->DeleteLocalRef(s);
    if (env->ExceptionCheck()) env->ExceptionClear();
}

void mic_listening(bool on) {
    JNIEnv* env = env_for_thread();
    if (!env || !g_mic_listening) return;
    env->CallStaticVoidMethod(g_native_class, g_mic_listening, (jboolean)on);
    if (env->ExceptionCheck()) env->ExceptionClear();
}

static std::atomic<uint32_t> g_told_state{0};

static void game_state_changed(uint32_t state) {
    g_told_state = state;
    JNIEnv* env = env_for_thread();
    if (!env || !g_game_state) return;
    env->CallStaticVoidMethod(g_native_class, g_game_state, (jint)state);
    if (env->ExceptionCheck()) env->ExceptionClear();
}

static void menu_choice(const menu_pad::Shown& s) {
    JNIEnv* env = env_for_thread();
    if (!env || !g_menu_choice) return;
    env->CallStaticVoidMethod(g_native_class, g_menu_choice, (jboolean)s.on, s.box.x0, s.box.y0, s.box.x1, s.box.y1);
    if (env->ExceptionCheck()) env->ExceptionClear();
}
}  // namespace jni

extern "C" JNIEXPORT jint JNI_OnLoad(JavaVM* vm, void*) {
    g_vm = vm;
    JNIEnv* env = nullptr;
    if (vm->GetEnv((void**)&env, JNI_VERSION_1_6) != JNI_OK) return JNI_ERR;
    jclass c = env->FindClass("io/github/somecomputerguy/paintsplash/Native");
    if (!c) return JNI_ERR;
    g_native_class = (jclass)env->NewGlobalRef(c);
    g_request_text = env->GetStaticMethodID(c, "requestTextInput", "(Ljava/lang/String;I)V");
    g_rumble = env->GetStaticMethodID(c, "rumble", "([BI)V");
    g_rumble_hold = env->GetStaticMethodID(c, "rumbleHold", "(Z)V");
    g_open_manual = env->GetStaticMethodID(c, "openManual", "(Ljava/lang/String;)V");
    g_mic_listening = env->GetStaticMethodID(c, "micListening", "(Z)V");
    g_game_state = env->GetStaticMethodID(c, "gameStateChanged", "(I)V");
    game_state::set_listener(jni::game_state_changed);
    g_menu_choice = env->GetStaticMethodID(c, "menuChoice", "(ZFFFF)V");
    menu_pad::set_listener(jni::menu_choice);
    return JNI_VERSION_1_6;
}

#define JNI_FN(ret, name) extern "C" JNIEXPORT ret JNICALL Java_io_github_somecomputerguy_paintsplash_Native_##name

namespace ax {  // hle/ax.cpp
void set_remote_audio(int bits);
int take_remote_audio(int stream, int16_t* out, int maxFrames);
}

// null if `gameDir` holds the executable this build was recompiled from, else a message

JNI_FN(jstring, checkGame)(JNIEnv* env, jclass, jstring gameDir) {
    std::string path = gameid::game_rpx_path(jstr(env, gameDir));
    FILE* f = fopen(path.c_str(), "rb");
    if (!f) return env->NewStringUTF(("cannot open " + path).c_str());
    uint8_t h[0x1C];
    size_t n = fread(h, 1, sizeof h, f);
    fclose(f);
    if (n != sizeof h || memcmp(h, "\x7F" "ELF", 4) != 0) return env->NewStringUTF((path + " is not an RPX executable").c_str());
    uint32_t entry = gameid::entry_of((const char*)h);
#ifdef PAINTSPLASH_DEVICE_RECOMP
    if (!release::known_entry(entry) && !gameid::by_sha256(gameid::sha256_file(path))) return env->NewStringUTF((path + " is not a supported version of the game").c_str());
#else
    std::string sha = gameid::sha256_file(path);
    if (!gameid::by_sha256(sha) && entry != g_recomp_entry_point) return env->NewStringUTF((path + " does not match the recompiled code in this build").c_str());
#endif
    return nullptr;
}

JNI_FN(jlong, stateGameId)(JNIEnv* env, jclass, jstring gameDir) {
    return (jlong)gameid::state_id(jstr(env, gameDir));
}

JNI_FN(jstring, gameRelease)(JNIEnv* env, jclass, jstring gameDir) {
    const std::string dir = jstr(env, gameDir);
    std::string path = gameid::game_rpx_path(dir);
    const gameid::Build* build = gameid::by_sha256(gameid::sha256_file(path));
    if (!build) {
        FILE* f = fopen(path.c_str(), "rb");
        uint8_t h[0x1C] = {};
        if (f) {
            fread(h, 1, sizeof h, f);
            fclose(f);
        }
        build = gameid::by_entry(gameid::entry_of((const char*)h));
    }
    if (!build) return env->NewStringUTF("");
    return env->NewStringUTF(release::name_of(gameid::dump_release(build->releaseId, gameid::title_id(dir))));
}

// the crash log's context from the app ("app": version, device, settings), see crash_info.h
JNI_FN(void, setCrashInfo)(JNIEnv* env, jclass, jstring section, jstring text) {
    crash_info::set(jstr(env, section), jstr(env, text));
}

// About > Share game log's header: the GPU and its driver, how long the game ran and where it is,
// then the crash log's context (app, game release, code, env, options set while running)
int run_place(char* buf, int cap);  // main.cpp
JNI_FN(jstring, reportInfo)(JNIEnv* env, jclass) {
    char place[192];
    run_place(place, sizeof place);
    const char* gpu = gfx::gpu_name();
    std::string s = std::string("  GPU ") + (*gpu ? gpu : "(renderer not started)") + ", driver " + gfx::driver_info() + "\n  " +
                    place + "\n" + crash_info::text();
    return env->NewStringUTF(s.c_str());
}

JNI_FN(jstring, buildCommit)(JNIEnv* env, jclass) { return env->NewStringUTF(build::commit()); }


// sound for another device (PadHost): stream 1 the TV sound, 2 the GamePad-only sounds; interleaved stereo frames
// into `out` (at most its length / 2), the number taken
JNI_FN(jint, takeRemoteAudio)(JNIEnv* env, jclass, jint stream, jshortArray out) {
    jsize len = env->GetArrayLength(out);
    jshort* p = env->GetShortArrayElements(out, nullptr);
    if (!p) return 0;
    int n = ax::take_remote_audio(stream, p, len / 2);
    env->ReleaseShortArrayElements(out, p, 0);
    return n;
}

// the licenses of everything in the APK (assembled by CMakeLists.txt)
extern "C" const char paintsplash_licenses[], paintsplash_licenses_end[];
JNI_FN(jboolean, extractUiFont)(JNIEnv* env, jclass, jstring gameDir, jstring outDir, jstring font) {
    return ui_icons::extract_font(jstr(env, gameDir), jstr(env, outDir), jstr(env, font));
}

JNI_FN(jint, extractUiTextures)(JNIEnv* env, jclass, jstring gameDir, jstring outDir, jobjectArray files, jobjectArray textures) {
    std::vector<ui_icons::Request> req;
    jsize n = env->GetArrayLength(files);
    for (jsize i = 0; i < n; i++) {
        auto f = (jstring)env->GetObjectArrayElement(files, i), t = (jstring)env->GetObjectArrayElement(textures, i);
        req.push_back({jstr(env, f), jstr(env, t)});
        env->DeleteLocalRef(f);
        env->DeleteLocalRef(t);
    }
    return ui_icons::extract(jstr(env, gameDir), jstr(env, outDir), req);
}

JNI_FN(jobjectArray, levelSceneLayers)(JNIEnv* env, jclass, jstring gameDir, jstring level) {
    const auto all = level_scene::layers(jstr(env, gameDir), jstr(env, level));
    jobjectArray out = env->NewObjectArray((jsize)all.size(), env->FindClass("java/lang/String"), nullptr);
    for (size_t i = 0; out && i < all.size(); i++) env->SetObjectArrayElement(out, (jsize)i, env->NewStringUTF(all[i].c_str()));
    return out;
}

JNI_FN(jbyteArray, levelSceneTexture)(JNIEnv* env, jclass, jstring gameDir, jstring layer, jboolean torn, jintArray size) {
    uint32_t w = 0, h = 0;
    std::vector<uint8_t> px;
    if (!level_scene::texture(jstr(env, gameDir), jstr(env, layer), torn, w, h, px)) return nullptr;
    const jint wh[2] = {(jint)w, (jint)h};
    env->SetIntArrayRegion(size, 0, 2, wh);
    jbyteArray out = env->NewByteArray((jsize)(w * h * 4));
    if (out) env->SetByteArrayRegion(out, 0, (jsize)(w * h * 4), (const jbyte*)px.data());
    return out;
}

JNI_FN(jboolean, buildMenuBackground)(JNIEnv* env, jclass, jstring gameDir, jstring outDir, jint width, jint height) {
    return menu_bg::build(jstr(env, gameDir), jstr(env, outDir), width, height);
}

JNI_FN(jboolean, buildMenuArt)(JNIEnv* env, jclass, jstring gameDir, jstring outDir) {
    return menu_bg::build_art(jstr(env, gameDir), jstr(env, outDir));
}

JNI_FN(jboolean, buildMenuLineup)(JNIEnv* env, jclass, jstring gameDir, jstring outDir) {
    return menu_bg::build_lineup(jstr(env, gameDir), jstr(env, outDir));
}

JNI_FN(jboolean, buildDrcArt)(JNIEnv* env, jclass, jstring gameDir, jstring outDir) {
    return menu_bg::build_drc_art(jstr(env, gameDir), jstr(env, outDir));
}

JNI_FN(jboolean, readMenuImage)(JNIEnv* env, jclass, jstring file, jobject bitmap, jintArray box) {
    AndroidBitmapInfo info;
    void* px;
    if (AndroidBitmap_getInfo(env, bitmap, &info) != ANDROID_BITMAP_RESULT_SUCCESS || info.format != ANDROID_BITMAP_FORMAT_RGBA_8888 ||
        AndroidBitmap_lockPixels(env, bitmap, &px) != ANDROID_BITMAP_RESULT_SUCCESS)
        return false;
    int seen[4];
    bool ok = menu_bg::read(jstr(env, file), info.width, info.height, (uint8_t*)px, info.stride, seen);
    AndroidBitmap_unlockPixels(env, bitmap);
    if (ok) env->SetIntArrayRegion(box, 0, 4, seen);
    return ok;
}

JNI_FN(jstring, licenses)(JNIEnv* env, jclass) {
    return env->NewStringUTF(std::string(paintsplash_licenses, paintsplash_licenses_end).c_str());
}

// null if `path` is a Lossless.dll usable for frame generation, else why not
JNI_FN(jstring, checkFrameGenDll)(JNIEnv* env, jclass, jstring path) {
    std::string err = gfx::fg::check_dll(jstr(env, path));
    return err.empty() ? nullptr : env->NewStringUTF(err.c_str());
}

// true if `path` is a usable Lossless.dll whose shaders are a version this build was tested with
JNI_FN(jboolean, frameGenDllTested)(JNIEnv* env, jclass, jstring path) {
    bool tested = false;
    return gfx::fg::check_dll(jstr(env, path), &tested).empty() && tested;
}

// why frame generation couldn't start ("" if it runs or is off)
JNI_FN(jboolean, frameGenRiskyGpu)(JNIEnv*, jclass) { return gfx::fg::risky_gpu(); }
JNI_FN(void, setFrameGenRiskAccepted)(JNIEnv*, jclass, jboolean on) { gfx::fg::set_risk_accepted(on); }
JNI_FN(jstring, frameGenError)(JNIEnv* env, jclass) { return env->NewStringUTF(gfx::fg::last_error().c_str()); }

// the running GPU driver ("" until the renderer has started)
JNI_FN(jstring, gpuDriverInfo)(JNIEnv* env, jclass) { return env->NewStringUTF(gfx::driver_info()); }
// the GPU's name as Vulkan reports it ("" until the renderer has started)
JNI_FN(jstring, gpuName)(JNIEnv* env, jclass) { return env->NewStringUTF(gfx::gpu_name()); }
JNI_FN(jboolean, gpuDriverFellBack)(JNIEnv*, jclass) { return gfx::driver_fallback(); }
JNI_FN(jlongArray, cacheProgress)(JNIEnv* env, jclass) {
    uint64_t p[4];
    gfx::cache_progress(p);
    jlongArray a = env->NewLongArray(4);
    jlong v[4] = {(jlong)p[0], (jlong)p[1], (jlong)p[2], (jlong)p[3]};
    env->SetLongArrayRegion(a, 0, 4, v);
    return a;
}

static std::atomic<uint64_t> g_extract_done{0}, g_extract_total{0};
static std::atomic<bool> g_extract_cancel{false};

static bool first_files(JNIEnv* env, const disc::Archive& wua, const std::string& outDir, jobjectArray more) try {
    std::vector<std::string> names;
    for (jsize i = 0, n = env->GetArrayLength(more); i < n; i++) {
        auto s = (jstring)env->GetObjectArrayElement(more, i);
        names.push_back(jstr(env, s));
        env->DeleteLocalRef(s);
    }
    return wua.extract_some(outDir, [&](const std::string& path) {
        return menu_bg::setup_file(path) || std::find(names.begin(), names.end(), path) != names.end();
    }, [] { return g_extract_cancel.load(); });
} catch (const std::exception&) {
    return false;
}

static void compile_early(const std::string& gameDir, const std::string& codeDir);

JNI_FN(jlong, archiveSpace)(JNIEnv*, jclass, jint fd) {
    disc::Archive wua;
    std::string err;
    return wua.open(fd, err) ? (jlong)wua.space() : 0;
}
JNI_FN(jstring, extractArchive)(JNIEnv* env, jclass, jint fd, jstring outDir, jstring artDir, jobjectArray artFiles, jobject artReady, jstring codeDir) {
    g_extract_done = 0;
    g_extract_total = 0;
    g_extract_cancel = false;
    disc::Archive wua;
    std::string err;
    bool ok = wua.open(fd, err);
    if (ok) {
        LOG("[wua] title %s, %zu files: checking and extracting the archive", wua.title_id().c_str(), wua.files().size());
        auto isCode = [](const std::string& path) { return path.rfind("code/", 0) == 0 || path == "meta/meta.xml"; };
        if (wua.extract_some(jstr(env, outDir), isCode, [] { return g_extract_cancel.load(); })) compile_early(jstr(env, outDir), jstr(env, codeDir));
        if (artDir && first_files(env, wua, jstr(env, artDir), artFiles)) {
            wua.extract_some(jstr(env, outDir), [](const std::string& path) { return path == "content/sound/stream/BGM_SYS_Title_aac.aac"; }, [] { return g_extract_cancel.load(); });
            env->CallVoidMethod(artReady, env->GetMethodID(env->GetObjectClass(artReady), "run", "()V"));
            env->ExceptionClear();
        }
        auto t0 = std::chrono::steady_clock::now();
        ok = wua.extract(jstr(env, outDir), [](uint64_t done, uint64_t total) {
            g_extract_done = done;
            g_extract_total = total;
            return !g_extract_cancel.load();
        }, err);
        LOG("[wua] %s after %.1f s", ok ? "extracted" : "stopped", std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count());
    }
    close(fd);
    if (!ok) LOG("[wua] extraction failed: %s", err.c_str());
    return ok ? nullptr : env->NewStringUTF(err.c_str());
}
JNI_FN(jlongArray, extractProgress)(JNIEnv* env, jclass) {
    jlong v[2] = {(jlong)g_extract_done.load(), (jlong)g_extract_total.load()};
    jlongArray a = env->NewLongArray(2);
    env->SetLongArrayRegion(a, 0, 2, v);
    return a;
}
JNI_FN(void, extractCancel)(JNIEnv*, jclass) { g_extract_cancel = true; }

static std::atomic<uint64_t> g_check_done{0}, g_check_total{0};
static std::atomic<bool> g_check_cancel{false};

JNI_FN(jintArray, checkFiles)(JNIEnv* env, jclass, jstring gameDir, jboolean read) {
    g_check_done = 0;
    g_check_total = 0;
    g_check_cancel = false;
    auto t0 = std::chrono::steady_clock::now();
    game_check::Result r = game_check::check(jstr(env, gameDir), read, [](uint64_t done, uint64_t total) {
        g_check_done = done;
        g_check_total = total;
        return !g_check_cancel.load();
    });
    LOG("[files] %s in %.2f s: %u listed, %u missing, %u damaged, %u changed%s%s%s", read ? "read" : "looked up",
        std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count(), r.listed, r.missing, r.damaged, r.changed,
        r.list ? "" : ", no list", r.known ? "" : ", unknown version", r.cancelled ? ", stopped" : "");
    for (const std::string& n : r.names) LOG("[files] missing or damaged: %s", n.c_str());
    jint v[7] = {r.list, r.known ? r.same : r.changed == 0, r.cancelled, (jint)r.listed, (jint)r.missing, (jint)r.damaged, (jint)r.changed};
    jintArray a = env->NewIntArray(7);
    env->SetIntArrayRegion(a, 0, 7, v);
    return a;
}
JNI_FN(jlongArray, checkProgress)(JNIEnv* env, jclass) {
    jlong v[2] = {(jlong)g_check_done.load(), (jlong)g_check_total.load()};
    jlongArray a = env->NewLongArray(2);
    env->SetLongArrayRegion(a, 0, 2, v);
    return a;
}
JNI_FN(void, checkCancel)(JNIEnv*, jclass) { g_check_cancel = true; }
#ifdef PAINTSPLASH_DEVICE_RECOMP
#include <sys/sysinfo.h>

#include "../recomp/compile.h"
#include "../recomp/locals.h"
extern "C" const char paintsplash_ops_bc[], paintsplash_ops_bc_end[];

#include "../recomp/loader.h"

static std::atomic<size_t> g_compile_done{0}, g_compile_total{0};
static std::atomic<unsigned> g_compile_progress{0};
static std::atomic<bool> g_compile_cancel{false};
// recompiles the game with LLVM on the device into `outDir`, logging time and memory; "" or why not. `features` /
// `tune`: for another device's CPU (its cpuFeatures / cpuModel), "" for this one
static std::string compile_code(const std::string& gameDir, const std::string& outDir, std::vector<std::string>& objects,
                                 const std::string& features = "", const std::string& tune = "") {
    recomp::CompileOptions opt;
    opt.rpxPath = gameid::game_rpx_path(gameDir);
    opt.opsBitcode.assign(paintsplash_ops_bc, paintsplash_ops_bc_end);
    opt.outDir = outDir;
    opt.baseKey = recomp::code_base_key(opt.rpxPath, features);
    opt.features = features;
    opt.tune = tune;
    opt.jobs = recomp::choose_jobs(std::thread::hardware_concurrency());
    if (const char* j = getenv("PAINTSPLASH_RECOMPILE_JOBS")) {
        long jn = strtol(j, nullptr, 10);
        if (jn > 0) opt.jobs = (unsigned)(jn > INT_MAX ? INT_MAX : jn);
    }
    if (const char* o = getenv("PAINTSPLASH_RECOMPILE_OPT")) opt.optLevel = atoi(o);
    g_compile_done = 0;
    g_compile_total = 0;
    g_compile_progress = 0;
    opt.progress = &g_compile_progress;
    opt.modulesDone = &g_compile_done;
    opt.modulesTotal = &g_compile_total;
    opt.cancel = &g_compile_cancel;
    std::atomic<long> peak{0};
    opt.peakKB = &peak;
    std::atomic<bool> finished{false};
    std::thread progress([&] {
        for (int t = 0; !finished; t++) {
            std::this_thread::sleep_for(std::chrono::milliseconds(100));
            if (t % 100 != 99) continue;
            LOG("[recomp] %zu of %zu modules done, peak memory %ld MB", g_compile_done.load(), g_compile_total.load(), peak.load() / 1024);
        }
    });
    LOG("[recomp] compiling at -O%d with up to %u jobs", opt.optLevel, opt.jobs);
    recomp::CompileResult res;
    std::string err;
    bool ok = recomp::compile_game_killable(opt, res, err);
    finished = true;
    progress.join();
    objects = res.objects;
    if (err == "cancelled") {
        LOG("[recomp] cancelled: %zu of %zu modules compiled now in %.1f s with %u jobs, peak memory %ld MB", res.compiled, (size_t)g_compile_total.load(),
            res.seconds, res.jobs, peak.load() / 1024);
        return err;
    }
    LOG("[recomp] %s: %zu functions, %zu modules (%zu compiled now), %zu instructions in %.1f s with %u jobs, peak memory %ld MB; registers in locals: %zu "
        "functions, %zu kept in the struct (%s)%s%s", ok ? "done" : "FAILED", res.functions, res.modules, res.compiled, res.instructions, res.seconds,
        res.jobs, peak.load() / 1024, res.localized, res.localFallback, recomp::code_switches().c_str(), ok ? "" : ": ", ok ? "" : err.c_str());
    return ok ? "" : err.empty() ? "failed" : err;
}
#endif


#ifdef PAINTSPLASH_DEVICE_RECOMP
// ---- the game code, compiled on the device (runtime/src/recomp): the app checks the cache
// before starting and runs the compile on a Java thread with a progress screen

// true if the game code has to be compiled (first start, new APK or game files)
JNI_FN(jboolean, needsCompile)(JNIEnv* env, jclass, jstring gameDir, jstring codeDir) {
    packs::init(jstr(env, gameDir));  // mod packs change the code (packs.h)
    std::string key = recomp::code_cache_key(gameid::game_rpx_path(jstr(env, gameDir)));
    if (!recomp::code_cache_ready(jstr(env, codeDir), key)) return true;
    g_compile_cancel = true;
    return false;
}

struct EarlyCompile {
    std::string key, err;
    std::vector<std::string> objects;
    std::thread thread;
    bool join(const std::string& want) {
        if (!thread.joinable()) return false;
        if (want != key) g_compile_cancel = true;
        thread.join();
        return want == key;
    }
};
static EarlyCompile& g_early = *new EarlyCompile;
static std::mutex g_early_mu;

static void compile_early(const std::string& gameDir, const std::string& codeDir) {
    std::lock_guard<std::mutex> lk(g_early_mu);
    g_early.join("");
    packs::init(gameDir);
    g_early.key = recomp::code_cache_key(gameid::game_rpx_path(gameDir));
    if (g_early.key.empty() || recomp::code_cache_ready(codeDir, g_early.key)) return;
    recomp::begin_code_cache(codeDir);
    g_compile_cancel = false;
    g_early.thread = std::thread([gameDir, codeDir] { g_early.err = compile_code(gameDir, codeDir, g_early.objects); });
}

// null when done, else why not ("cancelled" after compileCancel); resumes an interrupted compile
JNI_FN(jstring, compileGame)(JNIEnv* env, jclass, jstring gameDir, jstring codeDir) {
    std::string game = jstr(env, gameDir), dir = jstr(env, codeDir);
    packs::init(game);
    std::string key = recomp::code_cache_key(gameid::game_rpx_path(game));
    if (key.empty()) return env->NewStringUTF("cannot read the game executable");
    std::lock_guard<std::mutex> lk(g_early_mu);
    const bool stopped = g_compile_cancel, early = g_early.join(key);
    if (early && g_compile_cancel && !stopped) return env->NewStringUTF("cancelled");
    recomp::begin_code_cache(dir);
    g_compile_cancel = false;
    std::vector<std::string> objects;
    std::string err;
    if (early && g_early.err.empty() && recomp::finish_code_cache(dir, key, g_early.objects, err) && recomp::code_cache_ready(dir, key)) return nullptr;
    err = compile_code(game, dir, objects);
    if (err.empty()) recomp::finish_code_cache(dir, key, objects, err);
    return err.empty() ? nullptr : env->NewStringUTF(err.c_str());
}

// {work done, all work (0 until known)}
JNI_FN(jlongArray, compileProgress)(JNIEnv* env, jclass) {
    jlong v[2] = {(jlong)g_compile_progress.load(), g_compile_total ? 10000 : 0};
    jlongArray a = env->NewLongArray(2);
    env->SetLongArrayRegion(a, 0, 2, v);
    return a;
}

JNI_FN(void, compileCancel)(JNIEnv*, jclass) {
    LOG("[recomp] stop requested");
    g_compile_cancel = true;
}

// ---- the game code for another device (PadActivity: a phone prepares it for a TV): that device's CPU features
// and model, and the compile with them into a code cache of their own (the plain game: no mod packs)
JNI_FN(jstring, cpuFeatures)(JNIEnv* env, jclass) { return env->NewStringUTF(recomp::host_features().c_str()); }

JNI_FN(jstring, cpuModel)(JNIEnv* env, jclass) { return env->NewStringUTF(recomp::host_cpu_model().c_str()); }

JNI_FN(jstring, compileGameFor)(JNIEnv* env, jclass, jstring gameDir, jstring codeDir, jstring features, jstring tune) {
    std::string game = jstr(env, gameDir), dir = jstr(env, codeDir), feat = jstr(env, features);
    if (feat.empty()) return env->NewStringUTF("no CPU features");
    std::string key = recomp::code_cache_key(gameid::game_rpx_path(game), feat);
    if (key.empty()) return env->NewStringUTF("cannot read the game executable");
    recomp::begin_code_cache(dir);
    g_compile_cancel = false;
    std::vector<std::string> objects;
    LOG("[recomp] for another device: CPU features %s, model %s", feat.c_str(), jstr(env, tune).c_str());
    std::string err = compile_code(game, dir, objects, feat, jstr(env, tune));
    if (err.empty()) recomp::finish_code_cache(dir, key, objects, err);
    return err.empty() ? nullptr : env->NewStringUTF(err.c_str());
}
JNI_FN(jboolean, buildsGameCode)(JNIEnv*, jclass) { return true; }
#else
static void compile_early(const std::string&, const std::string&) {}
JNI_FN(jboolean, needsCompile)(JNIEnv*, jclass, jstring, jstring) { return false; }
JNI_FN(jstring, compileGame)(JNIEnv* env, jclass, jstring, jstring) { return env->NewStringUTF("not in this build"); }
JNI_FN(jlongArray, compileProgress)(JNIEnv* env, jclass) { return env->NewLongArray(2); }
JNI_FN(void, compileCancel)(JNIEnv*, jclass) {}
JNI_FN(jboolean, buildsGameCode)(JNIEnv*, jclass) { return false; }
JNI_FN(jstring, cpuFeatures)(JNIEnv* env, jclass) { return env->NewStringUTF(""); }  // (game code in the APK: none to prepare)
JNI_FN(jstring, cpuModel)(JNIEnv* env, jclass) { return env->NewStringUTF(""); }
JNI_FN(jstring, compileGameFor)(JNIEnv* env, jclass, jstring, jstring, jstring, jstring) { return env->NewStringUTF("not in this build"); }
#endif

// boots the runtime and starts the game (once per process)
JNI_FN(void, start)(JNIEnv* env, jclass, jstring gameDir, jstring saveDir, jstring cacheDir, jstring workDir) {
    if (g_started.exchange(true)) return;
#ifdef PAINTSPLASH_DEVICE_RECOMP
    if (getenv("PAINTSPLASH_RECOMPILE_TEST")) {
        // measuring the first-start compile instead of starting the game
        std::string cache = jstr(env, cacheDir);
        // (into a directory of its own: the code cache would already hold every module)
        std::string game = jstr(env, gameDir), dir = cache.substr(0, cache.find_last_of('/')) + "/codecache_test";
        std::thread([game, dir] {
            std::vector<std::string> objects;
            compile_code(game, dir, objects);
        }).detach();
        return;
    }
#endif
    config::game_dir = jstr(env, gameDir);
    config::save_dir = jstr(env, saveDir);
    config::cache_dir = jstr(env, cacheDir);
    config::code_dir = config::cache_dir.substr(0, config::cache_dir.find_last_of('/')) + "/codecache";
    // debug: the shader caches (records, SPIR-V, pipelines) in another folder, e.g. a fresh one to
    // measure a first start while the usual one stays as it is (the game code's cache stays)
    if (const char* e = getenv("PAINTSPLASH_SHADER_CACHE_DIR"); e && *e) config::cache_dir = e;
    std::string work = jstr(env, workDir);
    mkdir(config::save_dir.c_str(), 0777);  // umask decides: 0770, like the folders the Java side makes
    open_save_folders_to_group();
    mkdir(config::cache_dir.c_str(), 0755);
    // debug output (captures, dumps, trace files) goes to relative paths
    if (!work.empty()) {
        mkdir(work.c_str(), 0755);
        chdir(work.c_str());
    }
    if (getenv("PAINTSPLASH_SELFTEST")) {
        std::thread([] {
            platform::set_thread_name("selftest");
            mem::init();
            gfx::init();
            run_selftest();
        }).detach();
        return;
    }
    std::thread([] {
        platform::set_thread_name("boot");
        LOG("[boot] game %s, saves %s, caches %s", config::game_dir.c_str(), config::save_dir.c_str(), config::cache_dir.c_str());
        boot_runtime();
        gfx::init();
        start_game_thread();
    }).detach();
}

JNI_FN(void, surfaceChanged)(JNIEnv* env, jclass, jobject surface) {
    ANativeWindow* w = surface ? ANativeWindow_fromSurface(env, surface) : nullptr;
    gfx::set_window(w);
    if (w) ANativeWindow_release(w);  // the renderer holds its own reference
}

JNI_FN(void, surfaceDestroyed)(JNIEnv*, jclass) { gfx::set_window(nullptr); }

// the GamePad's own display (a second screen): its surface, or null when it goes away
JNI_FN(void, drcSurfaceChanged)(JNIEnv* env, jclass, jobject surface) {
    ANativeWindow* w = surface ? ANativeWindow_fromSurface(env, surface) : nullptr;
    gfx::set_drc_window(w);
    if (w) ANativeWindow_release(w);  // the renderer holds its own reference
}

JNI_FN(void, tvOutSurfaceChanged)(JNIEnv* env, jclass, jobject surface) {
    ANativeWindow* w = surface ? ANativeWindow_fromSurface(env, surface) : nullptr;
    gfx::set_tv_out_window(w);
    if (w) ANativeWindow_release(w);
}

JNI_FN(void, setLayout)(JNIEnv* env, jclass, jfloatArray tv, jfloatArray drc, jboolean drcVisible) {
    gfx::ScreenRect t, d;
    if (tv && env->GetArrayLength(tv) >= 4) env->GetFloatArrayRegion(tv, 0, 4, &t.x);
    if (drc && env->GetArrayLength(drc) >= 4) env->GetFloatArrayRegion(drc, 0, 4, &d.x);
    gfx::set_layout(t, d, drcVisible, jni::g_told_state & game_state::kOffTv);
}

JNI_FN(void, setBackdropTv)(JNIEnv*, jclass, jboolean on) { gfx::set_backdrop_tv(on); }

JNI_FN(void, setPad)(JNIEnv*, jclass, jint buttons, jfloat lx, jfloat ly, jfloat rx, jfloat ry) {
    input::set_pad((uint32_t)buttons, lx, ly, rx, ry);
}

JNI_FN(void, setTouch)(JNIEnv*, jclass, jboolean down, jfloat x, jfloat y) { input::set_touch(down, x, y); }

// the GamePad picture on a second display: its shape (0 = 16:9), and touches on it (u, v in 0..1 of
// the picture)
JNI_FN(void, setTvPhysical)(JNIEnv*, jclass, jint w, jint h) { gfx::set_tv_physical((uint32_t)w, (uint32_t)h); }
JNI_FN(void, setDrcPhysical)(JNIEnv*, jclass, jint w, jint h) { gfx::set_drc_physical((uint32_t)w, (uint32_t)h); }
JNI_FN(float, drcPictureAspect)(JNIEnv*, jclass) { return gfx::drc_picture_aspect(); }
JNI_FN(jfloat, drcScreen)(JNIEnv*, jclass) { return drc_shown::at(gfx::frames_finished()).screen; }
JNI_FN(jint, drcFade)(JNIEnv*, jclass) { return (jint)drc_shown::at(gfx::frames_finished()).veil; }
JNI_FN(jint, drcCut)(JNIEnv*, jclass) { return (jint)drc_shown::at(gfx::frames_finished()).cut; }
JNI_FN(jint, drcCovered)(JNIEnv*, jclass) { return (jint)drc_shown::covered(); }
JNI_FN(jint, levelEntry)(JNIEnv* env, jclass, jfloatArray out) {
    const level_entry::State s = drc_shown::at(gfx::frames_finished()).entry;
    const jfloat v[5] = {s.circle, s.fold, s.tear, s.travel, s.shown ? 1.0f : 0.0f};
    env->SetFloatArrayRegion(out, 0, 5, v);
    return (jint)s.level;
}
JNI_FN(jint, drcReady)(JNIEnv*, jclass) { return gfx::drc_ready(); }
JNI_FN(jboolean, gameShown)(JNIEnv*, jclass) { return gfx::game_shown(); }
JNI_FN(void, setDrcBack)(JNIEnv*, jclass, jint rgb) { gfx::set_drc_back((uint32_t)rgb); }
JNI_FN(void, drcCover)(JNIEnv*, jclass, jint state) { drc_turn::cover(state); }
JNI_FN(jint, levelCourse)(JNIEnv*, jclass) { return (jint)level::course(); }
JNI_FN(float, drcTitleLift)(JNIEnv*, jclass) { return title_view::lift(); }
JNI_FN(float, drcTitleIcon)(JNIEnv*, jclass) { return title_view::icon_up(); }
JNI_FN(jint, drcTitle)(JNIEnv*, jclass) { return title_view::state(); }
JNI_FN(jboolean, gameMenu)(JNIEnv*, jclass) { return game_menu::toggle(); }
JNI_FN(jfloatArray, cutStart)(JNIEnv* env, jclass) {
    float at[2];
    if (!game_state::cut_start(at[0], at[1])) return nullptr;
    jfloatArray a = env->NewFloatArray(2);
    if (a) env->SetFloatArrayRegion(a, 0, 2, at);
    return a;
}
JNI_FN(jboolean, canLeaveLevel)(JNIEnv*, jclass) { return (game_state::now() & game_state::kCanLeave) != 0; }
JNI_FN(jboolean, levelState)(JNIEnv* env, jclass, jbyteArray out) {
    uint8_t now[level::kStateSize];
    if (env->GetArrayLength(out) != (jsize)sizeof(now) || !level::state(now)) return false;
    env->SetByteArrayRegion(out, 0, sizeof(now), (const jbyte*)now);
    return true;
}
JNI_FN(jbyteArray, levelMap)(JNIEnv* env, jclass, jstring gameDir, jstring language, jstring course, jfloat aspect) {
    level_map::Map map;
    if (!level_map::load(jstr(env, gameDir), jstr(env, language), jstr(env, course), aspect, map)) return nullptr;
    std::vector<uint8_t> b = level_map::pack(map);
    jbyteArray out = env->NewByteArray((jsize)b.size());
    if (out) env->SetByteArrayRegion(out, 0, (jsize)b.size(), (const jbyte*)b.data());
    return out;
}
JNI_FN(void, setDrcTouch)(JNIEnv*, jclass, jboolean down, jfloat u, jfloat v) {
    input::set_touch(down, u, v);
}

JNI_FN(void, textInputDone)(JNIEnv* env, jclass, jboolean ok, jstring text) {
    std::u16string t;
    if (text) {
        const jchar* c = env->GetStringChars(text, nullptr);
        t.assign((const char16_t*)c, env->GetStringLength(text));
        env->ReleaseStringChars(text, c);
    }
    input::prompt_finished(ok, t);
}

JNI_FN(void, setPaused)(JNIEnv*, jclass, jboolean paused) {
    ss::set_pause(ss::kPauseBackground, paused);
    if (paused && g_started) gfx::save_caches();
}
JNI_FN(void, setMenuPause)(JNIEnv*, jclass, jboolean on) { ss::set_pause(ss::kPauseMenu, on); }

// settings shown in the app's menu
JNI_FN(void, setOption)(JNIEnv* env, jclass, jstring name, jint value) {
    std::string n = jstr(env, name);
    if (n != "capture" && n != "memory_headroom" && n != "memory_threshold") crash_info::option(n, value);
    if (n == "bloom_strength") gfx::set_bloom_strength(value);
    else if (n == "edge_smoothing") gfx::set_edge_smoothing(value != 0);
    else if (n == "depth_of_field") gfx::set_depth_of_field(value != 0);
    else if (n == "distant_shadows") gfx::set_distant_shadows(value != 0);
    else if (n == "aniso") gfx::set_aniso(value != 0);
    else if (n == "title_once") title_view::set_once(value != 0);
    else if (n == "cut_top") cut_top::want(value != 0);
    else if (n == "one_picture") one_picture::want(value != 0);
    else if (n == "vsync") gfx::set_vsync(value != 0);
    else if (n == "drc_window_fps") gfx::set_drc_window_fps(value);
    else if (n == "tvout_window_fps") gfx::set_tvout_window_fps(value);
    else if (n == "drc_window_tv") gfx::set_drc_window_tv(value != 0);
    else if (n == "trim_memory") gfx::trim_memory();
    else if (n == "memory_headroom") {
        ss::set_memory_headroom(value);
        gfx::set_memory_headroom(value);
    }
    else if (n == "memory_threshold") gfx::set_memory_threshold(value);
    else if (n == "capture") gfx::request_capture();
    else if (n == "res_scale") gfx::set_resolution_scale(value / 100.0f);
    else if (n == "res_scale_drc") gfx::set_drc_resolution_scale(value / 100.0f);
    // dynamic resolution's lowest scale in percent, 0 = off (vk_dynres.cpp)
    else if (n == "dyn_res_min") {
        if (!getenv("PAINTSPLASH_DYN_RES_MIN")) gfx::set_dynamic_resolution_min(value / 100.0f);
    }
    else if (n == "tv_aspect") gfx::set_tv_aspect(value);
    else if (n == "drc_shape") gfx::set_drc_shape(value);
    else if (n == "drc_asleep") gfx::set_drc_asleep(value != 0);
    // 60 fps (generated, vk/reproj.cpp): the game at its own 30, every other frame made on the GPU
    else if (n == "fps_generated") gfx::request_builtin_frame_generation(value);
    else if (n == "audio_boost_db") audio::set_boost_db(value);
    else if (n == "remote_audio") ax::set_remote_audio(value);
    // auto save states (savestate.cpp): the interval in minutes, 0 off
    else if (n == "auto_state") ss::set_auto_interval(value);
    else if (n == "save_path") ss::set_save_path(ss::SavePath(value));
}

// a mod pack for the menu (packs.h)
JNI_FN(jstring, packDescribe)(JNIEnv* env, jclass, jstring packDir, jstring selection, jstring gameDir) {
    return env->NewStringUTF(packs::describe(jstr(env, packDir), jstr(env, selection), jstr(env, gameDir)).c_str());
}

JNI_FN(jint, getOption)(JNIEnv* env, jclass, jstring name) {
    std::string n = jstr(env, name);
    if (n == "auto_state") return ss::auto_interval();
    if (n == "bloom_strength") return gfx::bloom_strength();
    if (n == "edge_smoothing") return gfx::edge_smoothing();
    if (n == "depth_of_field") return gfx::depth_of_field();
    if (n == "distant_shadows") return gfx::distant_shadows();
    if (n == "aniso") return gfx::aniso_enabled();
    if (n == "title_once") return title_view::once();
    if (n == "vsync") return gfx::vsync();
    if (n == "tv_aspect") return gfx::tv_aspect();
    if (n == "drc_shape") return gfx::drc_shape();
    if (n == "gpu_timestamps") return gfx::dynamic_resolution_possible();
    if (n == "dyn_res_min") return (int)lroundf(gfx::dynamic_resolution_min() * 100);
    if (n == "fps_generated") return gfx::builtin_frame_generation() ? 1 : 0;
    return 0;
}


// ---- save states (runtime/src/savestate.cpp): 5 slots, 2 auto slots (6, 7) and the last session (8),
// the last 3 loaded only; saved and loaded at the next frame boundary
// {used, compatible (2 = saved with other mod packs), time, area, controller ("", "gamepad" or "pro")} of slot 1..8
JNI_FN(jobjectArray, saveSlotInfo)(JNIEnv* env, jclass, jint slot) {
    ss::SlotInfo i = ss::slot_info(slot);
    jobjectArray a = env->NewObjectArray(10, env->FindClass("java/lang/String"), nullptr);
    env->SetObjectArrayElement(a, 0, env->NewStringUTF(i.used ? "1" : "0"));
    env->SetObjectArrayElement(a, 1, env->NewStringUTF(i.compatible ? "1" : i.other_packs ? "2" : "0"));
    env->SetObjectArrayElement(a, 2, env->NewStringUTF(i.when.c_str()));
    env->SetObjectArrayElement(a, 3, env->NewStringUTF(i.area.c_str()));
    env->SetObjectArrayElement(a, 4, env->NewStringUTF(i.controller == 2 ? "pro" : i.controller == 1 ? "gamepad" : ""));
    env->SetObjectArrayElement(a, 5, env->NewStringUTF(std::to_string(i.created).c_str()));
    env->SetObjectArrayElement(a, 6, env->NewStringUTF(i.path.c_str()));
    env->SetObjectArrayElement(a, 7, env->NewStringUTF(std::to_string(i.bytes).c_str()));
    env->SetObjectArrayElement(a, 8, env->NewStringUTF(std::to_string(i.save_key).c_str()));
    env->SetObjectArrayElement(a, 9, env->NewStringUTF(std::to_string(i.order).c_str()));
    return a;
}
JNI_FN(jstring, saveKey)(JNIEnv* env, jclass, jstring dir) { return env->NewStringUTF(std::to_string(ss::save_key(jstr(env, dir))).c_str()); }
JNI_FN(void, saveState)(JNIEnv*, jclass, jint slot) { ss::request_save(slot); }
JNI_FN(void, loadState)(JNIEnv*, jclass, jint slot) { ss::request_load(slot); }
// the picker at start: armed before start(), released by "Start game" (or by the load)
JNI_FN(void, setStartHold)(JNIEnv*, jclass, jboolean on) { ss::set_start_hold(on); }
JNI_FN(jint, startHoldState)(JNIEnv*, jclass) { return ss::start_hold_state(); }

// the app goes to the background: the last session's state (returns once it is taken)
JNI_FN(void, saveStateOnLeave)(JNIEnv*, jclass) { if (g_started) ss::save_on_leave(); }
JNI_FN(jint, stateWritesPending)(JNIEnv*, jclass) { return ss::writes_pending(); }
JNI_FN(jboolean, saveWriting)(JNIEnv*, jclass) { return fs_save_busy(std::chrono::steady_clock::now()); }
JNI_FN(jint, saveFailures)(JNIEnv*, jclass) { return fs_save_failures(); }
JNI_FN(jint, leaveStateOutcome)(JNIEnv*, jclass) { return ss::leave_outcome(); }
// the latest save state result: {serial, slot, result (savestate.h)}
JNI_FN(jintArray, saveStateResult)(JNIEnv* env, jclass) {
    const ss::LastResult r = ss::last_result();
    const jint v[] = {r.serial, r.slot, jint(r.result)};
    jintArray a = env->NewIntArray(3);
    env->SetIntArrayRegion(a, 0, 3, v);
    return a;
}

// frame generation settings changed in the menu: applied from the next frame on
JNI_FN(void, applyFrameGen)(JNIEnv* env, jclass, jboolean on, jstring dll, jboolean quality, jfloat flowScale, jint multiplier,
                            jboolean uiDetection) {
    std::string path = dll ? jstr(env, dll) : std::string();
    gfx::request_frame_generation(on, path.c_str(), quality, flowScale, multiplier, uiDetection);
}


JNI_FN(jfloatArray, perfStats)(JNIEnv* env, jclass) {
    float v[gfx::kPerfStats];
    gfx::perf_stats(v);
    jfloatArray a = env->NewFloatArray(gfx::kPerfStats);
    env->SetFloatArrayRegion(a, 0, gfx::kPerfStats, v);
    return a;
}

