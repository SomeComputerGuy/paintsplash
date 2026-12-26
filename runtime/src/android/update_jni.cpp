#include <jni.h>

#include <string>

#include "../recomp/loader.h"
#include "../update.h"

namespace {

#ifdef __aarch64__
constexpr const char* kName = "paintsplash-arm64-v8a";
#else
constexpr const char* kName = "paintsplash-x86_64";
#endif

std::string text(JNIEnv* env, jstring s) {
    const char* c = env->GetStringUTFChars(s, nullptr);
    std::string r = c ? c : "";
    env->ReleaseStringUTFChars(s, c);
    return r;
}

}

#define JNI_FN(type, name) extern "C" JNIEXPORT type JNICALL Java_io_github_somecomputerguy_paintsplash_Native_##name

JNI_FN(jobjectArray, updateAddresses)(JNIEnv* env, jclass) {
    const char* const all[] = {update::kLatestPage, update::kLatest, update::kAll};
    jobjectArray a = env->NewObjectArray(3, env->FindClass("java/lang/String"), nullptr);
    for (jsize i = 0; i < 3; i++) env->SetObjectArrayElement(a, i, env->NewStringUTF(all[i]));
    return a;
}

JNI_FN(jboolean, updateAllowed)(JNIEnv* env, jclass, jstring url) { return update::allowed(text(env, url)); }

JNI_FN(jstring, updateTag)(JNIEnv* env, jclass, jstring page) { return env->NewStringUTF(update::tag_of(text(env, page)).c_str()); }

JNI_FN(jboolean, updateNewer)(JNIEnv* env, jclass, jstring version, jstring than) { return update::newer(text(env, version), text(env, than)); }

JNI_FN(jbyteArray, updateFind)(JNIEnv* env, jclass, jbyteArray json, jstring own, jboolean pre) {
    std::string in((size_t)env->GetArrayLength(json), 0);
    env->GetByteArrayRegion(json, 0, (jsize)in.size(), (jbyte*)in.data());
    update::Release r;
    const update::Found found = update::find(in, text(env, own), {kName, ".apk", recomp::code_mark()}, pre, r);
    const std::string out = std::to_string((int)found) + "\n" + r.version + "\n" + r.url + "\n" + std::to_string(r.size) + "\n" + r.sha256 + "\n" +
                            std::to_string((int)r.prepares) + "\n" + r.notes;
    jbyteArray a = env->NewByteArray((jsize)out.size());
    env->SetByteArrayRegion(a, 0, (jsize)out.size(), (const jbyte*)out.data());
    return a;
}

JNI_FN(jlong, updateAgainAt)(JNIEnv*, jclass, jlong now, jlong retryAfter, jlong remaining, jlong reset) {
    return update::again_at(now, retryAfter, remaining, reset);
}
