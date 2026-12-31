#include <jni.h>

#include <atomic>
#include <string>
#include <vector>

#include "../folders.h"
#include "../kept_saves.h"
#include "../runtime.h"

namespace {

using folders::Kind;

std::atomic<long long> g_done{0}, g_total{0};
std::atomic<bool> g_stop{false};

std::string text(JNIEnv* env, jstring s) {
    const char* c = env->GetStringUTFChars(s, nullptr);
    std::string r = c ? c : "";
    env->ReleaseStringUTFChars(s, c);
    return r;
}

folders::Places places(JNIEnv* env, jstring file, jstring base) {
    folders::Places p;
    p.load(text(env, file), text(env, base), {});
    return p;
}

bool hide(Kind kind, const std::string& at) {
    std::error_code e;
    const auto mark = std::filesystem::path(at) / ".nomedia";
    if (kind != Kind::Settings && !std::filesystem::exists(mark, e)) folders::write_whole(mark, "");
    return true;
}

}  // namespace

#define JNI_FN(type, name) extern "C" JNIEXPORT type JNICALL Java_io_github_somecomputerguy_paintsplash_Native_##name

JNI_FN(void, foldersStart)(JNIEnv* env, jclass, jstring file, jstring base) { places(env, file, base); }

JNI_FN(jint, folderFit)(JNIEnv* env, jclass, jstring file, jstring base, jint kind, jstring to) { return (jint)places(env, file, base).fit((Kind)kind, text(env, to)); }

JNI_FN(jboolean, folderUse)(JNIEnv* env, jclass, jstring file, jstring base, jint kind, jstring to) {
    folders::Places p = places(env, file, base);
    folders::Copy copy;
    const std::string at = text(env, to);
    if (p.standard((Kind)kind) == at) return p.set((Kind)kind, at);
    return p.run({(Kind)kind, false, at}, copy) == folders::Result::Done && ((Kind)kind == Kind::Game || hide((Kind)kind, at));
}

JNI_FN(jboolean, folderCopyLater)(JNIEnv* env, jclass, jstring file, jstring base, jint kind, jstring to) {
    return places(env, file, base).want({(Kind)kind, true, text(env, to)});
}

JNI_FN(jlongArray, folderCopyNow)(JNIEnv* env, jclass, jstring file, jstring base) {
    folders::Places p = places(env, file, base);
    folders::Job job;
    folders::Copy copy;
    g_done = g_total = 0;
    g_stop = false;
    copy.progress = [](uint64_t done, uint64_t total) {
        g_done = (long long)done;
        g_total = (long long)total;
        return !g_stop;
    };
    const folders::Result result = p.take(job) ? p.run(job, copy) : folders::Result::Done;
    if (result == folders::Result::Done && !job.to.empty() && p.custom(job.kind)) hide(job.kind, job.to.string());
    const jlong v[3] = {(jlong)result, (jlong)copy.need, (jlong)copy.free};
    jlongArray a = env->NewLongArray(3);
    env->SetLongArrayRegion(a, 0, 3, v);
    return a;
}

JNI_FN(jlongArray, folderProgress)(JNIEnv* env, jclass) {
    const jlong v[2] = {(jlong)g_done.load(), (jlong)g_total.load()};
    jlongArray a = env->NewLongArray(2);
    env->SetLongArrayRegion(a, 0, 2, v);
    return a;
}

JNI_FN(void, folderStop)(JNIEnv*, jclass) { g_stop = true; }

JNI_FN(jobjectArray, foldersOld)(JNIEnv* env, jclass, jstring file, jstring base) {
    const auto old = places(env, file, base).old();
    jobjectArray a = env->NewObjectArray((jsize)old.size(), env->FindClass("java/lang/String"), nullptr);
    for (size_t i = 0; i < old.size(); i++) {
        jstring s = env->NewStringUTF((std::to_string((int)old[i].kind) + (old[i].newer ? "+" : "-") + old[i].at.string()).c_str());
        env->SetObjectArrayElement(a, (jsize)i, s);
        env->DeleteLocalRef(s);
    }
    return a;
}

JNI_FN(jboolean, folderDropOld)(JNIEnv* env, jclass, jstring file, jstring base, jint kind, jstring at) {
    return places(env, file, base).drop_old({(Kind)kind, text(env, at)});
}

JNI_FN(jboolean, folderEmpty)(JNIEnv* env, jclass, jstring file, jstring base, jint kind) { return places(env, file, base).empty((Kind)kind); }
JNI_FN(jboolean, startAnew)(JNIEnv* env, jclass, jstring file, jstring base) {
    folders::Places all = places(env, file, base);
    return kept_saves::start_anew(all, text(env, base));
}
JNI_FN(jboolean, folderRemoveGame)(JNIEnv* env, jclass, jstring file, jstring base) { return places(env, file, base).remove_game(); }
JNI_FN(jboolean, folderOurs)(JNIEnv* env, jclass, jstring file, jstring base, jstring game) { return places(env, file, base).ours(text(env, game)); }
JNI_FN(jstring, folderBase)(JNIEnv* env, jclass, jint kind, jstring chosen) { return env->NewStringUTF(folders::base_of((Kind)kind, text(env, chosen)).string().c_str()); }
JNI_FN(jboolean, folderHolds)(JNIEnv* env, jclass, jint kind, jstring at) { return folders::holds((Kind)kind, text(env, at)); }
JNI_FN(jlong, folderSize)(JNIEnv* env, jclass, jint kind, jstring at) { return (jlong)folders::size_of((Kind)kind, text(env, at)); }
JNI_FN(jlong, folderChanged)(JNIEnv* env, jclass, jint kind, jstring at) { return (jlong)folders::changed((Kind)kind, text(env, at)); }
JNI_FN(jboolean, folderWrite)(JNIEnv* env, jclass, jstring at, jbyteArray bytes) {
    std::string words((size_t)env->GetArrayLength(bytes), 0);
    env->GetByteArrayRegion(bytes, 0, (jsize)words.size(), (jbyte*)words.data());
    return folders::write_whole(text(env, at), words);
}
