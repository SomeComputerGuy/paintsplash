#include <android/bitmap.h>
#include <android/font.h>
#include <android/font_matcher.h>
#include <jni.h>

#include <cmath>
#include <cstring>
#include <mutex>
#include <unordered_map>
#include <utility>

#include "../map_hold.h"
#include "../ui/font.h"
#include "../ui/level_pad.h"
#include "jni_util.h"

namespace {

constexpr int kReady = 1, kLoading = 2, kAway = 4, kDrawn = 8, kWorking = 16;
constexpr int kPress = 0, kRelease = 1;
constexpr int kHeld = 1, kClose = 2, kHit = 4;
constexpr int kValues = 15, kSpots = 16;
enum Action { kZoom, kMove, kTurnOver, kCentre, kDoor, kFilter, kGuide, kBack, kCorner, kHide };

std::vector<std::string> texts(JNIEnv* env, jobjectArray all) {
    std::vector<std::string> out;
    for (jsize i = 0; all && i < env->GetArrayLength(all); i++) {
        const auto one = (jstring)env->GetObjectArrayElement(all, i);
        out.push_back(jni::jstr(env, one));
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
    static std::weak_ptr<const ui::GameArt> shared;
    static std::string of;
    std::lock_guard lock(mutex);
    std::shared_ptr<const ui::GameArt> art = shared.lock();
    if (art && of == game) return art;
    of = game;
    shared = art = ui::load_game_space(game, folder);
    return art;
}

// LevelHud.Rooms, whose two methods keep the rooms in the app's settings
struct Store {
    JavaVM* vm = nullptr;
    jobject object;
    Store(JNIEnv* env, jobject o) : object(env->NewGlobalRef(o)) { env->GetJavaVM(&vm); }
    ~Store() { env()->DeleteGlobalRef(object); }
    Store(const Store&) = delete;
    JNIEnv* env() const {
        void* e = nullptr;
        vm->GetEnv(&e, JNI_VERSION_1_6);
        return (JNIEnv*)e;
    }
    std::set<std::string> seen(const std::string& course) const;
    void remember(const std::string& course, const std::set<std::string>& rooms) const;
};

std::mutex g_rooms_mutex;
std::weak_ptr<ui::LevelRooms> g_rooms;
auto& g_noting = *new std::shared_ptr<ui::LevelRooms>;  // while the map is on; never destroyed, as Java is gone when the process ends

std::shared_ptr<ui::LevelRooms> rooms(JNIEnv* env, jobject store) {
    std::lock_guard lock(g_rooms_mutex);
    std::shared_ptr<ui::LevelRooms> all = g_rooms.lock();
    if (all) return all;
    const auto s = std::make_shared<const Store>(env, store);
    g_rooms = all = std::make_shared<ui::LevelRooms>([s](const std::string& course) { return s->seen(course); }, [s](const std::string& course, const std::set<std::string>& names) { s->remember(course, names); });
    return all;
}

// Once: each page is opened in a thread of its own, while another one may be drawing with these fonts. A new language applies after a restart.
void load_fonts(const std::string& folder, const std::string& language) {
    static std::once_flag once;
    std::call_once(once, [&] {
        ui::use_game_fonts(folder);
        ui::find_system_font([language](const std::u32string& s) { return system_font(s, language); });
    });
}

struct Page {
    std::unique_ptr<ui::LevelHud> hud;
    ui::LevelPad pad;
    ui::Canvas canvas, button;
    std::unordered_map<int, std::weak_ptr<const ui::Image>> images;
    bool expired = false;
};

std::set<std::string> Store::seen(const std::string& course) const {
    JNIEnv* env = this->env();
    env->PushLocalFrame(8);
    const jstring name = env->NewStringUTF(course.c_str());
    const auto all = (jobjectArray)env->CallObjectMethod(object, env->GetMethodID(env->GetObjectClass(object), "seen", "(Ljava/lang/String;)[Ljava/lang/String;"), name);
    const std::vector<std::string> rooms = texts(env, all);
    env->PopLocalFrame(nullptr);
    return {rooms.begin(), rooms.end()};
}

void Store::remember(const std::string& course, const std::set<std::string>& rooms) const {
    JNIEnv* env = this->env();
    env->PushLocalFrame(8);
    const jobjectArray all = env->NewObjectArray((jsize)rooms.size(), env->FindClass("java/lang/String"), nullptr);
    jsize i = 0;
    for (const std::string& r : rooms) {
        const jstring room = env->NewStringUTF(r.c_str());
        env->SetObjectArrayElement(all, i++, room);
        env->DeleteLocalRef(room);
    }
    env->CallVoidMethod(object, env->GetMethodID(env->GetObjectClass(object), "remember", "(Ljava/lang/String;[Ljava/lang/String;)V"), env->NewStringUTF(course.c_str()), all);
    env->PopLocalFrame(nullptr);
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

JNI_FN(jlong, levelPageOpen)(JNIEnv* env, jclass, jobject store, jstring game, jstring folder, jstring fonts, jstring language, jboolean all, jobjectArray signs, jobjectArray names, jint corner, jfloat least) {
    const std::string from = jni::jstr(env, game), to = jni::jstr(env, folder), spoken = jni::jstr(env, language);
    load_fonts(jni::jstr(env, fonts), spoken);
    auto p = std::make_unique<Page>();
    p->hud = std::make_unique<ui::LevelHud>(ui::LevelHud::Source{from, to + "/level_map", spoken, colours(from, to + "/level_art"), (bool)all, rooms(env, store), (ui::LevelHud::Corner)corner, texts(env, signs), texts(env, names), least});
    return (jlong)p.release();
}

JNI_FN(void, levelPageClose)(JNIEnv*, jclass, jlong page) { delete (Page*)page; }

JNI_FN(void, levelRoomsLook)(JNIEnv* env, jclass, jobject store) {
    if (!store) return g_noting.reset();
    if (!g_noting) g_noting = rooms(env, store);
    g_noting->look();
}

JNI_FN(jint, levelPageStep)(JNIEnv*, jclass, jlong page, jint w, jint h) {
    Page& p = *(Page*)page;
    const bool ready = p.hud->ready(w, h);
    return (ready ? kReady : 0) | (p.hud->loading() ? kLoading : 0) | (p.hud->away() ? kAway : 0) | (p.hud->drawn() ? kDrawn : 0) | (p.hud->working() ? kWorking : 0);
}

JNI_FN(jfloatArray, levelPageDraw)(JNIEnv* env, jclass, jlong page, jfloat seconds) {
    Page& p = *(Page*)page;
    p.hud->draw(p.canvas, seconds);
    p.expired |= std::erase_if(p.images, [](const auto& i) { return i.second.expired(); }) > 0;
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
    Page& p = *(Page*)page;
    const ui::LevelHud::Spots s = p.hud->spots();
    float v[kSpots];
    float* to = v;
    for (const ui::Rect& r : {s.game, s.settings, s.free})
        for (const float side : {r.x, r.y, r.right(), r.bottom()}) *to++ = side;
    *to++ = s.unit;
    *to++ = p.canvas.width();
    *to++ = p.canvas.height();
    *to = std::exchange(p.expired, false);
    env->SetFloatArrayRegion(out, 0, kSpots, v);
}

JNI_FN(jint, levelPageTouch)(JNIEnv*, jclass, jlong page, jint action, jfloat x, jfloat y) {
    ui::LevelHud& hud = *((Page*)page)->hud;
    using Hit = ui::LevelHud::Hit;
    Hit hit = Hit::None;
    if (action == kPress) hud.press(x, y);
    else if (action == kRelease) hit = hud.release(x, y);
    else hud.drop();
    return (hud.held() ? kHeld : 0) | (hit == Hit::Close ? kClose : 0) | (hit != Hit::None ? kHit : 0);
}

JNI_FN(void, levelPageFingers)(JNIEnv* env, jclass, jlong page, jfloatArray all, jint n) {
    std::vector<ui::LevelHud::Point> points((size_t)n);
    env->GetFloatArrayRegion(all, 0, 2 * n, (jfloat*)points.data());
    ((Page*)page)->hud->fingers(points);
}

JNI_FN(jfloat, levelPagePad)(JNIEnv*, jclass, jlong page, jboolean ready, jint width, jfloat seconds, jboolean below) {
    Page& p = *(Page*)page;
    const float share = p.pad.step(*p.hud, ready, width, seconds);
    if (below) p.hud->controlled(p.pad.open());
    return share;
}

JNI_FN(void, levelMapClose)(JNIEnv*, jclass) { map_hold::close(); }

JNI_FN(jboolean, levelPageDo)(JNIEnv*, jclass, jlong page, jint action, jfloat a, jfloat b) {
    ui::LevelHud& hud = *((Page*)page)->hud;
    switch ((Action)action) {
    case kZoom: hud.zoom(a); break;
    case kMove: hud.move(a, b); break;
    case kTurnOver: hud.turn_over(); break;
    case kCentre: hud.centre(); break;
    case kDoor: hud.next((int)a); break;
    case kFilter: hud.filter((int)a); break;
    case kGuide: hud.guide(); break;
    case kBack: return hud.back();
    case kCorner: hud.corner((ui::LevelHud::Corner)(int)a); break;
    case kHide: hud.hide(); break;
    }
    return true;
}
