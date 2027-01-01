#include <android/bitmap.h>
#include <android/font.h>
#include <android/font_matcher.h>
#include <jni.h>

#include <cmath>
#include <cstring>
#include <mutex>
#include <unordered_map>

#include "../ui/font.h"
#include "../ui/level_hud.h"

namespace {

constexpr int kReady = 1, kLoading = 2, kAway = 4, kDrawn = 8, kWorking = 16;
constexpr int kPress = 0, kRelease = 1;
constexpr int kValues = 15;

std::string text(JNIEnv* env, jstring s) {
    const char* c = env->GetStringUTFChars(s, nullptr);
    std::string out = c ? c : "";
    if (c) env->ReleaseStringUTFChars(s, c);
    return out;
}

std::vector<std::string> texts(JNIEnv* env, jobjectArray all) {
    std::vector<std::string> out;
    for (jsize i = 0; all && i < env->GetArrayLength(all); i++) {
        const auto one = (jstring)env->GetObjectArrayElement(all, i);
        out.push_back(text(env, one));
        env->DeleteLocalRef(one);
    }
    return out;
}

std::pair<std::string, int> system_font(const std::u32string& s, const std::string& language) {
    std::vector<uint16_t> text;
    for (const char32_t c : s) text.push_back((uint16_t)c);
    AFontMatcher* matcher = AFontMatcher_create();
    AFontMatcher_setStyle(matcher, 700, false);
    AFontMatcher_setLocales(matcher, language.c_str());
    // the font the system takes for the first letter it has no better one for
    std::pair<std::string, int> out;
    for (size_t at = 0; at < text.size();) {
        uint32_t run = 0;
        AFont* font = AFontMatcher_match(matcher, "sans-serif", &text[at], (uint32_t)(text.size() - at), &run);
        if (out.first.empty() || text[at] >= 0x80) out = {AFont_getFontFilePath(font), (int)AFont_getCollectionIndex(font)};
        AFont_close(font);
        at += std::max(1u, run);
    }
    AFontMatcher_destroy(matcher);
    return out;
}

std::shared_ptr<const ui::GameArt> colours(const std::string& game, const std::string& folder) {
    static std::mutex mutex;
    static std::shared_ptr<const ui::GameArt> kept;
    static std::string of;
    std::lock_guard lock(mutex);
    if (kept && of == game) return kept;
    of = game;
    return kept = ui::load_game_space(game, folder);
}

// The owner's two methods are called from LevelHud::ready, on the thread of levelPageStep
struct Page {
    std::unique_ptr<ui::LevelHud> hud;
    ui::Canvas canvas, button;
    std::unordered_map<int, std::weak_ptr<const ui::Image>> images;
    JNIEnv* env = nullptr;
    jobject owner = nullptr;
};

std::set<std::string> seen(Page& p, const std::string& course) {
    JNIEnv* env = p.env;
    const jstring name = env->NewStringUTF(course.c_str());
    const auto all = (jobjectArray)env->CallObjectMethod(p.owner, env->GetMethodID(env->GetObjectClass(p.owner), "seen", "(Ljava/lang/String;)[Ljava/lang/String;"), name);
    const std::vector<std::string> rooms = texts(env, all);
    return {rooms.begin(), rooms.end()};
}

void remember(Page& p, const std::string& course, const std::set<std::string>& rooms) {
    JNIEnv* env = p.env;
    const jobjectArray all = env->NewObjectArray((jsize)rooms.size(), env->FindClass("java/lang/String"), nullptr);
    jsize i = 0;
    for (const std::string& r : rooms) {
        const jstring room = env->NewStringUTF(r.c_str());
        env->SetObjectArrayElement(all, i++, room);
        env->DeleteLocalRef(room);
    }
    env->CallVoidMethod(p.owner, env->GetMethodID(env->GetObjectClass(p.owner), "remember", "(Ljava/lang/String;[Ljava/lang/String;)V"), env->NewStringUTF(course.c_str()), all);
}

// Per picture: image, its part (left, top, right, bottom), middle, width, height, degrees, opacity, clip (left, top, right, bottom)
jfloatArray pictures(JNIEnv* env, Page& p, const ui::Canvas& canvas) {
    std::vector<float> out;
    for (const ui::Batch& b : canvas.batches()) {
        if (!b.image) continue;
        const int id = (int)b.image->id;
        p.images[id] = b.image;
        const float w = (float)b.image->w, h = (float)b.image->h;
        for (size_t i = 0; i + 5 < b.vertices.size(); i += 6) {
            const ui::Vertex &a = b.vertices[i], &right = b.vertices[i + 1], &low = b.vertices[i + 5];
            out.insert(out.end(), {(float)id, a.u * w, a.v * h, right.u * w, low.v * h, (right.x + low.x) / 2, (right.y + low.y) / 2, std::hypot(right.x - a.x, right.y - a.y),
                                   std::hypot(low.x - a.x, low.y - a.y), std::atan2(right.y - a.y, right.x - a.x) * 180 / 3.14159265f, (float)(a.color >> 24), b.clip.x, b.clip.y,
                                   b.clip.right(), b.clip.bottom()});
        }
    }
    static_assert(kValues == 15);
    const jfloatArray all = env->NewFloatArray((jsize)out.size());
    if (all) env->SetFloatArrayRegion(all, 0, (jsize)out.size(), out.data());
    return all;
}

}  // namespace

#define JNI_FN(ret, name) extern "C" JNIEXPORT ret JNICALL Java_io_github_somecomputerguy_paintsplash_Native_##name

JNI_FN(jlong, levelPageOpen)(JNIEnv* env, jclass, jobject owner, jstring game, jstring folder, jstring fonts, jstring language, jboolean all, jobjectArray signs) {
    const std::string from = text(env, game), to = text(env, folder), spoken = text(env, language);
    ui::use_game_fonts(text(env, fonts));
    ui::find_system_font([spoken](const std::u32string& s) { return system_font(s, spoken); });
    auto p = std::make_unique<Page>();
    Page& own = *p;
    own.owner = env->NewGlobalRef(owner);
    own.hud = std::make_unique<ui::LevelHud>(ui::LevelHud::Source{from, to + "/level_map", spoken, colours(from, to + "/level_art"), (bool)all,
                                                                  [&own](const std::string& course) { return seen(own, course); },
                                                                  [&own](const std::string& course, const std::set<std::string>& rooms) { remember(own, course, rooms); }, false, texts(env, signs)});
    return (jlong)p.release();
}

JNI_FN(void, levelPageClose)(JNIEnv* env, jclass, jlong page) {
    const std::unique_ptr<Page> p((Page*)page);
    env->DeleteGlobalRef(p->owner);
}

JNI_FN(jint, levelPageStep)(JNIEnv* env, jclass, jlong page, jint w, jint h) {
    Page& p = *(Page*)page;
    p.env = env;
    const bool ready = p.hud->ready(w, h);
    return (ready ? kReady : 0) | (p.hud->loading() ? kLoading : 0) | (p.hud->away() ? kAway : 0) | (p.hud->drawn() ? kDrawn : 0) | (p.hud->working() ? kWorking : 0);
}

JNI_FN(jfloatArray, levelPageDraw)(JNIEnv* env, jclass, jlong page, jfloat seconds) {
    Page& p = *(Page*)page;
    p.hud->draw(p.canvas, seconds);
    std::erase_if(p.images, [](const auto& i) { return i.second.expired(); });
    return pictures(env, p, p.canvas);
}

JNI_FN(jfloatArray, levelPageButton)(JNIEnv* env, jclass, jlong page, jboolean game, jboolean down, jfloat l, jfloat t, jfloat w, jfloat h) {
    Page& p = *(Page*)page;
    p.button.begin(p.canvas.width(), p.canvas.height());
    p.hud->button(p.button, {l, t, w, h}, game, down);
    return pictures(env, p, p.button);
}

JNI_FN(jboolean, levelPageImage)(JNIEnv* env, jclass, jlong page, jint id, jintArray size, jobject into) {
    const auto& images = ((Page*)page)->images;
    const auto found = images.find(id);
    if (found == images.end()) return false;
    const ui::ImagePtr held = found->second.lock();
    if (!held) return false;
    const ui::Image& image = *held;
    if (!into) {
        const jint is[] = {image.w, image.h, image.pixels.empty()};
        env->SetIntArrayRegion(size, 0, 3, is);
        return true;
    }
    if (image.pixels.empty()) return false;
    AndroidBitmapInfo info;
    void* to;
    if (AndroidBitmap_getInfo(env, into, &info) != ANDROID_BITMAP_RESULT_SUCCESS || info.format != ANDROID_BITMAP_FORMAT_RGBA_8888 || (int)info.width != image.w ||
        (int)info.height != image.h || AndroidBitmap_lockPixels(env, into, &to) != ANDROID_BITMAP_RESULT_SUCCESS)
        return false;
    for (int y = 0; y < image.h; y++) memcpy((uint8_t*)to + (size_t)y * info.stride, &image.pixels[(size_t)y * image.w * 4], (size_t)image.w * 4);
    AndroidBitmap_unlockPixels(env, into);
    if (image.once) std::vector<uint8_t>().swap(image.pixels);
    return true;
}

JNI_FN(void, levelPageSpare)(JNIEnv*, jclass, jlong page) { ((Page*)page)->hud->spare(); }

JNI_FN(void, levelPageSpots)(JNIEnv* env, jclass, jlong page, jfloatArray out) {
    const Page& p = *(Page*)page;
    const ui::LevelHud::Spots s = p.hud->spots();
    float v[15];
    float* to = v;
    for (const ui::Rect& r : {s.game, s.settings, s.free})
        for (const float side : {r.x, r.y, r.right(), r.bottom()}) *to++ = side;
    *to++ = s.unit;
    *to++ = p.canvas.width();
    *to = p.canvas.height();
    env->SetFloatArrayRegion(out, 0, 15, v);
}

JNI_FN(jboolean, levelPageTouch)(JNIEnv*, jclass, jlong page, jint action, jfloat x, jfloat y) {
    ui::LevelHud& hud = *((Page*)page)->hud;
    if (action == kPress) hud.press(x, y);
    else if (action == kRelease) hud.release(x, y);
    else hud.drop();
    return hud.held();
}
