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
#include <utility>
#include <vector>

#include "../build_info.h"
#include "../audio_out.h"
#include "../best_settings.h"
#include "../speaker_test.h"
#include "../disc/wua.h"
#include "game_check.h"
#include "../gameid.h"
#include "../state_id.h"
#include "../state_save_mark.h"
#include "../cheats.h"
#include "../card_menu.h"
#include "../card_piles.h"
#include "../card_upgrades.h"
#include "../crash_info.h"
#include "../cut_top.h"
#include "../drc_shown.h"
#include "../drc_turn.h"
#include "../native_rate.h"
#include "../level.h"
#include "../title_view.h"
#include "../game_menu.h"
#include "../game_state.h"
#include "../button_pictures.h"
#include "../menu_pad.h"
#include "../one_picture.h"
#include "../gx2/gx2.h"
#include "../input.h"
#include "../fast_scene.h"
#include "../instant_text.h"
#include "../talk_on.h"
#include "../hp_bars.h"
#include "../card_shuffle.h"
#include "../intro_skip.h"
#include "../opening_skip.h"
#include "../packs.h"
#include "../platform.h"
#include "../release.h"
#include "../runtime.h"
#include "../kept_saves.h"
#include "../savestate.h"
#include "../setup_songs.h"
#include "../sound_volume.h"
#include "../unused_cards.h"
#include "../vk/lsfg.h"
#include "../vk/vk_window.h"
#include "jni_bridge.h"
#include "level_map.h"
#include "level_scene.h"
#include "menu_bg.h"
#include "recomp_table.h"
#include "ui_icons.h"

bool fs_save_busy(std::chrono::steady_clock::time_point now);
int fs_save_failures();

void run_selftest();  // selftest.cpp

namespace {
void log_other_owners(const std::string& path, int depth) {
    struct stat st;
    if (lstat(path.c_str(), &st) != 0) return;
    if (st.st_uid != getuid())  // another app's (a sync tool's or adb's): can the game use it?
        LOG("[boot] %s belongs to uid %u (mode %o): this app can%s read it, can%s write it", path.c_str(),
            (unsigned)st.st_uid, (unsigned)(st.st_mode & 07777), access(path.c_str(), R_OK) == 0 ? "" : "not",
            access(path.c_str(), W_OK) == 0 ? "" : "not");
    if (!S_ISDIR(st.st_mode) || depth > 8) return;
    if (DIR* dir = opendir(path.c_str())) {
        while (dirent* e = readdir(dir))
            if (strcmp(e->d_name, ".") && strcmp(e->d_name, "..")) log_other_owners(path + "/" + e->d_name, depth + 1);
        closedir(dir);
    }
}

JavaVM* g_vm = nullptr;
jclass g_native_class = nullptr;
jmethodID g_rumble = nullptr, g_open_manual = nullptr, g_mic_listening = nullptr, g_game_state = nullptr, g_menu_choice = nullptr, g_surround_sound = nullptr;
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

void surround_sound(bool on) {
    JNIEnv* env = env_for_thread();
    if (!env || !g_surround_sound) return;
    env->CallStaticVoidMethod(g_native_class, g_surround_sound, (jboolean)on);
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
    g_rumble = env->GetStaticMethodID(c, "rumble", "([BI)V");
    g_open_manual = env->GetStaticMethodID(c, "openManual", "(Ljava/lang/String;)V");
    g_mic_listening = env->GetStaticMethodID(c, "micListening", "(Z)V");
    g_surround_sound = env->GetStaticMethodID(c, "surroundSound", "(Z)V");
    g_game_state = env->GetStaticMethodID(c, "gameStateChanged", "(I)V");
    game_state::set_listener(jni::game_state_changed);
    g_menu_choice = env->GetStaticMethodID(c, "menuChoice", "(ZFFFF)V");
    menu_pad::set_listener(jni::menu_choice);
    return JNI_VERSION_1_6;
}

#define JNI_FN(ret, name) extern "C" JNIEXPORT ret JNICALL Java_io_github_somecomputerguy_paintsplash_Native_##name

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
    if (!release::known_entry(entry) && !gameid::by_sha256(gameid::sha256_file(path))) return env->NewStringUTF((path + " is not a supported version of the game").c_str());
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
            wua.extract_some(jstr(env, outDir), setup_songs::first, [] { return g_extract_cancel.load(); });
            env->CallVoidMethod(artReady, env->GetMethodID(env->GetObjectClass(artReady), "run", "()V"));
            env->ExceptionClear();
            wua.extract_some(jstr(env, outDir), setup_songs::later, [] { return g_extract_cancel.load(); });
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
#include "../recomp/build_code.h"
#include "../recomp/compile.h"
#include "../recomp/loader.h"
using recomp::compile_code, recomp::g_compile_cancel, recomp::g_compile_progress, recomp::g_compile_total;

// ---- the game code, compiled on the device (runtime/src/recomp): the app checks the cache
// before starting and runs the compile on a Java thread with a progress screen

// true if the game code has to be compiled (first start, new APK or game files)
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

JNI_FN(jboolean, needsCompile)(JNIEnv* env, jclass, jstring gameDir, jstring codeDir) {
    std::string game = jstr(env, gameDir), dir = jstr(env, codeDir);
    std::lock_guard<std::mutex> lk(g_early_mu);
    if (g_early.thread.joinable()) {
        if (recomp::code_cache_ready(dir, g_early.key)) {
            g_compile_cancel = true;
            g_early.join("");
            return false;
        }
        return true;
    }
    packs::init(game);  // mod packs change the code (packs.h)
    std::string key = recomp::code_cache_key(gameid::game_rpx_path(game));
    if (!recomp::code_cache_ready(dir, key)) {
        recomp::begin_code_cache(dir);
        return true;
    }
    g_compile_cancel = true;
    return false;
}

static void compile_early(const std::string& gameDir, const std::string& codeDir) {
    std::lock_guard<std::mutex> lk(g_early_mu);
    g_early.join("");
    packs::init(gameDir);
    g_early.key = recomp::code_cache_key(gameid::game_rpx_path(gameDir));
    if (g_early.key.empty() || recomp::code_cache_ready(codeDir, g_early.key)) return;
    recomp::begin_code_cache(codeDir);
    g_compile_cancel = false;
    g_early.objects.clear();
    g_early.err.clear();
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


// boots the runtime and starts the game (once per process)
JNI_FN(void, start)(JNIEnv* env, jclass, jstring gameDir, jstring saveDir, jstring cacheDir, jstring workDir) {
    if (g_started.exchange(true)) return;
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
    config::game_dir = jstr(env, gameDir);
    config::save_dir = jstr(env, saveDir);
    config::cache_dir = jstr(env, cacheDir);
    config::code_dir = config::cache_dir.substr(0, config::cache_dir.find_last_of('/')) + "/codecache";
    // debug: the shader caches (records, SPIR-V, pipelines) in another folder, e.g. a fresh one to
    // measure a first start while the usual one stays as it is (the game code's cache stays)
    if (const char* e = getenv("PAINTSPLASH_SHADER_CACHE_DIR"); e && *e) config::cache_dir = e;
    std::string work = jstr(env, workDir);
    mkdir(config::save_dir.c_str(), 0777);  // umask decides: 0770, like the folders the Java side makes
    if (config::save_dir == work + "/save") {
        log_other_owners(config::save_dir, 0);
        log_other_owners(work + "/states", 0);
    }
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
    kept_saves::start(work);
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
JNI_FN(jint, easySelect)(JNIEnv*, jclass) { return (jint)game_menu::select(); }
JNI_FN(jstring, menuSign)(JNIEnv* env, jclass) {
    const std::u16string sign = game_menu::sign();
    return env->NewString((const jchar*)sign.data(), (jsize)sign.size());
}
JNI_FN(jfloatArray, cutStart)(JNIEnv* env, jclass) {
    float at[2];
    if (!game_state::cut_start(at[0], at[1])) return nullptr;
    jfloatArray a = env->NewFloatArray(2);
    if (a) env->SetFloatArrayRegion(a, 0, 2, at);
    return a;
}
JNI_FN(jfloatArray, cutLine)(JNIEnv* env, jclass, jboolean back) {
    const std::vector<float> line = game_state::cut_line(back);
    jfloatArray a = line.empty() ? nullptr : env->NewFloatArray((jsize)line.size());
    if (a) env->SetFloatArrayRegion(a, 0, (jsize)line.size(), line.data());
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

JNI_FN(void, setPaused)(JNIEnv*, jclass, jboolean paused) {
    ss::set_pause(ss::kPauseBackground, paused);
    if (paused && g_started && gfx::low_memory()) ss::wait_left(300);
    if (paused && g_started) gfx::save_caches();
}

JNI_FN(jobjectArray, bestOptions)(JNIEnv* env, jclass) {
    const std::vector<std::string>& all = best_settings::options();
    jobjectArray out = env->NewObjectArray((jsize)all.size(), env->FindClass("java/lang/String"), nullptr);
    for (size_t i = 0; out && i < all.size(); i++) env->SetObjectArrayElement(out, (jsize)i, env->NewStringUTF(all[i].c_str()));
    return out;
}
JNI_FN(jboolean, bestStart)(JNIEnv* env, jclass, jintArray now, jboolean two) {
    const std::vector<std::string>& all = best_settings::options();
    std::vector<jint> v((size_t)env->GetArrayLength(now));
    env->GetIntArrayRegion(now, 0, (jsize)v.size(), v.data());
    best_settings::Values values;
    for (size_t i = 0; i < std::min(v.size(), all.size()); i++) values[all[i]] = v[i];
    return best_settings::start(values, two);
}
JNI_FN(void, bestStop)(JNIEnv*, jclass) { best_settings::cancel(); }
JNI_FN(jintArray, bestReport)(JNIEnv* env, jclass) {
    const best_settings::Report r = best_settings::report();
    std::vector<jint> v = {(jint)r.state, r.percent, r.left, r.memory};
    for (const std::string& o : best_settings::options()) {
        const auto it = r.values.find(o);
        v.push_back(it == r.values.end() ? INT32_MIN : it->second);
    }
    jintArray out = env->NewIntArray((jsize)v.size());
    if (out) env->SetIntArrayRegion(out, 0, (jsize)v.size(), v.data());
    return out;
}
JNI_FN(void, setMenuPause)(JNIEnv*, jclass, jboolean on) { ss::set_pause(ss::kPauseMenu, on); }

JNI_FN(void, setButtonMarks)(JNIEnv* env, jclass, jstring marks, jint style) {
    std::string all = jstr(env, marks);
    if ((button_art::Style)style == button_art::Style::Keyboard) all = button_art::key_labels(all);
    button_pictures::set((button_art::Style)style, all);
}

JNI_FN(void, inputUsed)(JNIEnv* env, jclass, jint input, jstring menu_key) { game_menu::used((game_menu::Input)input, jstr(env, menu_key)); }

// settings shown in the app's menu
JNI_FN(void, setOption)(JNIEnv* env, jclass, jstring name, jint value) {
    std::string n = jstr(env, name);
    static int displayWhite = 0;
    if (n != "capture" && n != "memory_headroom" && n != "memory_threshold") crash_info::option(n, value);
    if (n == "bloom_strength") gfx::set_bloom_strength(value);
    else if (n == "sharpening") gfx::set_sharpening(value);
    else if (n == "saturation") gfx::set_saturation(value);
    else if (n == "brightness") gfx::set_brightness(value);
    else if (n == "contrast") gfx::set_contrast(value);
    else if (n == "gamma") gfx::set_gamma(value);
    else if (n == "edge_smoothing") gfx::set_edge_smoothing(value != 0);
    else if (n == "fsr") gfx::set_fsr(value != 0);
    else if (n == "smaa") gfx::set_smaa(value != 0);
    else if (n == "depth_of_field") gfx::set_depth_of_field(value != 0);
    else if (n == "shadows") gfx::set_shadows(value);
    else if (n == "sharp_shadows") gfx::set_sharp_shadows(value != 0);
    else if (n == "hdr_white") gfx::set_hdr_white(value);
    else if (n == "hdr_white_of_display") displayWhite = value;  // before the next two; 0: not known
    else if (n == "hdr_display" || n == "hdr_second") gfx::set_hdr_display(value != 0, (float)displayWhite, value > 1 ? (float)value : 0, n == "hdr_second");  // the brightest it can show; 1: unknown
    else if (n == "aniso") gfx::set_aniso(value != 0);
    else if (n == "title_once") title_view::set_once(value != 0);
    else if (n == "card_piles") card_piles::enable(value != 0);
    else if (n == "card_upgrades") card_upgrades::enable(value != 0);
    else if (n == "hp_bars") hp_bars::enable(value != 0);
    else if (n == "intro_skip") intro_skip::enable(value != 0);
    else if (n == "skip_opening") opening_skip::enable(value != 0);
    else if (n == "shuffle_cards") card_shuffle::enable(value != 0);
    else if (n == "shuffle_number") card_shuffle::set_number(value);
    else if (n == "instant_text") instant_text::enable(value != 0);
    else if (n == "talk_on") talk_on::enable(value != 0);
    else if (n == "fast_cards") card_menu::enable_fast(value != 0);
    else if (n == "battle_speed") fast_scene::set_battle_speed(value);
    else if (n == "fast_shaders") gfx::set_fast_shaders(value != 0);
    else if (n == "cut_top") cut_top::want(value != 0);
    else if (n == "easy_buttons") game_menu::set_easy(value != 0);

    else if (n == "one_picture") one_picture::want(value != 0);
    else if (n == "unused_cards") unused_cards::enable(value != 0);
    else if (n == "vsync") gfx::set_vsync(value != 0);
    else if (n == "drc_window_tv") gfx::set_drc_window_tv(value != 0);
    else if (n == "trim_memory") {
        gfx::trim_memory();
        std::thread([] { platform::trim_heap(); }).detach();
    }
    else if (n == "trim_heap") platform::trim_heap();
    else if (n == "memory_headroom") {
        ss::set_memory_headroom(value);
        gfx::set_memory_headroom(value);
    }
    else if (n == "detailed_log") platform::set_detailed_log(value != 0);
    else if (n == "memory_threshold") gfx::set_memory_threshold(value);
    else if (n == "capture") gfx::request_capture();
    else if (n == "res_scale") gfx::set_resolution_scale(value / 100.0f);
    else if (n == "res_scale_drc") gfx::set_drc_resolution_scale(value / 100.0f);
    // dynamic resolution's lowest scale in percent, 0 = off (vk_dynres.cpp)
    else if (n == "dyn_res_min") gfx::set_dynamic_resolution_min(value / 100.0f);
    else if (n == "tv_aspect") gfx::set_tv_aspect(value);
    else if (n == "drc_shape") gfx::set_drc_shape(value);
    else if (n == "drc_asleep") gfx::set_drc_asleep(value != 0);
    // 60 fps (generated, vk/reproj.cpp): the game at its own 30, every other frame made on the GPU
    else if (n == "native_fps") native_rate::set_rate(value);
    else if (n == "fps_generated") gfx::request_builtin_frame_generation(value);
    else if (n == "audio_boost_db") audio::set_boost_db(value);
    else if (n == "surround_sound") audio::set_surround(value != 0);
    else if (n == "music_volume") sound_volume::set_music(value);
    else if (n == "muted") audio::set_muted(value != 0);
    else if (n == "effects_volume") sound_volume::set_effects(value);
    else if (n == "background_volume") sound_volume::set_background(value);
    else if (n == "gamepad_volume") audio::set_gamepad_volume(sound_volume::gain(value));
    // auto save states (savestate.cpp): the interval in minutes, 0 off
    else if (n == "auto_state") ss::set_auto_interval(value);
    else cheats::set_option(n, value);
}

JNI_FN(void, speakerTest)(JNIEnv*, jclass, jboolean on) { on ? speaker_test::start() : speaker_test::stop(); }
JNI_FN(jint, speakerPlaying)(JNIEnv*, jclass) { return speaker_test::playing(); }

JNI_FN(jboolean, surroundRuns)(JNIEnv*, jclass) { return audio::surround_runs(); }
JNI_FN(void, surroundTaken)(JNIEnv*, jclass, jint frames) { audio::surround_taken(frames); }
JNI_FN(jboolean, surroundPull)(JNIEnv* env, jclass, jobject to, jint frames) { return audio::surround_pull((int16_t*)env->GetDirectBufferAddress(to), frames); }
JNI_FN(void, surroundDelay)(JNIEnv*, jclass, jint frames, jint buffer, jint underruns) { audio::surround_delay(frames, buffer, underruns); }

// a mod pack for the menu (packs.h)
JNI_FN(jstring, packDescribe)(JNIEnv* env, jclass, jstring packDir, jstring selection, jstring gameDir) {
    return env->NewStringUTF(packs::describe(jstr(env, packDir), jstr(env, selection), jstr(env, gameDir)).c_str());
}

JNI_FN(jint, getOption)(JNIEnv* env, jclass, jstring name) {
    std::string n = jstr(env, name);
    if (n == "auto_state") return ss::auto_interval();
    if (n == "shuffled_game") return card_shuffle::of_this_game();
    if (n == "bloom_strength") return gfx::bloom_strength();
    if (n == "edge_smoothing") return gfx::edge_smoothing();
    if (n == "depth_of_field") return gfx::depth_of_field();
    if (n == "fast_shaders") return gfx::fast_shaders();
    if (n == "shadows") return gfx::shadows();
    if (n == "sharp_shadows") return gfx::sharp_shadows();
    if (n == "sharp_shadows_left_out") return gfx::sharp_shadows_left_out();
    if (n == "hdr_offer") return (int)gfx::hdr_offer();
    if (n == "aniso") return gfx::aniso_enabled();
    if (n == "title_once") return title_view::once();
    if (n == "vsync") return gfx::vsync();
    if (n == "tv_aspect") return gfx::tv_aspect();
    if (n == "drc_shape") return gfx::drc_shape();
    if (n == "picture_shape") return gfx::picture_shape();
    if (n == "gpu_timestamps") return gfx::dynamic_resolution_possible();
    if (n == "dyn_res_min") return (int)lroundf(gfx::dynamic_resolution_min() * 100);
    if (n == "fps_generated") return gfx::builtin_frame_generation() ? 1 : 0;
    if (n == "frozen") return gx2::frozen();
    return 0;
}


// ---- save states (runtime/src/savestate.cpp): 5 slots, 2 auto slots (6, 7) and the last session (8),
// the last 3 loaded only; saved and loaded at the next frame boundary
// {used, compatible (2 = saved with other mod packs), time, area, unused, seconds, path, bytes, save key, order} of slot 1..8
JNI_FN(jobjectArray, saveSlotInfo)(JNIEnv* env, jclass, jint slot) {
    ss::SlotInfo i = ss::slot_info(slot);
    jobjectArray a = env->NewObjectArray(10, env->FindClass("java/lang/String"), nullptr);
    env->SetObjectArrayElement(a, 0, env->NewStringUTF(i.used ? "1" : "0"));
    env->SetObjectArrayElement(a, 1, env->NewStringUTF(i.compatible ? "1" : i.other_packs ? "2" : "0"));
    env->SetObjectArrayElement(a, 2, env->NewStringUTF(i.when.c_str()));
    env->SetObjectArrayElement(a, 3, env->NewStringUTF(i.area.c_str()));
    env->SetObjectArrayElement(a, 5, env->NewStringUTF(std::to_string(i.created).c_str()));
    env->SetObjectArrayElement(a, 6, env->NewStringUTF(i.path.c_str()));
    env->SetObjectArrayElement(a, 7, env->NewStringUTF(std::to_string(i.bytes).c_str()));
    env->SetObjectArrayElement(a, 8, env->NewStringUTF(std::to_string(i.save_key).c_str()));
    env->SetObjectArrayElement(a, 9, env->NewStringUTF(std::to_string(i.order).c_str()));
    return a;
}
JNI_FN(jstring, saveKey)(JNIEnv* env, jclass, jstring dir) { return env->NewStringUTF(std::to_string(ss::save_key(jstr(env, dir))).c_str()); }
JNI_FN(void, saveState)(JNIEnv*, jclass, jint slot) { ss::request_save(slot); }
JNI_FN(jboolean, deleteState)(JNIEnv*, jclass, jint slot) { return ss::delete_state(slot); }
JNI_FN(jboolean, keepSave)(JNIEnv* env, jclass, jstring saveDir, jstring home) { return kept_saves::put_away(jstr(env, saveDir), jstr(env, home)); }
// minutes played, number of the shuffled cards; -1: none
JNI_FN(jintArray, aboutSave)(JNIEnv* env, jclass, jstring dir) {
    const kept_saves::About about = kept_saves::about(jstr(env, dir));
    const jint v[] = {about.minutes, about.number};
    jintArray a = env->NewIntArray(2);
    env->SetIntArrayRegion(a, 0, 2, v);
    return a;
}
JNI_FN(jboolean, sameSave)(JNIEnv* env, jclass, jstring one, jstring other) { return kept_saves::same(jstr(env, one), jstr(env, other)); }
JNI_FN(jboolean, roomForSaves)(JNIEnv* env, jclass, jstring saveDir, jstring home) { return kept_saves::room(jstr(env, saveDir), jstr(env, home)); }
JNI_FN(void, loadState)(JNIEnv*, jclass, jint slot, jboolean keep) { ss::request_load(slot, nullptr, keep); }
// the picker at start: armed before start(), released by "Start game" (or by the load)
JNI_FN(void, setStartHold)(JNIEnv*, jclass, jboolean on) { ss::set_start_hold(on); }
JNI_FN(jint, startHoldState)(JNIEnv*, jclass) { return ss::start_hold_state(); }

// the app goes to the background: the last session's state (returns once it is taken)
JNI_FN(void, saveStateOnLeave)(JNIEnv*, jclass) { if (g_started) ss::save_on_leave(); }
JNI_FN(jint, stateWritesPending)(JNIEnv*, jclass) { return ss::writes_pending(); }
JNI_FN(jboolean, saveWriting)(JNIEnv*, jclass) { return fs_save_busy(std::chrono::steady_clock::now()); }
JNI_FN(jint, saveFailures)(JNIEnv*, jclass) { return fs_save_failures(); }
JNI_FN(jint, leaveStateOutcome)(JNIEnv*, jclass) { return (jint)ss::leave_outcome(); }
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

