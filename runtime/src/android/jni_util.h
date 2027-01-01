#pragma once
#include <jni.h>

#include <string>

namespace jni {

inline std::string jstr(JNIEnv* env, jstring s) {
    if (!s) return {};
    const char* c = env->GetStringUTFChars(s, nullptr);
    if (!c) return {};
    std::string r = c;
    env->ReleaseStringUTFChars(s, c);
    return r;
}

}  // namespace jni
