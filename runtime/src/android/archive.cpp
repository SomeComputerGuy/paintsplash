#include <jni.h>
#include <sys/stat.h>
#include <unistd.h>

#include <string>

#include "unpack.h"

extern "C" JNIEXPORT jstring JNICALL Java_io_github_somecomputerguy_paintsplash_Native_extractModArchive(JNIEnv* env, jclass, jint fd, jstring destDir) {
    const char* d = env->GetStringUTFChars(destDir, nullptr);
    std::string dest = d;
    env->ReleaseStringUTFChars(destDir, d);
    mkdir(dest.c_str(), 0755);
    int own = dup(fd);  // libarchive reads it; the caller keeps its own
    if (own < 0) return env->NewStringUTF("cannot read the archive");
    std::string err = unpack(own, dest);
    close(own);
    return err.empty() ? nullptr : env->NewStringUTF(err.c_str());
}
