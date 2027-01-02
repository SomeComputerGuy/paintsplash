#include "level_hud.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstring>
#include <condition_variable>
#include <deque>
#include <filesystem>
#include <mutex>
#include <optional>
#include <thread>
#include <unordered_map>

#include "../platform.h"
#include "font.h"
#include "level_art.h"
#include "level_layout.h"
#include "level_plan.h"

namespace ui {
namespace {

using namespace level_art;
using level_layout::Join;
using level_layout::Points;
using level_layout::Piece;
using level_map::Mark;
using level_plan::kNowhere;
using level_plan::lerp;
using level_plan::Room;
using level_plan::State;
using level_plan::Storeys;
namespace lm = level_map;

enum Pressed { kGame = 3, kSettings, kMap, kHelp, kClose, kLevel };  // 0 to 2: a filter
constexpr float kLook = .25f, kSure = 2, kSettle = .3f, kLost = -1000, kMarioTall = 52, kStarTall = 34, kSaveTall = 28, kSignTall = 36, kPinTall = 46, kThingTall = 40, kExitTall = 28, kStoreyFade = .35f,
                kStoreyWait = .25f, kFaint = .5f, kEdged = 1.22f, kFadeEdge = 32, kNeighbour = .3f, kHidden = .35f, kSettled = .5f, kDisc = 40, kRound = 112, kHang = 130, kNameTall = 30, kLarger = 1.4f, kLargestScale = 14.3f, kPixels = 3000000;
constexpr int kRing = 96;
constexpr uint32_t kBrown = 0x46301C, kCream = 0xF8EED2;
constexpr float kBeside = 120, kCovered = .25f, kLeastPixels = 14, kTogether = .9f;
constexpr float kMostScale = 4, kRoomMost = 2, kRest = .15f, kExchange = .2f, kGlide = .3f, kTap = 20, kAnew = 1.2f, kDoorScale = 2, kDoorRoom = 90, kChosenSign = 1.35f;
constexpr int kAnyStorey = -9;  // of a sign without a height
constexpr uint32_t kRim = 0xFFFAEB;
constexpr float kFinger = 60, kNoteTall = 54, kNoteStays = 2.2f, kNoteFade = .2f;
constexpr float kSampleWide = 130, kSampleTall = 96;
constexpr std::string_view kStars = "ROYGBV";

double seconds() { return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count(); }

Color faded(float strength) { return (Color)std::lround(255 * std::clamp(strength, 0.0f, 1.0f)) << 24 | 0xFFFFFF; }

std::string messages(const std::string& game, const std::string& language) {
    static constexpr std::pair<std::string_view, std::string_view> kNames[] = {{"en", "English"}, {"fr", "French"}, {"de", "German"}, {"it", "Italian"}, {"es", "Spanish"},
                                                                               {"ja", "Japanese"}, {"ru", "Russian"}, {"nl", "Dutch"}, {"pt", "Portuguese"}};
    std::error_code e;
    for (const auto& [code, name] : kNames)
        if (code == language)
            for (const auto& f : std::filesystem::directory_iterator(game + "/content/messages", e)) {
                const std::string fname = f.path().filename().string();
                if (fname == name || (fname.size() > name.size() && fname.ends_with(name) && fname[fname.size() - name.size() - 1] == '_')) return fname;
            }
    return "";
}

struct Label {
    ImagePtr image;
    float inset = 0;
};

Label label(const std::u32string& s, float high, uint32_t fill, uint32_t edge, Face face = kTitle) {
    static Canvas scratch;
    scratch.begin(4096, 4096);
    const Font& f = font(face, s);
    f.draw(scratch, s, 512, 512, high / f.height(1), 0xFF000000 | fill, 0xFF000000 | edge, 0);
    if (scratch.batches().empty() || scratch.batches()[0].vertices.empty()) return {};
    const Batch& b = scratch.batches()[0];
    return {b.image, (512 - b.vertices[0].x) / (b.vertices[2].y - b.vertices[0].y)};
}

Label label(const std::string& words, float high, uint32_t fill, uint32_t edge, Face face = kTitle) { return label(wide(words), high, fill, edge, face); }

// the lines of a name as the game writes them, without what only belongs to the sign it stands on
std::vector<std::string> lines(const std::string& text, int which) {
    std::vector<std::string> out;
    for (size_t from = 0, n = 0; from <= text.size(); n++) {
        const size_t end = std::min(text.find('\n', from), text.size());
        std::string one = text.substr(from, end - from);
        from = end + 1;
        if (which >= 0 && (int)n != which) continue;
        for (const std::string_view blank : {"\t", "\u00A0", "\u3000"})
            for (size_t i; (i = one.find(blank)) != one.npos;) one.replace(i, blank.size(), " ");
        const auto trim = [&](std::string_view what) {
            const auto minus = [&] { return one.size() > what.size() && one[what.size()] >= '0' && one[what.size()] <= '9' && (what == "-" || what == "\u2013"); };
            while (one.starts_with(what) && !minus()) one.erase(0, what.size());
            while (one.ends_with(what)) one.erase(one.size() - what.size());
        };
        for (int i = 0; i < 3; i++)
            for (const char* what : {" ", "-", "\u2013", "\u2014", "\u2190", "\u2191", "\u2192", "\u2193", "\"", "\u201C", "\u201D", "\u201E", "\u00AB", "\u00BB", "\u300C", "\u300D", "\u300E", "\u300F", "[", "]", ":", "\uFF1A"}) trim(what);
        one.erase(std::unique(one.begin(), one.end(), [](char a, char b) { return a == ' ' && b == ' '; }), one.end());
        if (!one.empty()) out.push_back(one);
    }
    return out;
}

// the words of a name on as many lines, the longest as short as it goes; without blanks a line breaks between any two letters
std::vector<std::string> broken_into(const std::string& text, int rows) {
    std::vector<size_t> cuts;
    for (size_t i = 1; i < text.size(); i++)
        if (text[i] == ' ' || ((unsigned char)text[i] >= 0xE3 && (unsigned char)text[i] < 0xF0 && text.find(' ') == std::string::npos)) cuts.push_back(i);
    std::vector<std::string> best;
    size_t longest = std::string::npos;
    const auto part = [&](size_t a, size_t b) { return text.substr(a + (text[a] == ' '), b - a - (text[a] == ' ')); };
    for (size_t i = 0; i < cuts.size(); i++)
        for (size_t k = rows == 3 ? i + 1 : i; k < (rows == 3 ? cuts.size() : i + 1); k++) {
            std::vector<std::string> all{part(0, cuts[i])};
            if (rows == 3) all.push_back(part(cuts[i], cuts[k]));
            all.push_back(part(cuts[k], text.size()));
            size_t most = 0;
            for (const std::string& a : all) most = std::max(most, a.size());
            if (most < longest) longest = most, best = all;
        }
    return best;
}

// the first number of three digits in a text, plus `more`, in the digits of that text
std::string number_in(const std::string& text, int more) {
    for (const size_t each : {1, 3}) {
        const auto digit = [&](size_t i) { return each == 1 ? (i < text.size() && text[i] >= '0' && text[i] <= '9' ? text[i] - '0' : -1) : text.compare(i, 2, "\xEF\xBC") == 0 && (uint8_t)text[i + 2] >= 0x90 && (uint8_t)text[i + 2] <= 0x99 ? (uint8_t)text[i + 2] - 0x90 : -1; };
        for (size_t i = 0; i + 3 * each <= text.size(); i++) {
            if (digit(i) < 0 || digit(i + each) < 0 || digit(i + 2 * each) < 0) continue;
            std::string out;
            for (const char c : std::to_string(100 * digit(i) + 10 * digit(i + each) + digit(i + 2 * each) + more)) out += each == 1 ? std::string(1, c) : "\xEF\xBC" + std::string(1, (char)(0x90 + c - '0'));
            return out;
        }
    }
    return "";
}

class Work {
public:
    Work() : thread_([this] { loop(); }) {}
    ~Work() {
        {
            std::lock_guard lock(mutex_);
            closed_ = true;
        }
        wake_.notify_one();
        thread_.join();
    }
    // a job that still waits for the same `kind` of the same page is outdated and goes; the order is the one of asking
    void run(const void* page, int kind, std::function<void()> job) {
        {
            std::lock_guard lock(mutex_);
            std::erase_if(jobs_, [&](const Job& o) { return o.page == page && o.kind == kind; });
            jobs_.push_back({page, kind, std::move(job)});
        }
        wake_.notify_one();
    }
    bool busy() {
        std::lock_guard lock(mutex_);
        return running_ || !jobs_.empty() || !done_.empty();
    }
    void done(std::function<void()> result) {
        std::lock_guard lock(mutex_);
        done_.push_back(std::move(result));
    }
    void take() {
        for (;;) {
            std::function<void()> next;
            {
                std::lock_guard lock(mutex_);
                if (done_.empty()) return;
                next = std::move(done_.front());
                done_.pop_front();
            }
            next();
        }
    }

private:
    void loop() {
        platform::set_thread_name("level map");
        platform::set_background_priority(platform::thread_id(), true);
        std::unique_lock lock(mutex_);
        for (;;) {
            wake_.wait(lock, [this] { return closed_ || !jobs_.empty(); });
            if (closed_) return;
            std::function<void()> job = std::move(jobs_.front().run);
            jobs_.pop_front();
            running_ = true;
            lock.unlock();
            job();
            job = nullptr;
            lock.lock();
            running_ = false;
        }
    }

    std::mutex mutex_;
    std::condition_variable wake_;
    struct Job {
        const void* page;
        int kind;
        std::function<void()> run;
    };
    std::deque<Job> jobs_;
    std::deque<std::function<void()>> done_;
    bool closed_ = false, running_ = false;
    std::thread thread_;
};

struct Way {
    const Join* join;
    const Room* room[2];
    const Mark* at[2];
};

constexpr char kScissors = 'x';
struct Guide {
    enum Sign { Title, Letters, Number, Bar, Dashes, Dots, Unknown, Count, Later, Height, Spikes };  // the order of Source::help
};
enum Said : char { kColorless = 'S', kStarSaid = (char)128, kHeartSaid, kSaveSaid, kThingSaid, kBonusSaid, kCardSaid, kWayOut, kOneWay };  // beyond the letters and item()
constexpr char item(int n) { return (char)(n + 1); }
// what the texts of Source::names say, in their order: the kinds of level_map and level_art, and those above
const std::string kSaid[] = {{kColorless}, {kStarSaid}, "P", {kHeartSaid}, {kSaveSaid}, {kThingSaid}, {kBonusSaid}, "z", "j", "v", "n", {kCardSaid}, "c", "w", {'N', 'm', item(53), item(54), item(55), item(56), item(57)}, "RBVYG", "r", "l", "q",
                             "h", "to", "i", "d", {item(51)}, {item(15)}, {kWayOut}, {kOneWay}, "C", "W"};
struct Message {
    char kind;
    const char *file, *label;
};
// what the game itself has a name for
constexpr Message kMessages[] = {{'g', "ItemName", "ItemName_PNL_HEI_G"}, {'y', "ItemName", "ItemName_PNL_HEI_Y"}, {'s', "ItemName", "ItemName_PNL_MUC_B"}, {'p', "ItemName", "ItemName_PNL_PAINKY"}, {'b', "ItemName", "ItemName_PNL_BIG_KINOKO"},
                                 {'x', "Global", "MainMenu_help_Y"}, {'k', "TownGallery", "TN_GalleryCard_01"}, {'e', "TownGallery", "TN_GalleryCard_02"}, {'f', "TownGallery", "TN_GalleryCard_03"}, {'a', "TownGallery", "TN_GalleryCard_04"},
                                 {'u', "TownGallery", "TN_GalleryCard_05"}, {item(0), "ItemName", "ItemName_KEY_R2_KINOPIO_TUNIC"}, {item(1), "ItemName", "ItemName_KEY_R2_KINOPIO_PANTS"}, {item(2), "ItemName", "ItemName_KEY_R2_KINOPIO_SHOES"},
                                 {item(3), "ItemName", "ItemName_KEY_R2_KINOPIO_BOOK"}, {item(4), "ItemName", "ItemName_KEY_PERMIT"}, {item(6), "ItemName", "ItemName_KEY_Y3_TOGEZO_STING"}, {item(8), "ItemName", "ItemName_KEY_B3_SHEET"},
                                 {item(9), "ItemName", "ItemName_KEY_B3_CAGE"}, {item(11), "ItemName", "ItemName_KEY_B3_FAVORITE_BOOK"}, {item(12), "ItemName", "ItemName_KEY_B3_SOMETHING"}, {item(16), "ItemName", "ItemName_KEY_Y4_CAFE_KEY"},
                                 {item(17), "ItemName", "ItemName_KEY_Y4_CARD_KEY"}, {item(18), "ItemName", "ItemName_KEY_OB_TRUNK_KEY"}, {item(19), "ItemName", "ItemName_KEY_G2_STAR_PIECE_1"}, {item(20), "ItemName", "ItemName_KEY_G2_STAR_PIECE_2"},
                                 {item(21), "ItemName", "ItemName_KEY_G2_STAR_PIECE_3"}, {item(22), "ItemName", "ItemName_KEY_G2_STAR_PIECE_4"}, {item(23), "ItemName", "ItemName_KEY_G2_STAR_PIECE_5"}, {item(24), "ItemName", "ItemName_KEY_V2_SEA_MEMO_1"},
                                 {item(25), "ItemName", "ItemName_KEY_V2_SEA_MEMO_2"}, {item(26), "ItemName", "ItemName_KEY_V2_SEA_MEMO_3"}, {item(27), "ItemName", "ItemName_KEY_V2_SEA_MEMO_4"}, {item(28), "ItemName", "ItemName_KEY_V2_SEA_MEMO_5"},
                                 {item(29), "ItemName", "ItemName_KEY_VB_MUC_LETTER"}};

bool uncoloured(const Mark& m) { return m.kind == lm::Spot || (m.kind == lm::Find && m.colour == 'S'); }

struct Scene {
    std::string course;
    std::shared_ptr<lm::Map> read = std::make_shared<lm::Map>();  // what the files say: every scene of this level has the same one
    lm::Map& map = *read;
    std::shared_ptr<const level_layout::Level> layout;
    std::vector<Room> rooms;
    std::vector<bool> laid;
    std::vector<std::shared_ptr<const Storeys>> storeys;
    std::vector<Way> ways;
    std::vector<std::vector<std::string>> names;
    std::map<std::string, size_t> asked;
    std::vector<bool> always;  // of these conditions: also true while everything is shown
    lm::AreaKind usual = lm::Floor;
    Art art;
    std::shared_ptr<std::map<char, std::string>> said = std::make_shared<std::map<char, std::string>>();  // what the signs of each kind are

    static constexpr const char* kVersions[] = {"", "_A_PM", "_PM", "_A"};
    const Room* room(const std::string& name) const {
        for (const char* end : kVersions)
            for (const Room& r : rooms)
                if (name == r.map->id + end) return &r;
        return nullptr;
    }
    const Storeys& of(const Room& r) const { return *storeys[r.index]; }
    const Room* placed(std::string_view id) const {
        const auto r = std::find_if(rooms.begin(), rooms.end(), [&](const Room& o) { return std::string_view(o.map->id).substr(4) == id; });
        return r == rooms.end() ? nullptr : &*r;
    }
    static bool is(const char* name, const Room& r) { return r.map->id.compare(4, std::string::npos, name) == 0; }
    const Piece& first(const Room& r) const { return *std::find_if(layout->pieces.begin(), layout->pieces.end(), [&](const Piece& p) { return is(p.room, r); }); }
    const Piece& piece(const Room& r, const Mark& m) const {
        if (m.kind == lm::Save)
            for (const Piece& p : layout->pieces)
                if (is(p.room, r) && p.detail() && p.in.contains(m.at[0], m.at[2])) return p;
        return piece(r, m.at[0], m.at[1], m.at[2], uncoloured(m) ? m.flag : -1);
    }
    const Piece& piece(const Room& r, float x, float y, float z, int flag = -1) const {
        const Piece *whole = nullptr, *part = nullptr, *any = nullptr;
        for (const Piece& p : layout->pieces) {
            if (!is(p.room, r)) continue;
            if (flag >= 0 && std::find(p.spots.begin(), p.spots.end(), flag) != p.spots.end()) return p;
            if (!any || (p.holds(x, y, z) && !any->holds(x, y, z))) any = &p;
            if (p.whole()) whole = &p;
            else if (!part && holds(p, x, y, z) && (flag < 0 || p.spots.empty())) part = &p;
        }
        return *(part ? part : whole ? whole : any);
    }
    // on the ground that is drawn by hand, if the piece has some
    std::optional<bool> drawn(const Piece& p, float x, float z) const {
        constexpr float kNear = 3;
        std::optional<bool> any;
        for (const level_layout::Shape& o : layout->shapes) {
            if (&layout->pieces[o.piece] != &p || o.style > o.Over) continue;
            any = false;
            const Points& all = o.points[0];
            bool in = false;
            for (size_t i = 0, k = all.size() - 1; i < all.size(); k = i++) {
                const auto &a = all[k], &b = all[i];
                const float dx = b[0] - a[0], dz = b[1] - a[1], t = std::clamp(((x - a[0]) * dx + (z - a[1]) * dz) / std::max(1e-6f, dx * dx + dz * dz), 0.0f, 1.0f);
                if (std::hypot(x - a[0] - t * dx, z - a[1] - t * dz) < kNear) return true;
                if ((a[1] > z) != (b[1] > z) && x < a[0] + (z - a[1]) / (b[1] - a[1]) * (b[0] - a[0])) in = !in;
            }
            if (in) return true;
        }
        return any;
    }
    // a floor on a card is its heights and the ground drawn there
    bool holds(const Piece& p, float x, float y, float z) const { return p.holds(x, y, z) && drawn(p, x, z).value_or(true); }
    const std::string* says(char kind) const {
        const auto i = said->find(kind);
        return i == said->end() ? nullptr : &i->second;
    }
    static bool solid(const level_layout::Shape& o) { return o.style < o.Sea && o.style != o.Dashed; }
    // nothing of it can be drawn larger than on the page
    bool bare(const Piece& p) const {
        return !(p.drawn && level_plan::extent(*placed(p.room), p).w > 0) && std::none_of(layout->shapes.begin(), layout->shapes.end(), [&](const level_layout::Shape& o) { return &layout->pieces[o.piece] == &p && solid(o); });
    }
    int number(const Room& r) const {
        const auto& all = layout->order;
        return (int)(std::find_if(all.begin(), all.end(), [&](const char* n) { return is(n, r); }) - all.begin()) + 1;
    }
    bool met(const char* when, const std::vector<bool>& met) const { return !*when || met[asked.at(when)]; }
    std::vector<int> standing() const {
        std::vector<int> out;
        for (const Room& r : rooms) out.push_back(r.standing);
        return out;
    }
    bool settle();
};

bool Scene::settle() {
    ways.clear();
    laid.clear();
    for (const Join& j : layout->joins) {
        Way w{&j, {}, {}};
        for (int k = 0; k < 2; k++) {
            const std::string_view end = k ? j.to : j.from;
            const size_t cut = end.find('/');
            w.room[k] = placed(end.substr(0, cut));
            if (!w.room[k]) break;
            for (const Mark& m : w.room[k]->map->marks)
                if ((m.kind == lm::Exit || m.kind == lm::Landing) && m.exit == end.substr(cut + 1)) w.at[k] = &m;
        }
        if (w.room[0] && w.room[1] && w.at[0] && w.at[1]) ways.push_back(w);
    }
    for (const Room& r : rooms) laid.push_back(std::any_of(layout->pieces.begin(), layout->pieces.end(), [&](const Piece& p) { return is(p.room, r); }));
    return std::all_of(rooms.begin(), rooms.end(), [&](const Room& r) { return laid[r.index] || !r.known(); });
}

// the same level with other bridges and gates
std::shared_ptr<Scene> changed(const Scene& from, const std::vector<int>& standing) {
    auto s = std::make_shared<Scene>(from);
    for (Room& r : s->rooms) {
        if (r.standing == standing[r.index]) continue;
        r.stand(standing[r.index]);
        s->storeys[r.index] = std::make_shared<const Storeys>(r);
    }
    s->settle();
    return s;
}

enum class Foot { Middle, Pin };

struct Marker {
    ImagePtr icon;
    float x = 0, y = 0, tall = 0, strength = 1;
    int n = 1, storey = 0;  // closer: 1 on a floor over Mario's, -1 under it
    bool rimmed = false, lit = false, stays = false;
    float first_x = 0, first_y = 0;
    float foot_x = 0, foot_y = 0;  // from its middle to what stands on its place
    float number_x = .38f, number_y = .32f;
    const std::string* says = nullptr;
    const Piece* of = nullptr;
};

struct Person {
    ImagePtr icon;
    float x, z;
    double since;
};

struct Stamp {
    ImagePtr image;
    Rect at;
    Color tint = kWhite;
    float turn = 0;
    float x = kOwnMiddle, y = 0;  // the place on the map it belongs to
    Rect all;                     // around that place: everything that belongs to it
    const char* letter = nullptr;
    bool fresh = false;  // not in the layout before or after this one
    const std::string* says = nullptr;
    const Piece* of = nullptr;  // the piece it stands on

    static constexpr float kOwnMiddle = level_plan::kMost;
    std::array<float, 2> place() const { return x == kOwnMiddle ? std::array{at.cx(), at.cy()} : std::array{x, y}; }
};
Rect join(const Rect& a, const Rect& b) {
    const float l = std::min(a.x, b.x), t = std::min(a.y, b.y);
    return {l, t, std::max(a.right(), b.right()) - l, std::max(a.bottom(), b.bottom()) - t};
}
// these signs, from `first` on, belong to one place: they stay together when the map grows
void belong(std::vector<Stamp>& all, size_t first, float x, float y) {
    float left = 0, top = 0, right = 0, low = 0;
    for (size_t i = first; i < all.size(); i++) {
        const Rect& r = all[i].at;
        left = std::min(left, r.x - x), top = std::min(top, r.y - y), right = std::max(right, r.right() - x), low = std::max(low, r.bottom() - y);
    }
    for (size_t i = first; i < all.size(); i++) all[i].x = x, all[i].y = y, all[i].all = {left, top, right - left, low - top};
}
void tell(std::vector<Stamp>& all, size_t first, const std::string* says, const Piece* of) {
    for (size_t i = first; i < all.size(); i++) all[i].says = says, all[i].of = of;
}

Stamp weaker(Stamp s, float share) {
    if (share < 1) s.tint = faded((float)(s.tint >> 24) / 255 * share);
    return s;
}

// a point p of a drawing is at p * k + (x, y) on the page
struct Fit {
    float k = 1, x = 0, y = 0;
    bool operator==(const Fit&) const = default;
    Rect of(const Rect& r) const { return {x + r.x * k, y + r.y * k, r.w * k, r.h * k}; }
};

// what was touched last: its words beside it
struct Note {
    ImagePtr panel;
    float x = 0, y = 0;  // on the whole level's normal picture
    Rect sign;           // around that place, for marks of size 1
    float left = 0;      // seconds
    bool fixed = false;  // it is a place of the page, not of the map
};

// what a window shows: the scale (1 = the normal picture) and the place in its middle, as a point of the whole level's normal picture
struct View {
    float scale = 1, x = 0, y = 0;
};

// the part of the map that the window showed when it rested, as sharp as the display
struct Sharp {
    ImagePtr image;
    Rect at;  // on the whole level's normal picture
};

float mark_size(float scale) { return std::clamp(std::sqrt(scale), 1.0f, 1.45f); }  // grows less than the map, so marks that touch on the page come apart

// r without `hole`
std::vector<Rect> around(const Rect& r, const Rect& hole) {
    const Rect h = r.both(hole);
    if (h.w <= 0 || h.h <= 0) return {r};
    std::vector<Rect> out;
    for (const Rect& p : {Rect{r.x, r.y, r.w, h.y - r.y}, {r.x, h.bottom(), r.w, r.bottom() - h.bottom()}, {r.x, h.y, h.x - r.x, h.h}, {h.right(), h.y, r.right() - h.right(), h.h}})
        if (p.w > 0 && p.h > 0) out.push_back(p);
    return out;
}
// whole pixels: what lies in two parts beside each other leaves no gap between them
Rect inner(const Rect& r) {
    constexpr float kNear = .01f;
    const float x = std::ceil(r.x - kNear), y = std::ceil(r.y - kNear);
    return {x, y, std::floor(r.right() + kNear) - x, std::floor(r.bottom() + kNear) - y};
}

// where the ground is too dark for brown letters, one value for kCell x kCell pixels
struct Dark {
    static constexpr int kCell = 4;
    int w, h;
    std::vector<uint8_t> cells;
    explicit Dark(const Raster& b) : w(b.w() / kCell), h(b.h() / kCell), cells((size_t)w * h) {
        for (int i = 0; i < w * h; i++) {
            const uint8_t* p = b.at(i % w * kCell + kCell / 2, i / w * kCell + kCell / 2);
            cells[i] = .3f * p[0] + .59f * p[1] + .11f * p[2] + .9f * (float)(255 - p[3]) < 150;
        }
    }
};

// one drawing of the level: the page itself, or the piece Mario is in, closer
struct Drawing {
    level_layout::Page board;
    const Piece* of = nullptr;
    std::shared_ptr<const Storeys> storeys;  // of a whole room, closer
    Rect window;
    float w = 0, h = 0, mark = 1;
    float k = 1, left = 0, top = 0;  // a point p of the page is at p * k + (left, top) here
    float apart = 1;                 // so much larger than the normal picture: dots and dashes lie as far apart as there
    float letters = 1;               // texts are made so much larger than they are shown, for a few sizes only
    Fit at;                          // where it was drawn last
    std::vector<Stamp> ground;
    Stamp rim, badge;  // badge: the number of the room, in the corner of the window
    std::vector<level_plan::Sprite> rooms;  // of each piece
    std::vector<int> standing;
    std::shared_ptr<const Dark> dark;
    std::array<ImagePtr, 4> edges;
    std::vector<Stamp> under, over;

    bool larger_than_window() const { return w > window.w + 1 || h > window.h + 1; }
    // the piece a mark of `p` stands on here; all whole drawings of a room are the same ground
    const Piece* seat(const Piece& p) const {
        if (!of) return &p;
        return of == &p || (of->whole() && (p.whole() || p.detail()) && of->front == p.front && !strcmp(of->room, p.room)) ? of : nullptr;
    }
    std::array<float, 2> on(const level_layout::Level& l, const Piece& p, float x, float z) const {
        const level_layout::Place& o = board.places[&p - l.pieces.data()];
        return {o.x + x * o.scale, o.z + z * o.scale};
    }
};

// the same drawing k times as large, without any picture: to lay out its marks and to paint a part of it
Drawing larger(const Drawing& d, float k) {
    constexpr float kTextSteps = 8;
    Drawing out;
    out.board = level_layout::moved(d.board, k, 0, 0);
    out.board.card = {};
    out.of = d.of;
    out.storeys = d.storeys;
    out.window = d.window;
    out.w = d.w * k, out.h = d.h * k;
    out.k = d.k * k, out.left = d.left * k, out.top = d.top * k;
    out.mark = mark_size(out.k);
    out.apart = k;
    out.letters = std::round(out.mark * kTextSteps) / kTextSteps / out.mark;
    out.dark = d.dark;
    return out;
}

// how much of a place on the page is too dark for brown letters
float darkness(const Dark& b, const Rect& at) {
    constexpr int kAcross = 16, kDown = 4;
    int n = 0;
    for (int i = 0; i < kAcross * kDown; i++) {
        const int x = (int)std::floor((at.x + at.w * ((float)(i % kAcross) + .5f) / kAcross) / Dark::kCell), y = (int)std::floor((at.y + at.h * ((float)(i / kAcross) + .5f) / kDown) / Dark::kCell);
        if (x >= 0 && y >= 0 && x < b.w && y < b.h) n += b.cells[(size_t)y * b.w + x];
    }
    return at.w * at.h * (float)n / (kAcross * kDown);
}

ImagePtr shown_only(ImagePtr b) {
    b->once = true;
    return b;
}

struct Round {
    float x, y, r;
};
// how far a point is from a line, or from an area; `near` becomes the place on it
float away_from(const Points& line, float x, float y, bool area, std::array<float, 2>* near = nullptr) {
    float least = level_plan::kMost;
    bool in = false;
    std::array<float, 2> best{x, y};
    for (size_t i = area ? 0 : 1; i < line.size(); i++) {
        const auto &a = line[i ? i - 1 : line.size() - 1], &b = line[i];
        const float dx = b[0] - a[0], dy = b[1] - a[1], t = std::clamp(((x - a[0]) * dx + (y - a[1]) * dy) / std::max(1e-6f, dx * dx + dy * dy), 0.0f, 1.0f);
        const float px = a[0] + t * dx, py = a[1] + t * dy;
        if (const float far = std::hypot(x - px, y - py); far < least) least = far, best = {px, py};
        if ((a[1] > y) != (b[1] > y) && x < a[0] + (y - a[1]) / (b[1] - a[1]) * dx) in = !in;
    }
    if (area && in) return 0;
    if (near) *near = best;
    return least;
}
// a letter or number with its arrow, or an arrow out of the level
struct Letter {
    std::vector<Stamp> stamps;
    bool exit = false;
};
Round round(const Rect& r) { return {r.cx(), r.cy(), .46f * std::min(r.w, r.h)}; }
// the share of one that the others cover
float hidden(const Round& own, const std::vector<Round>& all) {
    int n = 0, in = 0;
    for (int i = -4; i <= 4; i++)
        for (int k = -4; k <= 4; k++) {
            if (i * i + k * k > 16) continue;
            const float x = own.x + (float)i * own.r / 4, y = own.y + (float)k * own.r / 4;
            in++;
            n += std::any_of(all.begin(), all.end(), [&](const Round& o) { return std::hypot(o.x - x, o.y - y) < o.r; });
        }
    return (float)n / (float)in;
}
// the share of a bar that it covers, once that is enough to miss the bar
float crossed(const std::vector<Round>& bar, const std::vector<Round>& by) {
    const auto n = std::count_if(bar.begin(), bar.end(), [&](const Round& p) { return std::any_of(by.begin(), by.end(), [&](const Round& o) { return std::hypot(o.x - p.x, o.y - p.y) < o.r; }); });
    const float part = (float)n / (float)bar.size();
    return part > .3f ? part : 0;
}
float shared(const Rect& a, const Rect& b) { return std::max(0.0f, std::min(a.right(), b.right()) - std::max(a.x, b.x)) * std::max(0.0f, std::min(a.bottom(), b.bottom()) - std::max(a.y, b.y)); }

enum class Look { Plain, Grey, Dark, Lit, Pale };  // Pale: a spot for later

float within(float v, float least, float most) { return std::max(least, std::min(most, v)); }

struct Page;

struct Shared {
    LevelHud::Source source;
    State state;
    Work work;
    bool shown[3] = {true, true, true}, large = false, help = false, controlled = false;
    int opened = -1, picked = -1;  // the piece that is shown large, and the one picked on the page of the level; -1: Mario's, wherever he goes
    int pressed = -1;
    unsigned touched = 0;
    std::vector<LevelHud::Point> fingers;
    LevelHud::Point pressed_at{};
    bool tap = false;

    enum Job { Load, Ground, Level, Rim, Near, Zoom };
    void run(const std::shared_ptr<Page>& page, Job kind, std::function<std::function<void()>()> job);
};

struct Page : std::enable_shared_from_this<Page> {
    Page(Shared& hud, const std::string& course, int w, int h) : hud(hud), course(course), w(w), h(h), at(w, h), unit(at.unit) {}

    void begin(std::shared_ptr<Scene> known);
    void enter(std::shared_ptr<Scene> s);
    void update();
    void draw(Canvas& c, float dt);
    void draw_round(Canvas& c, const Rect& to, bool down, bool cards) const;
    bool drawn() const { return scene && level && (room || room_key.empty()); }
    bool shows() { return known && !astray(); }
    bool busy() const { return !failed && (!scene || map.empty() || (known && !drawn())); }
    void spare() {
        for (auto* all : {&dark, &grey, &lit, &pale}) all->clear();
        numbers.clear();
        discs.clear();
        words.clear();
        sharp = sharp_before = {};
        sharp_asked.clear();
    }

    // the view of the large picture
    void zoom(float factor, std::optional<std::array<float, 2>> at);
    void move(float dx, float dy);
    void normal();
    void centre();
    void door(int step);
    void filter(int step);
    void reset();
    void rest();  // what is made again when it is needed goes, the view stays
    void leave();
    void leave_door() { door_text.clear(); }
    void open(int piece);  // large; -1: Mario's
    void close_room();
    void pick(int step);
    void tap(float x, float y);
    bool is_large() const { return large; }
    bool elsewhere() const { return subject() != stands; }

    Shared& hud;
    const std::string course;
    const int w, h;
    const Layout at;
    const float unit;
    std::shared_ptr<Scene> scene;
    ImagePtr back;
    std::atomic<bool> gone{false};
    bool failed = false;
    std::array<Rect, 3> filters{};
    Rect game, settings, help, close, level_button, free;

private:
    using DrawingPtr = std::shared_ptr<Drawing>;

    std::shared_ptr<Scene> read() const;
    void follow(const std::string& map);
    bool astray();
    bool open(const Room& r) const;
    bool been(const Room& r) const;
    bool finished() const;
    void layout();
    void stand(float dt);
    using Flags = std::vector<bool>;
    Flags opened() const;
    // the piece that is shown large, or on the card
    const Piece* subject() const { return hud.large && hud.opened >= 0 ? &scene->layout->pieces[hud.opened] : stands; }
    int subject_storey() const { return subject() == stands ? storey : kAnyStorey; }
    int index(const Piece* p) const { return (int)(p - scene->layout->pieces.data()); }
    const Piece* opens(const Piece& p) const;
    const Piece* room_at(float x, float y) const;
    Flags framed() const;
    void read_sign(float x, float y);
    void draw_note(Canvas& c, float dt);
    ImagePtr panel_of(const std::string& text) const;
    std::array<float, 2> whole(const Drawing& d, const Stamp& s, float x, float y, float size) const;
    Rect seen(const Stamp& s, const Drawing& l, const Drawing& d, const Fit& at, float lit = 0) const;
    const std::string* told(int sign) const { return sign < (int)hud.source.help.size() ? &hud.source.help[sign] : nullptr; }  // the words of the guide
    void plans();
    // `was`: an earlier drawing of this page, whose rooms are taken over where nothing changed
    DrawingPtr overview(const Scene& s, const Flags& framed, const Flags& seen, const Flags& met, const Drawing* was = nullptr) const;
    // `page`: has the rooms around this one, and this one itself until it is painted in its new size (`sharp`)
    DrawingPtr closer(const Scene& s, const Piece& of, int storey, bool large, const Flags& seen, const Flags& met, const Drawing* page = nullptr, bool sharp = true) const;
    bool there(const Scene& s, const Piece& p, const Flags& seen, const Flags& met) const {
        const Room* r = s.placed(p.room);
        return r && seen[r->index] && s.met(s.layout->papers[p.sheet], met);
    }
    void shapes(Raster& out, const Scene& s, const Drawing& d, const Flags& seen, const Flags& met, bool over) const;
    std::vector<Points> bars_behind(const Scene& s, const Drawing& d, const Flags& seen, const Flags& met) const;
    void rooms(Raster& out, const Scene& s, Drawing& d, const Flags& seen, const Flags& met, const Drawing* was) const;
    ImagePtr sharp_part(const Scene& s, const Drawing& of, const Fit& at, int storey, const Flags& seen, const Flags& met) const;
    level_plan::Sprite by_hand(const Scene& s, const Drawing& d, const Piece& p, const Flags& met, bool under) const;
    Stamp rim(const Scene& s, const Drawing& d, const Flags& framed, const Flags& seen, const Flags& met) const;
    std::set<const Piece*> beside(const Scene& s, const Piece& of) const;
    void show(DrawingPtr d, bool wanted);
    size_t now() const;
    std::string sign(char kind) const;
    char kind(const Room& r, const std::string& person) const;
    bool sought() const;
    bool healer(const std::string& person) const;
    bool heals(const Room& r) const;

    // the marks of a drawing; `under` lie below the people of the room
    void mark(Drawing& d) const;
    std::vector<Letter> mark_signs(Drawing& d) const;
    std::vector<Round> mark_spots(Drawing& d, const std::vector<std::vector<Round>>& clear) const;
    void mark_things(Drawing& d, const std::vector<Round>& covers, const std::vector<std::vector<Round>>& bars, const std::vector<std::vector<Round>>& clear) const;
    std::array<float, 2> onto_paper(const Drawing& d, const Letter& own) const;
    void step_aside(const Drawing& d, std::vector<Letter>& letters, const std::vector<Round>& spots, const std::vector<std::vector<Round>>& bars) const;
    Rect by_hand_only(const Drawing& d, const Piece& p) const;
    void set_beside(const Drawing& d, std::vector<Marker>& marks, const std::vector<Round>& covers, const std::vector<std::vector<Round>>& bars, const std::vector<std::vector<Round>>& clear) const;
    int floor_of(const Drawing& d, const Room& r, float x, float y, float z) const;
    void show_floor(Drawing& d, std::vector<Stamp>& to, const Marker& k) const;
    std::vector<std::vector<Round>> bars(const Drawing& d) const;
    std::vector<std::vector<Round>> traces(const Drawing& d) const;
    void mark_names(Drawing& d) const;
    std::vector<Marker> crowd(const Drawing& d);
    void put(std::vector<Marker>& all, const ImagePtr& icon, float x, float y, float tall, Foot foot, int storey, char says, const Piece* of, float near = kHidden) const;
    void show(std::vector<Stamp>& to, const Marker& m, std::vector<Stamp>* numbers_to = nullptr) const;  // its number goes there
    void show_count(std::vector<Stamp>& to, float x, float y, float mark, int n, float letters = 1, const Piece* of = nullptr) const;
    void stamp_top();
    void paint(Canvas& c, const Stamp& s) const { paint(c, s, Fit{}); }
    void draw_drawing(Canvas& c, Drawing& d, const Drawing* before, float dt);
    void paint(Canvas& c, const Stamp& s, const Fit& at) const;
    void paint_ground(Canvas& c, const Drawing& d, const Fit& at, const Sharp& sharp, const Rect& in, float strength) const;
    void paint_marks(Canvas& c, const Drawing& d, const Fit& at, bool over) const;
    float inside(const Drawing& d, float x, float y) const;

    Drawing* picture() const { return (large ? room : level).get(); }
    float most(const Drawing& d) const { return std::max(kMostScale / d.k, kRoomMost); }
    Fit fit(const Drawing& d, const View& v) const;
    View within_limits(const Drawing& d, View v, float below = 0) const;
    View usual(const Drawing& d, float dt);
    void look(const View& v);
    float below() const { return (kRound + 24) * unit; }  // so far the map goes up, out from under the button
    void go(const View& v);
    void step(float dt);
    void lay_out(float scale, bool fading);
    void sharpen();
    std::optional<std::array<float, 2>> mario(const Drawing& d) const;
    void sample(Raster& out, int sign, float x, float y, float k) const;
    ImagePtr explained() const;

    // the number the page gives the room, or nothing
    std::string numbered(const Room& r) const {
        const std::string own = std::to_string(scene->number(r));
        return std::any_of(scene->layout->signs.begin(), scene->layout->signs.end(), [&](const level_layout::Sign& s) { return !*s.exit && own == s.text; }) ? own : "";
    }
    bool carded() const { return board.card.w > 0; }
    template <class At> std::array<float, 2> on(const Drawing& d, const Piece& p, const At& at) const { return d.on(*scene->layout, p, at[0], p.front ? -at[1] : at[2]); }
    std::array<float, 2> on(const Drawing& d, const Piece& p, const Points& at) const { return d.on(*scene->layout, p, board.of(at)[0], board.of(at)[1]); }
    enum class Left { None, Later, Now };
    Left left(const Mark& m) const;
    const level_layout::Change* change(int flag) const {
        const auto& all = scene->layout->changes;
        const auto c = std::find_if(all.begin(), all.end(), [&](const level_layout::Change& o) { return o.flag == flag; });
        return c == all.end() ? nullptr : &*c;
    }
    std::vector<bool> met() const {
        std::vector<bool> out;
        for (size_t i = 0; i < scene->always.size(); i++) out.push_back(holds(i));
        return out;
    }
    bool shows(const level_layout::Sign& s) const { return holds(s.when) && found(scene->layout->pieces[s.piece]); }
    bool leads_on(const level_layout::Sign& s) const {  // the other side of this letter is on the page
        const auto& all = scene->layout->signs;
        return std::any_of(all.begin(), all.end(), [&](const level_layout::Sign& o) { return !strcmp(o.text, s.text) && o.end != s.end && shows(o); });
    }
    bool can_leave(const char* when) const { return when && holds(when); }
    bool holds(size_t asked) const { return (scene->always[asked] && hud.source.all) || hud.state.holds(scene->map.asked[asked]); }
    bool holds(const char* when) const { return !*when || holds(scene->asked.at(when)); }
    bool found(const Piece& p) const {
        const Room* r = scene->placed(p.room);
        return r && open(*r) && holds(scene->layout->papers[p.sheet]);
    }
    ImagePtr disc(const std::string& sign, bool grey) const;
    ImagePtr arrow() const;
    ImagePtr chevron() const;
    ImagePtr closing() const;
    ImagePtr returning() const;
    ImagePtr frame() const;
    ImagePtr word(const std::vector<std::string>& lines, float tall, uint32_t fill = kBrown) const;

    ImagePtr icon(const std::string& name) const { return scene->art.get(name); }
    ImagePtr star(char colour, bool got) const {
        const size_t i = kStars.find(colour);
        return icon("GoalStar.0" + std::to_string(got ? (i == kStars.npos ? 0 : i) : 6));
    }
    ImagePtr looking(const ImagePtr& b, Look look) const;
    Rect box(float x, float y, float width, float high) const { return {x * unit, y * unit, width * unit, high * unit}; }
    Rect panel() const { return box(kMargin + 20, kBoardY + 18, at.right() - kMargin - 40, at.bottom() - kBoardY - 68); }
    float mario_y() const { return here->map->side ? 0 : hud.state.y(); }
    float mario_z() const { return here->map->side ? -hud.state.y() : hud.state.z(); }

    level_layout::Page board;
    DrawingPtr level, room, before;
    DrawingPtr painted;  // the newest drawing of the page; only the worker uses it
    const Room* here = nullptr;
    bool known = false, off_map = false, healing = false, large = false, healed = false;
    std::array<int, 3> asked{};
    std::string map, room_key, level_key, rim_key;
    std::vector<int> standing;
    int storey = 0, part = -1;
    size_t stamped = 0;
    unsigned changes = ~0u, touched = ~0u, looked_at = ~0u;
    const Piece* stands = nullptr;
    const Piece* next_stands = nullptr;
    int next_storey = 0, next_part = -1;
    float stays = 0;
    double looked = 0, turned = 0;
    float mx = kLost, mz = 0, fade = 1;
    bool offered[3] = {};
    Stamp card;              // the paper below the close-up of Mario's room: the level moves under it
    View view, shown, left_at;  // chosen; as drawn; where a way to another view began
    bool chosen = false, about_mario = false;
    float gliding = 1, still = 0;
    const Piece* viewed = nullptr;
    std::map<const Piece*, View> views;  // of the rooms that were left for the page of the level
    Note note;
    std::vector<Stamp> people;  // as drawn last
    Rect mario_at;
    Fit drawn_at;
    DrawingPtr signs, signs_before;  // the marks as laid out for a scale: the picture itself or larger()
    Sharp sharp, sharp_before;
    std::string sharp_asked;
    float signs_share = 1, sharp_share = 1;
    std::string door_text;
    std::map<std::string, float> lit_doors;
    int door_end = -1;
    float control = 0;
    DrawingPtr stamped_level, stamped_room;
    std::vector<Person> stood;
    std::vector<Stamp> stamps, name;
    float ring_share = 1;  // of the height of the round frame, without its soft edge
    ImagePtr guide;
    mutable std::unordered_map<uint64_t, ImagePtr> dark, grey, lit, pale;
    mutable std::map<int, ImagePtr> numbers;
    mutable std::map<std::pair<std::string, bool>, ImagePtr> discs;
    mutable ImagePtr triangle, height, cross, leftward, pointer, ring;
    mutable std::map<std::pair<std::string, int>, ImagePtr> words;
};

void Shared::run(const std::shared_ptr<Page>& page, Job kind, std::function<std::function<void()>()> job) {
    work.run(page.get(), kind, [this, page, job = std::move(job)] {
        if (page->gone) return;
        std::function<void()> then;
        try {
            then = job();
        } catch (const std::exception&) {
        }
        work.done([page, then = std::move(then)] {
            if (page->gone) return;
            if (then) then();
            else page->failed = true;
        });
    });
}

std::shared_ptr<Scene> Page::read() const {
    const LevelHud::Source& from = hud.source;
    auto s = std::make_shared<Scene>();
    s->course = course;
    s->layout = level_layout::find(s->course);
    if (!s->layout) return nullptr;
    std::vector<std::string> asked;
    const auto want = [&](const char* text) {
        constexpr std::string_view kAll = " | all";  // the end of a condition that "show everything" meets too
        std::string_view when = text ? text : "";
        if (when.empty() || !s->asked.try_emplace(text, asked.size()).second) return;
        s->always.push_back(when.ends_with(kAll));
        if (s->always.back()) when.remove_suffix(kAll.size());
        asked.emplace_back(when);
    };
    const auto ask = [&](const auto& all) {
        for (const auto& o : all) want(o.when);
    };
    const level_layout::Level& l = *s->layout;
    ask(l.signs), ask(l.names), ask(l.texts), ask(l.counts), ask(l.shapes), ask(l.ways), ask(l.icons), ask(l.changes);
    for (const char* when : l.papers) want(when);
    for (const Join& j : l.joins) want(j.out), want(j.back);
    if (!lm::load(from.game, messages(from.game, from.language), s->course, asked, s->map)) return nullptr;
    State now;
    const bool there = now.poll();
    double size[lm::DeepSand + 1] = {};
    std::vector<char> kinds;
    for (const lm::Room& r : s->map.rooms) {
        Room& own = s->rooms.emplace_back();
        own.map = &r;
        own.index = (int)s->rooms.size() - 1;
        for (const level_layout::Shape& o : l.shapes)
            if (o.style == o.Cut && Scene::is(l.pieces[o.piece].room, own)) own.cuts.push_back(o.points[0]);
        own.stand(there ? own.ground(now) : (int)r.changes.size());
        s->storeys.push_back(std::make_shared<const Storeys>(own));
        s->storeys.back()->top(size);
        for (const lm::Person& p : r.people) kinds.push_back(p.kind);
        for (const Mark& m : r.marks)
            if (m.kind == lm::Standing || m.kind == lm::Door || m.kind == lm::Site || (m.kind == lm::Find && from.all)) kinds.push_back(m.colour);
    }
    for (const level_layout::Icon& i : s->layout->icons) kinds.push_back(i.kind);
    kinds.push_back(kScissors);
    std::sort(kinds.begin(), kinds.end());
    kinds.erase(std::unique(kinds.begin(), kinds.end()), kinds.end());
    if (!s->settle()) return nullptr;
    const std::string msg_dir = messages(from.game, from.language);
    for (const level_layout::Name& n : s->layout->names) {
        const std::string text = lm::words(from.game, msg_dir, n.file, n.label);
        if (n.line >= level_layout::kNumber) s->names.push_back({number_in(text, n.line - level_layout::kNumber)});
        else s->names.push_back(lines(text, n.line));
    }
    for (size_t i = 0; i < std::min(std::size(kSaid), from.names.size()); i++)
        for (const char kind : kSaid[i]) (*s->said)[kind] = from.names[i];
    for (const Message& m : kMessages)
        if (std::binary_search(kinds.begin(), kinds.end(), m.kind))
            if (const auto text = lines(lm::words(from.game, msg_dir, m.file, m.label), 0); !text.empty()) (*s->said)[m.kind] = text[0];
    s->usual = level_plan::usual(size);
    if (!level_art::load(from.game, from.folder, from.language, s->course, kinds, s->art)) return nullptr;
    return s;
}

void Page::begin(std::shared_ptr<Scene> known) {
    const auto self = shared_from_this();
    hud.run(
        self, Shared::Load,
        [self, known]() -> std::function<void()> {
            const LevelHud::Source& from = self->hud.source;
            const std::shared_ptr<Scene> s = known ? known : self->read();
            if (!s) return nullptr;
            const Rect to = self->panel();
            const level_layout::Page board = level_layout::place(*s->layout, to.w, to.h);
            Stamp card;
            if (const Rect r = board.card; r.w > 0) {
                const float edge = std::ceil(2 * self->unit), x = std::floor(r.x - edge), y = std::floor(r.y - edge);
                Raster out((int)std::ceil(r.right() + edge - x), (int)std::ceil(r.bottom() + edge - y));
                level_plan::polygon(out, {{r.x - x, r.y - y}, {r.right() - x, r.y - y}, {r.right() - x, r.bottom() - y}, {r.x - x, r.bottom() - y}}, level_layout::kPaper, area(s->course), self->unit);
                card = {nullptr, {x, y, (float)out.w(), (float)out.h()}};
                card.image = shown_only(out.take());
            }
            return [self, s, card, back = shown_only(backdrop(s->art, from.folder, s->course, from.art.get(), self->at, self->w, self->h)), board] {
                self->back = back;
                self->board = board;
                self->card = card;
                self->enter(s);
            };
        });
}

void Page::enter(std::shared_ptr<Scene> s) {
    scene = std::move(s);
    standing = scene->standing();
    if (const ImagePtr ring = icon(kFrame)) ring_share = solid(*ring, 200).h / ring->h;
    const auto words = [&](const std::string& part, float high) { return label(part, high, kBrown, kBrown, kTextLight); };
    const Label whole = words(scene->map.name, 62 * unit);
    if (whole.image) {
        const float x = (kMargin + kTitleWide / 2) * unit, y = (kMargin + kTitleTall / 2 - 9) * unit, space = (kTitleWide - 74) * unit;
        const auto tall = [&](float most, const Label& l) { return l.image ? std::min(most, space * l.image->h / l.image->w) : 0; };
        const float one = tall(62 * unit, whole);
        float two = one * 1.15f;
        std::string first, second;
        const std::string& n = scene->map.name;
        for (size_t i = 1; i + 1 < n.size(); i++) {
            const size_t skip = n[i] == ' ' ? 1 : n.compare(i, 3, "\u3000") == 0 ? 3 : 0;
            if (!skip || i + skip >= n.size()) continue;
            const std::string a = n.substr(0, i), b = n.substr(i + skip);
            const float t = std::min(tall(50 * unit, words(a, 50 * unit)), tall(50 * unit, words(b, 50 * unit)));
            if (t <= two) continue;
            two = t;
            first = a;
            second = b;
        }
        const auto put = [&](const std::string& part, float high, float cy) {
            const Label l = words(part, high);
            if (!l.image) return;
            const float wide = high * l.image->w / l.image->h;
            name.push_back({l.image, {x - whole.inset / 2 * high - wide / 2, cy - high / 2, wide, high}});
        };
        if (first.empty()) put(n, one, y);
        else {
            put(first, two, y - two * .42f);
            put(second, two, y + two * .42f);
        }
    }
    layout();
    update();
}

void Page::update() {
    if (!scene) return;
    const std::string m = hud.state.map();
    if (!m.empty() && m != map) follow(m);
    if (looked_at == hud.state.changes()) return;
    looked_at = hud.state.changes();
    std::vector<int> now;
    for (const Room& r : scene->rooms) now.push_back(r.ground(hud.state));
    if (now == standing) return;
    standing = now;
    hud.run(shared_from_this(), Shared::Ground, [self = shared_from_this(), s = scene, now]() -> std::function<void()> {
        return [self, next = changed(*s, now), now] {
            if (now != self->standing) return;
            if (self->here) self->here = &next->rooms[self->here->index];
            self->scene = next;
            self->plans();
        };
    });
}

void Page::follow(const std::string& m) {
    map = m;
    const Room* now = scene->room(m);
    if (now && now == here) return;
    known = now && scene->laid[now->index];
    here = known ? now : nullptr;
    hud.help = false;
    stands = nullptr;
    off_map = false;
    looked = 0;
    turned = seconds();
    mx = kLost;
    stand(0);
    plans();
}

bool Page::astray() {
    const double now = seconds();
    if (now - looked < kLook) return off_map;
    looked = now;
    const auto drawn = [&](const Piece& p) { return Scene::is(p.room, *here) && scene->drawn(p, hud.state.x(), mario_z()).value_or(false); };
    const bool off = here && here->known() && hud.state.placed() && !here->near(hud.state.x(), mario_z()) && std::none_of(scene->layout->pieces.begin(), scene->layout->pieces.end(), drawn);
    if (off == off_map) turned = now;
    else if (now - turned > kSure) off_map = off;
    return off_map;
}

bool Page::finished() const {
    int stars = 0;
    for (const lm::Room& r : scene->map.rooms)
        for (const Mark& k : r.marks)
            if (k.kind == lm::Star) {
                if (!hud.state.flag(k.flag)) return false;
                stars++;
            }
    return scene->map.bigStar < 0 ? stars > 0 : hud.state.flag(scene->map.bigStar);
}

bool Page::been(const Room& r) const {
    return std::any_of(std::begin(Scene::kVersions), std::end(Scene::kVersions), [&](const char* end) { return hud.source.rooms->visited(r.map->id + end) && scene->room(r.map->id + end) == &r; });
}

bool Page::open(const Room& r) const {
    return scene->laid[r.index] && (hud.source.all || been(r) || std::any_of(r.map->signs.begin(), r.map->signs.end(), [&](int f) { return hud.state.flag(f); }) || finished());
}

void Page::layout() {
    const State& now = hud.state;
    const bool all = hud.source.all;
    std::fill(std::begin(offered), std::end(offered), false);
    for (const Room& r : scene->rooms) {
        if (!scene->laid[r.index]) continue;
        offered[0] |= &r == here && sought();
        for (const Mark& k : r.map->marks) {
            if (now.flag(k.flag) || k.at[1] <= kNowhere) continue;
            offered[0] |= ((k.kind == lm::Hiding && all) || (k.kind == lm::Standing && !sign(k.colour).empty())) && now.holds(k.when);
            offered[1] |= uncoloured(k);
            offered[2] |= (k.kind == lm::Thing || (k.kind == lm::Find && k.colour != 'S' && now.holds(k.when))) && all;
        }
    }
    using Corner = LevelHud::Corner;
    const Corner corner = hud.source.corner;
    const auto round = [&](int nth) { return box(at.right() - (float)nth * kRound, kMargin + 10, kRound, kRound); };
    settings = game = close = level_button = {};
    int n = 1;
    if (corner == Corner::Close) close = round(n++);
    else if (corner != Corner::None) settings = round(n++), game = round(n++);
    help = round(n);
    if (const Rect in = panel(); large) level_button = {in.right() - (kRound + 12) * unit, in.bottom() - (kRound + 12) * unit, kRound * unit, kRound * unit};
}

// the piece, the storey and the part of the ground Mario is on; a change counts once it lasts, so a step on a stair changes nothing
void Page::stand(float dt) {
    if (!here || !scene->laid[here->index]) return;
    const Piece* now = &scene->first(*here);
    int high = 0, on = -1;
    if (hud.state.placed()) {
        const Storeys& g = scene->of(*here);
        const Piece& p = scene->piece(*here, hud.state.x(), g.height(hud.state.x(), mario_y(), mario_z()), mario_z());
        if (!p.whole()) now = &p;
        high = g.storey(hud.state.x(), mario_y(), mario_z(), storey, Storeys::kSlack);
        on = g.part(hud.state.x(), mario_y(), mario_z());
    }
    stays = now == next_stands && high == next_storey && on == next_part ? stays + dt : 0;
    next_stands = now;
    next_storey = high;
    next_part = on;
    if (stands && ((now == stands && high == storey && on == part) || stays < kStoreyWait)) return;
    if (on != part) stamped_room = nullptr;
    stands = now;
    storey = high;
    part = on;
    for (int* of : {&hud.opened, &hud.picked})
        if (*of == index(now)) *of = -1;
    if (hud.opened < 0 && large) views.erase(now);
    plans();
}

Page::Flags Page::opened() const {
    Flags out;
    for (const Room& r : scene->rooms) out.push_back(open(r));
    return out;
}

// what a sign or the ground of this piece opens: the details of a room are on its whole piece
const Piece* Page::opens(const Piece& p) const {
    const Piece* own = p.detail() ? &scene->first(*scene->placed(p.room)) : &p;
    return found(*own) && !scene->bare(*own) ? own : nullptr;
}

// the pieces with the light edge: the one that was picked, or all of Mario's room
Page::Flags Page::framed() const {
    const auto& all = scene->layout->pieces;
    const Piece* picked = hud.picked < 0 ? nullptr : &all[hud.picked];
    Flags out;
    for (const Piece& p : all) out.push_back(picked ? &p == picked || (p.detail() && picked->whole() && !strcmp(p.room, picked->room)) : (p.drawn || &p == stands) && here && Scene::is(p.room, *here));
    return out;
}

void Page::plans() {
    for (int* of : {&hud.opened, &hud.picked})
        if (*of >= 0 && !opens(scene->layout->pieces[*of])) *of = -1;
    const Piece* of = subject();
    const int storey = subject_storey();
    const bool wanted = hud.large, needed = here && of && (wanted || carded()) && !scene->bare(*of);
    const Flags met = this->met();
    const Flags seen = opened();
    std::string k;
    for (const Flags* all : {&std::as_const(seen), &met})
        for (const bool b : *all) k += b ? '1' : '0';
    for (const int n : scene->standing()) k += "," + std::to_string(n);
    const std::string who = k + "/" + (here ? here->map->id : ""), key = needed ? who + (wanted ? "+" : "-") + std::to_string(index(of)) + "/" + std::to_string(storey) : "", edge = who + "/" + (hud.picked < 0 && stands ? "s" + std::to_string(index(stands)) : std::to_string(hud.picked));
    const auto self = shared_from_this();
    const auto closeup = [&] {
        if (key == room_key) return;
        room_key = key;
        if (!needed) large = false, room = before = nullptr;
        else {
            if (level && (!room || room->of != of || large != wanted) && (!of->drawn || level->rooms[index(of)].image)) show(closer(*scene, *of, storey, wanted, seen, met, level.get(), false), wanted);
            hud.run(self, Shared::Near, [self, s = scene, of, storey, wanted, seen, met, key]() -> std::function<void()> {
                return [self, key, wanted, d = self->closer(*s, *of, storey, wanted, seen, met, self->painted.get())] {
                    if (key == self->room_key) self->show(d, wanted);
                };
            });
        }
    };
    const bool other = k != level_key;  // the room beside takes its surroundings from the new picture of the level
    if (!other) closeup();
    const bool rimmed = !other && edge == rim_key;
    level_key = k;
    rim_key = edge;
    if (other) hud.run(self, Shared::Level, [self, s = scene, framed = framed(), seen, met, k]() -> std::function<void()> {
            self->painted = self->overview(*s, framed, seen, met, self->painted.get());
            return [self, d = self->painted, k] {
                if (k == self->level_key) self->level = d;
            };
        });
    else if (!rimmed) hud.run(self, Shared::Rim, [self, s = scene, framed = framed(), seen, met, edge]() -> std::function<void()> {
            return [self, edge, rim = self->painted ? self->rim(*s, *self->painted, framed, seen, met) : Stamp{}] {
                if (edge == self->rim_key && self->level) self->level->rim = rim;
            };
        });
    if (other) closeup();
}

// the drawing of a room; over the one before it, where that showed the same room
void Page::show(DrawingPtr d, bool wanted) {
    const bool same = room && large == wanted && !strcmp(room->of->room, d->of->room);
    before = same ? room : nullptr;
    fade = before ? 0 : 1;
    if (!same || room->of != d->of) mx = kLost;
    large = wanted;
    room = std::move(d);
}

Page::DrawingPtr Page::overview(const Scene& s, const Flags& framed, const Flags& seen, const Flags& met, const Drawing* was) const {
    auto d = std::make_shared<Drawing>();
    d->board = board;
    const Rect to = panel();
    d->w = std::floor(to.w);
    d->h = std::floor(to.h);
    d->window = {std::round(to.x), std::round(to.y), d->w, d->h};
    d->standing = s.standing();
    Raster out((int)d->w, (int)d->h);
    rooms(out, s, *d, seen, met, was);
    d->dark = std::make_shared<Dark>(out);
    d->ground.push_back({shown_only(out.take()), {0, 0, d->w, d->h}});
    d->rim = rim(s, *d, framed, seen, met);
    return d;
}

// papers, rooms and what is drawn by hand; `d` gets the picture of each room
void Page::rooms(Raster& out, const Scene& s, Drawing& d, const Flags& seen, const Flags& met, const Drawing* was) const {
    const level_layout::Level& l = *s.layout;
    const int colour = area(course);
    const auto paper = [&](const Rect& r, uint32_t fill, float edge) { level_plan::polygon(out, {{r.x, r.y}, {r.right(), r.y}, {r.right(), r.bottom()}, {r.x, r.bottom()}}, fill, colour, edge); };
    const auto used = [&](int sheet) { return std::any_of(l.pieces.begin(), l.pieces.end(), [&](const Piece& p) { return p.sheet == sheet && there(s, p, seen, met); }); };
    for (int i = 0; i < (int)d.board.sheets.size(); i++) {
        if (!used(i)) continue;
        if (i) paper(d.board.sheets[i].paper, level_layout::kPaper, unit);
        for (const level_layout::Shape& o : l.shapes)
            if (o.style == o.Sea && l.pieces[o.piece].sheet == i && s.met(o.when, met)) paper(i ? d.board.sheets[i].paper : Rect{0, 0, d.w, d.h}, o.fill, i ? unit : 0);
    }
    shapes(out, s, d, seen, met, false);
    for (size_t i = 0; i < l.pieces.size(); i++) {
        const Piece& p = l.pieces[i];
        level_plan::Sprite& b = d.rooms.emplace_back();
        if (!p.drawn || !there(s, p, seen, met)) continue;
        const Room& r = *s.placed(p.room);
        if (was && was->rooms[i].image && was->standing[r.index] == r.standing) b = was->rooms[i];
        else b = level_plan::lay(r, p, d.board.places[i], out.w(), out.h(), colour, s.usual, .8f * unit);
        if (b.image) out.image(*b.image, (float)b.x, (float)b.y, (float)b.image->w, (float)b.image->h);
    }
    shapes(out, s, d, seen, met, true);
}

// what of a drawing lies in its window at this size, without the paper of a room
ImagePtr Page::sharp_part(const Scene& s, const Drawing& of, const Fit& at, int storey, const Flags& seen, const Flags& met) const {
    const Rect window = inner(of.window);
    Drawing d = larger(of, at.k);
    d.board = level_layout::moved(d.board, 1, at.x - window.x, at.y - window.y);
    d.w = window.w, d.h = window.h;
    Raster out((int)d.w, (int)d.h);
    const auto add = [&](const Piece& p, const Storeys* storeys, float strength) {
        const level_plan::Sprite b = level_plan::lay(*s.placed(p.room), p, d.board.places[&p - s.layout->pieces.data()], out.w(), out.h(), area(course), s.usual, .8f * unit, storeys, storey);
        if (b.image) out.image(*b.image, (float)b.x, (float)b.y, (float)b.image->w, (float)b.image->h, strength);
    };
    for (const Piece* p : beside(s, *d.of))
        if (p->drawn && there(s, *p, seen, met)) add(*p, nullptr, kNeighbour);
    shapes(out, s, d, seen, met, false);
    if (d.of->drawn) add(*d.of, storey == kAnyStorey ? nullptr : &s.of(*s.placed(d.of->room)), 1);
    shapes(out, s, d, seen, met, true);
    return shown_only(out.take());
}

// what is drawn by hand: under the ground of the rooms, or over it
void Page::shapes(Raster& out, const Scene& s, const Drawing& d, const Flags& seen, const Flags& met, bool over) const {
    const level_layout::Level& l = *s.layout;
    const int colour = area(course);
    const auto here = [&](const Piece& p) { return !d.of || &p == d.of; };
    const auto placed = [&](const Piece& p, Points all) {
        for (auto& a : all) a = d.on(l, p, a[0], a[1]);
        return all;
    };
    const auto shown = [&](const level_layout::Shape& o) { return here(l.pieces[o.piece]) && there(s, l.pieces[o.piece], seen, met) && s.met(o.when, met); };
    for (const level_layout::Shape& o : l.shapes) {
        if (o.style >= o.Bar || (o.style == o.Under) == over || !shown(o)) continue;
        const Points all = placed(l.pieces[o.piece], d.board.of(o.points));
        if (o.style == o.Dashed) level_plan::dashes(out, all, unit, d.apart);
        else level_plan::polygon(out, all, o.fill, colour, o.edge ? .8f * unit : 0);
    }
    for (const level_layout::Way& o : l.ways) {
        const Piece &p = l.pieces[o.piece], &q = l.pieces[o.to], *own = d.of ? d.seat(p) : nullptr;  // a piece of a room shows the ways of its others too
        const Piece& on = own ? *own : p;
        if (level_plan::above(o.line) == over && (here(on) || here(q)) && there(s, p, seen, met) && there(s, q, seen, met) && s.met(o.when, met))
            level_plan::line(out, placed(on, d.board.of(o.points)), o.line, o.wide * d.board.places[&on - l.pieces.data()].scale, colour, .8f * unit, d.apart);
    }
    for (const level_layout::Shape& o : l.shapes)
        if (over && o.style == o.Bar && shown(o)) level_plan::bar(out, placed(l.pieces[o.piece], d.board.of(o.points)), .8f * unit);
    if (over && d.of)
        for (const Points& all : bars_behind(s, d, seen, met)) level_plan::bar(out, all, .8f * unit);
}

// a door with a letter: its rooms lie apart on the page
bool lettered(const level_layout::Level& l, const Join& j) {
    return std::any_of(l.signs.begin(), l.signs.end(), [&](const level_layout::Sign& o) { return !o.number() && (!strcmp(o.exit, j.from) || !strcmp(o.exit, j.to)); });
}

// closer: what bars a door of this room on its other side, drawn at this one
std::vector<Points> Page::bars_behind(const Scene& s, const Drawing& d, const Flags& seen, const Flags& met) const {
    constexpr float kAtDoor = 14;
    const level_layout::Level& l = *s.layout;
    std::vector<Points> out;
    const auto at_door = [&](const Piece& of, const Mark& door) -> const level_layout::Shape* {
        for (const level_layout::Shape& o : l.shapes) {
            const Piece& p = l.pieces[o.piece];
            if (o.style != o.Bar || p.front || p.detail() || strcmp(p.room, of.room) || !there(s, p, seen, met) || !s.met(o.when, met)) continue;
            float x = 0, z = 0;
            const Points& all = d.board.of(o.points);
            for (const auto& a : all) x += a[0] / (float)all.size(), z += a[1] / (float)all.size();
            if (std::hypot(x - door.at[0], z - door.at[2]) < kAtDoor) return &o;
        }
        return nullptr;
    };
    for (const Way& w : s.ways)
        for (int k = 0; k < 2 && !lettered(l, *w.join); k++) {
            if (strcmp(d.of->room, s.piece(*w.room[k], *w.at[k]).room) || w.room[0] == w.room[1]) continue;
            const Piece &own = s.piece(*w.room[k], *w.at[k]), &other = s.piece(*w.room[1 - k], *w.at[1 - k]), *seat = d.seat(own);
            const level_layout::Shape* bar = seat && !own.front && !other.front && !at_door(own, *w.at[k]) ? at_door(other, *w.at[1 - k]) : nullptr;
            const auto open_too = [&](const Way& o) {  // another way through the same door
                for (int i = 0; i < 2; i++)
                    if (&o != &w && o.at[i] == w.at[k] && !at_door(s.piece(*o.room[1 - i], *o.at[1 - i]), *o.at[1 - i])) return true;
                return false;
            };
            if (!bar || std::any_of(s.ways.begin(), s.ways.end(), open_too)) continue;
            Points all = d.board.of(bar->points);
            for (auto& a : all) a = d.on(l, *seat, a[0] - w.at[1 - k]->at[0] + w.at[k]->at[0], a[1] - w.at[1 - k]->at[2] + w.at[k]->at[2]);
            out.push_back(all);
        }
    return out;
}

// the ground of a room that is drawn by hand: all of it, or what fills gaps under the game's own
level_plan::Sprite Page::by_hand(const Scene& s, const Drawing& d, const Piece& p, const Flags& met, bool under) const {
    std::optional<Raster> out;
    for (const level_layout::Shape& o : s.layout->shapes) {
        if (&s.layout->pieces[o.piece] != &p || !Scene::solid(o) || !s.met(o.when, met) || (under && (o.style != o.Under || (o.fill != level_layout::kGround && o.fill != level_layout::kPathway)))) continue;
        Points all = d.board.of(o.points);
        for (auto& a : all) a = d.on(*s.layout, p, a[0], a[1]);
        if (!out) out.emplace((int)d.w, (int)d.h);
        level_plan::polygon(*out, all, o.fill, area(course), 0);
    }
    if (!out) return {};
    const Rect in = solid(*out, 1);
    if (in.w <= 0) return {};
    return {out->cut((int)in.x, (int)in.y, (int)in.w, (int)in.h), (int)in.x, (int)in.y};
}

Stamp Page::rim(const Scene& s, const Drawing& d, const Flags& framed, const Flags& seen, const Flags& met) const {
    const float wide = 3.2f * unit, line = unit;  // light, and a thin dark line around it
    const int pad = (int)std::ceil(wide + line) + 1;
    const auto& all = s.layout->pieces;
    std::vector<level_plan::Sprite> own, others;
    for (size_t i = 0; i < all.size(); i++) {
        const level_plan::Sprite& b = d.rooms[i];
        if (b.image) (framed[i] ? own : others).push_back(b);
        if (!framed[i] || !there(s, all[i], seen, met)) continue;
        if (const level_plan::Sprite hand = by_hand(s, d, all[i], met, (bool)b.image); hand.image) own.push_back(hand);
    }
    int left = (int)d.w, top = (int)d.h, right = 0, bottom = 0;
    for (const level_plan::Sprite& b : own) {
        left = std::min(left, std::max(0, b.x - pad)), top = std::min(top, std::max(0, b.y - pad));
        right = std::max(right, std::min((int)d.w, b.x + b.image->w + pad)), bottom = std::max(bottom, std::min((int)d.h, b.y + b.image->h + pad));
    }
    if (left >= right || top >= bottom) return {};
    Drawing part;
    part.board = level_layout::moved(d.board, 1, (float)-left, (float)-top);
    part.apart = d.apart;
    Raster over(right - left, bottom - top), out(right - left, bottom - top);
    shapes(over, s, part, seen, met, true);
    others.push_back({over.take(), left, top});
    for (const auto& [far, colour] : {std::pair{wide + line, kBrown}, {wide, kRim}}) {
        level_plan::Rim rim(left, top, out.w(), out.h());
        for (const level_plan::Sprite& b : own) rim.around(b, far);
        for (const auto* some : {&own, &others})
            for (const level_plan::Sprite& b : *some) rim.under(b);
        out.image(*rim.take(colour), 0, 0, (float)out.w(), (float)out.h());
    }
    return {shown_only(out.take()), {(float)left, (float)top, (float)(right - left), (float)(bottom - top)}};
}

// the rooms one walks into from here: a way of the page leads there, or both ends lie side by side and carry no letter
std::set<const Piece*> Page::beside(const Scene& s, const Piece& of) const {
    const level_layout::Level& l = *s.layout;
    std::set<const Piece*> out;
    const auto add = [&](const Piece& a, const Piece& b) {
        for (const auto& [p, q] : {std::pair{&a, &b}, {&b, &a}})
            if (!strcmp(p->room, of.room) && strcmp(q->room, of.room) && p->sheet == of.sheet && q->sheet == of.sheet) out.insert(q);
    };
    for (const level_layout::Way& w : l.ways) add(l.pieces[w.piece], l.pieces[w.to]);
    for (const Way& w : s.ways) {
        if (lettered(l, *w.join)) continue;
        const Piece *p[2];
        std::array<float, 2> at[2];
        for (int k = 0; k < 2; k++) {
            const auto& m = w.at[k]->at;
            p[k] = &s.piece(*w.room[k], *w.at[k]);
            const level_layout::Place& o = board.places[p[k] - l.pieces.data()];
            at[k] = {o.x + m[0] * o.scale, o.z + (p[k]->front ? -m[1] : m[2]) * o.scale};
        }
        if (std::hypot(at[0][0] - at[1][0], at[0][1] - at[1][1]) < kBeside * unit) add(*p[0], *p[1]);
    }
    return out;
}

Page::DrawingPtr Page::closer(const Scene& s, const Piece& of, int storey, bool large, const Flags& seen, const Flags& met, const Drawing* page, bool sharp) const {
    const level_layout::Level& l = *s.layout;
    const Rect to = panel(), &card = board.card;
    const int index = (int)(&of - l.pieces.data()), colour = area(course);
    const level_layout::Place& o = board.places[index];
    auto d = std::make_shared<Drawing>();
    d->of = &of;
    const Rect in = large ? to : Rect{to.x + card.x + 4 * unit, to.y + card.y + 4 * unit, card.w - 8 * unit, card.h - 8 * unit};
    d->window = {std::round(in.x), std::round(in.y), std::round(in.w), std::round(in.h)};
    float left = level_plan::kMost, top = left, right = level_plan::kLeast, bottom = right;
    const auto reach = [&](float x, float z) { left = std::min(left, x), right = std::max(right, x), top = std::min(top, z), bottom = std::max(bottom, z); };
    const Room& r = *s.placed(of.room);
    if (of.whole() && storey != kAnyStorey) d->storeys = s.storeys[r.index];
    if (of.drawn)
        if (const Rect e = level_plan::extent(r, of); e.w > 0) reach(e.x, e.y), reach(e.right(), e.bottom());
    for (const bool water : {false, true}) {  // water makes a room no larger, but one can be nothing else
        if (water && left <= right) break;
        for (const level_layout::Shape& shape : l.shapes)
            if (shape.piece == index && Scene::solid(shape) && (shape.fill == level_layout::kWater) == water)
                for (const auto& p : board.of(shape.points)) reach(p[0], p[1]);
    }
    for (const Mark& m : r.map->marks)
        if ((uncoloured(m) || ((m.kind == lm::Star || m.kind == lm::Save) && (of.whole() || of.holds(m.at[0], m.at[1], m.at[2])))) && m.at[1] > kNowhere && d->seat(s.piece(r, m))) reach(m.at[0], of.front ? -m.at[1] : m.at[2]);
    for (const level_layout::Sign& sign : l.signs)
        if (d->seat(l.pieces[sign.piece])) reach(board.of(sign.at)[0], board.of(sign.at)[1]);
    if (left > right) left = r.lo[0], right = r.hi[0], top = r.lo[2], bottom = r.hi[2];
    const float side = 34 * unit, above = 46 * unit, wide = std::max(1.0f, (right - left) * o.scale), high = std::max(1.0f, (bottom - top) * o.scale);
    const float fit = std::min({(d->window.w - 2 * side) / wide, (d->window.h - side - above) / high, std::max(1.0f, kLargestScale * unit / o.scale)});
    const float k = std::max(fit, std::min(kLarger, std::sqrt(std::max(kPixels, 2 * to.w * to.h) / (wide * high))));
    d->w = std::floor(std::max(d->window.w, wide * k + 2 * side));
    d->h = std::floor(std::max(d->window.h, high * k + side + above));
    d->mark = mark_size(k);
    d->k = k;
    d->left = (d->w - wide * k) / 2 - (o.x + left * o.scale) * k;
    d->top = above + (d->h - side - above - high * k) / 2 - (o.z + top * o.scale) * k;
    d->board = level_layout::moved(board, k, d->left, d->top);

    uint32_t paper = level_plan::colour(level_layout::kPaper, colour);
    for (const level_layout::Shape& o : l.shapes)
        if (o.style == o.Sea && l.pieces[o.piece].sheet == of.sheet && s.met(o.when, met)) paper = level_plan::colour(o.fill, colour);
    const auto plain = [&](int w, int h) {
        Raster b(w, h);
        b.fill({0, 0, w, h, std::vector<uint8_t>((size_t)w * h, 255)}, paper);
        return b;
    };
    d->ground.push_back({plain(4, 4).take(), {-d->w, -d->h, 3 * d->w, 3 * d->h}});  // larger than the window: a stretched picture has soft edges
    const auto enlarged = [&](const Piece& p, float strength) {
        if (const level_plan::Sprite& b = page->rooms[&p - l.pieces.data()]; b.image)
            d->ground.push_back({b.image, {d->left + (float)b.x * k, d->top + (float)b.y * k, (float)b.image->w * k, (float)b.image->h * k}, faded(strength)});
    };
    if (page)
        for (const Piece* p : beside(s, of)) enlarged(*p, kNeighbour);
    if (!sharp && of.drawn) enlarged(of, 1);
    else {
        Raster out((int)d->w, (int)d->h);
        shapes(out, s, *d, seen, met, false);
        if (of.drawn)
            if (const level_plan::Sprite b = level_plan::lay(r, of, d->board.places[index], out.w(), out.h(), colour, s.usual, .8f * unit, storey == kAnyStorey ? nullptr : &s.of(r), storey); b.image)
                out.image(*b.image, (float)b.x, (float)b.y, (float)b.image->w, (float)b.image->h);
        shapes(out, s, *d, seen, met, true);
        if (const Rect in = solid(out, 1); in.w > 0) d->ground.push_back({shown_only(out.cut((int)in.x, (int)in.y, (int)in.w, (int)in.h)), in});
    }
    if (large || d->larger_than_window()) d->edges = level_plan::edges(paper, d->window.w, d->window.h, kFadeEdge * unit);
    return d;
}

Page::Left Page::left(const Mark& m) const {
    if (m.at[1] <= kNowhere || hud.state.flag(m.flag)) return Left::None;
    const level_layout::Change* c = change(m.flag);
    if (hud.state.holds(m.when)) return !c || holds(c->when) ? Left::Now : Left::Later;
    bool first = true;
    for (const Room& r : scene->rooms)
        for (const Mark& o : r.map->marks) {
            if (&o == &m) first = false;
            if (o.flag == m.flag && (o.kind == m.kind || (uncoloured(o) && uncoloured(m))) && &o != &m && (first || hud.state.holds(o.when))) return Left::None;
        }
    return Left::Later;
}

size_t Page::now() const {
    const State& s = hud.state;
    size_t k = 16 * (size_t)hud.source.corner + hud.pressed + 2;
    const auto add = [&](size_t v) { k = 31 * k + v; };
    for (const bool b : hud.shown) add(b);
    for (const Room& r : scene->rooms) {
        for (const Mark& o : r.map->marks) add(s.flag(o.flag) + 2 * s.holds(o.when));
        add(open(r));
        for (const lm::Healing& o : r.map->healing) add(s.holds(o.when));
        add(&r == here && sought());
        add(heals(r));
    }
    for (const bool b : met()) add(b);
    for (const lm::Toad& t : scene->map.toads) add(s.holds(t.when));
    for (const int f : scene->map.cards) add(s.flag(f));
    add(s.flag(scene->map.bigStar));
    return k;
}

std::string Page::sign(char kind) const {
    const std::string name = level_art::icon(kind);
    return !name.empty() && scene->art.icons.count(name) ? name : "";
}

char Page::kind(const Room& r, const std::string& person) const {
    const auto& all = r.map->people;
    for (auto p = all.rbegin(); p != all.rend(); ++p)
        if (p->name == person && hud.state.holds(p->when)) return p->kind;
    return 0;
}

bool Page::sought() const {  // somebody of Mario's room is on the page
    for (int i = 0; i < hud.state.people(); i++)
        if (hud.state.person_at(i, 1) > kLost && !sign(kind(*here, hud.state.person(i))).empty()) return true;
    return false;
}

bool Page::healer(const std::string& person) const {
    return person.starts_with("IC_HEART") ||
           std::any_of(here->map->healing.begin(), here->map->healing.end(), [&](const lm::Healing& h) { return h.person == person && hud.state.holds(h.when); });
}

bool Page::heals(const Room& r) const {
    if (&r == here) return healing;
    return std::any_of(r.map->healing.begin(), r.map->healing.end(), [&](const lm::Healing& h) { return hud.state.holds(h.when); });
}

ImagePtr Page::looking(const ImagePtr& b, Look look) const {
    if (look == Look::Plain || !b) return b;
    static constexpr float kLit[12] = {1.6f, 0, 0, 0, 0, 1.6f, 0, 0, 0, 0, 1.6f, 0};
    static constexpr float kDark[12] = {0, 0, 0, 70, 0, 0, 0, 60, 0, 0, 0, 60}, kGrey[12] = {.213f, .715f, .072f, 0, .213f, .715f, .072f, 0, .213f, .715f, .072f, 0};
    static constexpr float kPale[12] = {.75f, 0, 0, 0, 0, .74f, 0, 0, 0, 0, .76f, 0};
    ImagePtr& made = (look == Look::Dark ? dark : look == Look::Pale ? pale : look == Look::Lit ? lit : grey)[b->id];
    if (!made) made = shaded(b, look == Look::Dark ? kDark : look == Look::Lit ? kLit : look == Look::Pale ? kPale : kGrey);
    return made;
}

// marks of one kind that would hide each other become one with their number
void Page::put(std::vector<Marker>& all, const ImagePtr& icon, float x, float y, float tall, Foot foot, int storey, char says, const Piece* of, float near) const {
    if (!icon) return;
    const float foot_x = foot == Foot::Pin ? .1f * tall * icon->w / icon->h : 0, foot_y = foot == Foot::Pin ? .45f * tall : 0;
    x -= foot_x;
    y -= foot_y;
    const auto k = std::find_if(all.begin(), all.end(), [&](const Marker& o) { return o.icon == icon && (o.storey == storey || o.storey == kAnyStorey || storey == kAnyStorey) && std::hypot(o.first_x - x, o.first_y - y) < near * tall; });
    if (k == all.end()) {
        Marker m;
        m.icon = icon;
        m.x = m.first_x = x;
        m.y = m.first_y = y;
        m.tall = tall;
        m.storey = storey;
        m.foot_x = foot_x;
        m.foot_y = foot_y;
        m.says = scene->says(says);
        m.of = of;
        all.push_back(m);
        return;
    }
    k->n++;
    k->x += (x - k->x) / k->n;
    k->y += (y - k->y) / k->n;
}

void Page::show(std::vector<Stamp>& to, const Marker& m, std::vector<Stamp>* numbers_to) const {
    const auto put = [&](const ImagePtr& b, float x, float y, float tall, float strength) {
        if (b) to.push_back({b, {x - tall * b->w / b->h / 2, y - tall / 2, tall * b->w / b->h, tall}, faded(strength)});
    };
    const size_t first = to.size();
    if (m.rimmed) put(looking(m.icon, Look::Dark), m.x, m.y, kEdged * m.tall, 1);
    put(looking(m.icon, m.lit ? Look::Lit : Look::Plain), m.x, m.y, m.tall, m.strength);
    if (m.n > 1) {
        ImagePtr& number = numbers[m.n];
        if (!number) number = label(std::to_string(m.n), 34 * unit, 0xFFFFFF, 0).image;
        put(number, m.x + m.number_x * m.tall, m.y + m.number_y * m.tall, .66f * m.tall, m.strength);
    }
    belong(to, first, m.x + m.foot_x, m.y + m.foot_y);
    tell(to, first, m.says, m.of);
    if (m.n > 1 && numbers_to) {
        numbers_to->push_back(to.back());
        to.pop_back();
    }
}

void Page::show_count(std::vector<Stamp>& to, float x, float y, float mark, int n, float letters, const Piece* of) const {
    Marker k;
    k.icon = icon(kSpot);
    k.x = x;
    k.y = y;
    k.tall = 38 * mark * unit;
    k.rimmed = true;
    k.says = told(Guide::Count);
    k.of = of;
    const size_t first = to.size();
    show(to, k);
    const ImagePtr b = word({std::to_string(n)}, 28 * mark * letters * unit);
    if (!b) return;
    const Rect ink = solid(*b, 128);
    to.push_back({b, {x - ink.cx() / letters, y - ink.cy() / letters, (float)b->w / letters, (float)b->h / letters}});
    belong(to, first, x, y);
    tell(to, to.size() - 1, k.says, of);
}

void Page::mark(Drawing& d) const {
    d.under.clear();
    d.over.clear();
    const auto shut = bars(d);
    std::vector<Letter> letters = mark_signs(d);
    auto clear = traces(d);
    clear.insert(clear.end(), shut.begin(), shut.end());
    std::vector<Round> covers = mark_spots(d, clear);
    step_aside(d, letters, covers, shut);
    for (Letter& o : letters) belong(o.stamps, 0, o.stamps[0].at.cx(), o.stamps[0].at.cy());
    for (const Letter& o : letters)
        for (const Stamp& s : o.stamps) covers.push_back(round(s.at));
    mark_things(d, covers, shut, clear);
    for (const bool arrows : {true, false})
        for (const Letter& o : letters)
            for (size_t i = 0; i < o.stamps.size(); i++)
                if (arrows == (i || o.exit)) d.over.push_back(o.stamps[i]);
    mark_names(d);
}

// a line as points that lie close together
std::vector<Round> chain(const std::array<float, 2>& from, const std::array<float, 2>& to, float r) {
    std::vector<Round> out;
    const int n = 1 + (int)(std::hypot(to[0] - from[0], to[1] - from[1]) / r);
    for (int i = 0; i <= n; i++) out.push_back({from[0] + (to[0] - from[0]) * (float)i / (float)n, from[1] + (to[1] - from[1]) * (float)i / (float)n, r});
    return out;
}

std::vector<std::vector<Round>> Page::bars(const Drawing& d) const {
    std::vector<std::vector<Round>> out;
    const auto add = [&](const Points& all) {
        float longest = -1;
        std::array<float, 2> from{}, to{};
        for (const auto& a : all)
            for (const auto& b : all)
                if (const float far = std::hypot(a[0] - b[0], a[1] - b[1]); far > longest) longest = far, from = a, to = b;
        out.push_back(chain(from, to, 5 * unit));
    };
    for (const level_layout::Shape& o : scene->layout->shapes) {
        const Piece* p = o.style == o.Bar ? d.seat(scene->layout->pieces[o.piece]) : nullptr;
        if (!p || (d.of && scene->layout->pieces[o.piece].detail()) || !found(scene->layout->pieces[o.piece]) || !holds(o.when)) continue;
        Points all = d.board.of(o.points);
        for (auto& a : all) a = d.on(*scene->layout, *p, a[0], a[1]);
        add(all);
    }
    if (d.of)
        for (const Points& all : bars_behind(*scene, d, opened(), met())) add(all);
    return out;
}

// the sides of what is only dashed and the heads of the arrows
std::vector<std::vector<Round>> Page::traces(const Drawing& d) const {
    const level_layout::Level& l = *scene->layout;
    std::vector<std::vector<Round>> out;
    for (const level_layout::Shape& o : l.shapes) {
        const Piece& p = l.pieces[o.piece];
        if (o.style != o.Dashed || (d.of && &p != d.of) || !found(p) || !holds(o.when)) continue;
        Points all = d.board.of(o.points);
        for (auto& a : all) a = d.on(l, p, a[0], a[1]);
        for (size_t i = 0; i < all.size(); i++) out.push_back(chain(all[i], all[(i + 1) % all.size()], 3 * unit));
    }
    for (const level_layout::Way& o : l.ways) {
        const Piece &p = l.pieces[o.piece], &q = l.pieces[o.to], *own = d.seat(p);
        if (o.line != level_layout::Fall || (!own && &q != d.of) || !found(p) || !found(q) || !holds(o.when)) continue;
        const Points& all = d.board.of(o.points);
        const auto on = [&](const auto& a) { return d.on(l, own ? *own : p, a[0], a[1]); };
        const auto a = on(all[all.size() - 2]), b = on(all.back());
        const float head = level_plan::kHead * unit / std::max(1.0f, std::hypot(b[0] - a[0], b[1] - a[1]));
        out.push_back(chain({b[0] + (a[0] - b[0]) * head, b[1] + (a[1] - b[1]) * head}, b, 8 * unit));
    }
    return out;
}

// letters, numbers, question marks and the arrows out of the level
std::vector<Letter> Page::mark_signs(Drawing& d) const {
    const level_layout::Level& l = *scene->layout;
    const float tall = kDisc * d.mark * unit;
    std::vector<Rect> discs;
    std::vector<Letter> out;
    const auto put = [&](const std::string& text, float x, float y, const Piece& of) -> Letter* {
        x = within(x, tall / 2, d.w - tall / 2);
        y = within(y, tall / 2, d.h - tall / 2);
        const Rect to{x - tall / 2, y - tall / 2, tall, tall};
        const bool lost = text == "?";
        if (lost && std::any_of(discs.begin(), discs.end(), [&](const Rect& o) { return std::hypot(o.cx() - x, o.cy() - y) < .8f * tall; })) return nullptr;
        discs.push_back(to);
        const ImagePtr b = disc(text, lost);
        Letter& letter = out.emplace_back(Letter{{{b, {x - tall * b->w / b->h / 2, to.y, tall * b->w / b->h, tall}}}});
        tell(letter.stamps, 0, told(lost ? Guide::Unknown : text[0] <= '9' ? Guide::Number : Guide::Letters), &of);
        return &letter;
    };
    std::set<std::string> marked;
    for (const level_layout::Sign& s : l.signs) {
        const Piece* seat = d.seat(l.pieces[s.piece]);
        if (!seat || !shows(s) || (d.of && ((s.number() && !*s.exit) || marked.count(s.text + std::string(s.exit))))) continue;
        const Piece& p = *seat;
        bool there = s.number() && (!*s.exit || found(scene->first(*scene->placed(l.order[atoi(s.text) - 1]))));
        there |= !s.number() && leads_on(s);
        const auto at = on(d, p, s.at);
        Letter* letter = put(there ? s.text : "?", at[0], at[1], p);
        if (there && letter && !s.number()) letter->stamps[0].letter = s.text;
        if (*s.exit) marked.insert({s.exit, s.text + std::string(s.exit)});
        if (!there || !letter || s.turn == level_layout::kNoArrow) continue;
        const float angle = s.turn, a = angle * 3.14159265f / 180, size = .55f * tall;
        letter->stamps.push_back({arrow(), {at[0] + .74f * tall * std::sin(a) - size / 2, at[1] + .74f * tall * std::cos(a) - size / 2, size, size}, kWhite, 180 - angle});
    }
    for (const Way& w : scene->ways)
        for (int k = 0; k < 2; k++) {
            const Room &r = *w.room[k], &to = *w.room[1 - k];
            const Piece &own = scene->piece(r, *w.at[k]), *seat = d.seat(own);
            if (!seat || !found(own) || !can_leave(k ? w.join->back : w.join->out) || marked.count(k ? w.join->to : w.join->from)) continue;
            const auto at = on(d, *seat, w.at[k]->at);
            if (!open(to)) put("?", at[0], at[1], *seat);
            else if (const std::string number = numbered(to); d.of && !number.empty() && &to != &r) put(number, at[0], at[1], *seat);
        }
    d.badge = {};
    if (const std::string own = d.of ? numbered(*scene->placed(d.of->room)) : ""; !own.empty()) {
        const ImagePtr b = disc(own, false);
        const float wide = tall * b->w / b->h;
        d.badge = {b, {36 * unit - wide / 2, 36 * unit - tall / 2, wide, tall}};
        d.badge.says = told(Guide::Number);
    }
    for (const Room& r : scene->rooms)
        for (const Mark& m : r.map->marks) {
            if (m.kind != lm::Exit || m.at[1] <= kNowhere || !scene->laid[r.index] || scene->room(m.to) || !hud.state.holds(m.when)) continue;
            const Piece &own = scene->piece(r, m), *seat = d.seat(own);
            if (!seat || !found(own)) continue;
            const Piece& p = *seat;
            const float turn = std::floor(m.angle / 45 + .5f) * 45, a = turn * 3.14159265f / 180, size = kExitTall * d.mark * unit;
            auto [x, y] = on(d, p, m.at);
            const ImagePtr b = icon(kExit);
            for (int step = 0; step < 8 && std::any_of(discs.begin(), discs.end(), [&](const Rect& o) { return std::hypot(o.cx() - x, o.cy() - y) < (tall + size) / 2; }); step++) x += .25f * tall * std::sin(a), y += .25f * tall * std::cos(a);
            const float wide = size * b->w / b->h;
            out.push_back({{{b, {x - wide / 2, y - size / 2, wide, size}, kWhite, 135 - turn}}, true});
            tell(out.back().stamps, 0, scene->says(kWayOut), &p);
        }
    return out;
}

// how far a letter lies, with its arrow, from being whole on its own paper and off the others
std::array<float, 2> Page::onto_paper(const Drawing& d, const Letter& own) const {
    if (d.of || !own.stamps[0].of) return {0, 0};
    Rect all = own.stamps[0].at;
    for (const Stamp& s : own.stamps) all = join(all, s.at);
    const int sheet = own.stamps[0].of->sheet;
    const Rect was = all, in = (sheet ? d.board.sheets[sheet].paper : Rect{0, 0, d.w, d.h}).inset(2 * unit, 2 * unit);
    if (all.w > in.w || all.h > in.h) return {0, 0};
    for (size_t i = 1; i < d.board.sheets.size() && !sheet; i++) {
        const Rect& o = d.board.sheets[i].paper;
        if (!holds(scene->layout->papers[i]) || shared(all, o) <= 0) continue;
        const std::array<std::array<float, 2>, 4> ways{{{o.x - all.right(), 0}, {o.right() - all.x, 0}, {0, o.y - all.bottom()}, {0, o.bottom() - all.y}}};
        const auto least = *std::min_element(ways.begin(), ways.end(), [](const auto& a, const auto& b) { return std::hypot(a[0], a[1]) < std::hypot(b[0], b[1]); });
        if (std::hypot(least[0], least[1]) < .6f * own.stamps[0].at.h) all.x += least[0], all.y += least[1];
    }
    all.x = within(all.x, in.x, in.right() - all.w), all.y = within(all.y, in.y, in.bottom() - all.h);
    return {all.x - was.x, all.y - was.y};
}

// where the letters are larger than designed, one that would hide a bar, a spot or another letter moves over with its arrow, at most by its own size
void Page::step_aside(const Drawing& d, std::vector<Letter>& letters, const std::vector<Round>& spots, const std::vector<std::vector<Round>>& bars) const {
    for (Letter& own : letters) {
        const auto [dx, dy] = onto_paper(d, own);
        for (Stamp& s : own.stamps) s.at.x += dx, s.at.y += dy;
        const Rect was = own.stamps[0].at;
        // how much of it lies beside its own paper or on another
        const auto astray = [&](float x, float y) {
            if (d.of || !own.stamps[0].of) return 0.0f;
            const int sheet = own.stamps[0].of->sheet;
            const Rect paper = (sheet ? d.board.sheets[sheet].paper : Rect{0, 0, d.w, d.h}).inset(unit, unit);
            float sum = 0;
            for (const Stamp& s : own.stamps) {
                const Rect at{s.at.x + x, s.at.y + y, s.at.w, s.at.h};
                sum += at.w * at.h - shared(at, paper);
                for (size_t i = 1; i < d.board.sheets.size() && !sheet; i++)
                    if (holds(scene->layout->papers[i])) sum += shared(at, d.board.sheets[i].paper);
            }
            return sum;
        };
        const auto hides = [&](float x, float y) {
            std::vector<Round> here;
            for (const Stamp& s : own.stamps) here.push_back(round({s.at.x + x, s.at.y + y, s.at.w, s.at.h}));
            float sum = 0;
            std::vector<Round> wide = here;  // a bar is as thick as it is drawn
            for (Round& o : wide) o.r += 7 * unit;
            for (const auto& bar : bars) sum += crossed(bar, wide);
            const auto add = [&](const Round& o, float most) {
                if (std::hypot(o.x - here[0].x, o.y - here[0].y) > o.r + 3 * here[0].r) return;
                if (const float part = hidden(o, here); part > most) sum += part;
            };
            for (const Round& o : spots) add(o, .15f);
            if (own.exit) sum += hidden(here[0], spots);
            for (const Letter& o : letters)
                if (&o != &own)
                    for (const Stamp& s : o.stamps) add(round(s.at), .28f);
            return sum;
        };
        const float lost = astray(0, 0) + unit * unit;
        float least = hides(0, 0), x = 0, y = 0;
        for (int step = 1; step <= 10 && least > 0; step++)
            for (int way = 0; way < 16; way++) {
                const float a = (float)way * 3.14159265f / 8, far = .1f * (float)step * was.h, to = far * std::sin(a), down = -far * std::cos(a);
                if (was.x + to < 0 || was.y + down < 0 || was.right() + to > d.w || was.bottom() + down > d.h) continue;
                if (astray(to, down) > lost) continue;
                if (const float worth = hides(to, down); worth < least - .1f || (!worth && least > 0)) least = worth, x = to, y = down;
            }
        for (Stamp& s : own.stamps) s.at.x += x, s.at.y += y;
    }
}

int Page::floor_of(const Drawing& d, const Room& r, float x, float y, float z) const { return d.storeys ? d.storeys->floor(part, d.storeys->part(x, y, z)) : scene->of(r).storey(x, y, z, 0, 0); }

// on a card or in the large view: a chevron over what is on a floor above Mario's, under what is on one below
// the mark, and over it the sign that it is on another floor
void Page::show_floor(Drawing& d, std::vector<Stamp>& to, const Marker& k) const {
    const size_t first = to.size(), number = d.over.size();
    show(to, k, &to == &d.over ? nullptr : &d.over);
    const size_t end = to.size();
    if (k.storey == kAnyStorey || !k.storey || !d.storeys) return;
    const float wide = std::min(std::max(.76f * k.tall, 12 * unit), 18 * d.mark * unit), up = (float)k.storey;
    d.over.push_back({chevron(), {k.x - wide / 2, k.y - up * (k.rimmed ? .78f : .62f) * k.tall - wide / 2, wide, wide}, kWhite, up > 0 ? 0.0f : 180.0f});
    belong(d.over, d.over.size() - 1, k.x + k.foot_x, k.y + k.foot_y);
    tell(d.over, d.over.size() - 1, told(Guide::Height), k.of);
    if (first == end) return;
    const Rect both = d.over.back().all = join(d.over.back().all, to[first].all);
    for (size_t i = first; i < end; i++) to[i].all = both;
    if (&to != &d.over)
        for (size_t i = number; i < d.over.size(); i++) d.over[i].all = both;
}

// white spots stand at their places; only those that cover each other are one number, in their middle or so far beside it that no arrow, bar or dashed side is under it
std::vector<Round> Page::mark_spots(Drawing& d, const std::vector<std::vector<Round>>& clear) const {
    const level_layout::Level& l = *scene->layout;
    struct Spot {
        int flag;
        const Piece* on;
        Marker k;
    };
    struct Heap {
        float left, right, top, bottom;
        std::vector<Marker> spots;
        float x() const { return (left + right) / 2; }
        float y() const { return (top + bottom) / 2; }
    };
    std::vector<Heap> heaps;
    std::set<std::pair<int, const Piece*>> met;
    const auto add = [&](const Room& r, const Mark& m, Left is, const Piece& p) {
        if (!met.insert({m.flag, &p}).second) return;
        const level_layout::Change* c = change(m.flag);
        const float k = d.board.places[&p - l.pieces.data()].scale;
        auto [x, y] = on(d, p, m.at);
        if (c) x += c->x * k, y += c->z * k;
        Marker b;
        b.icon = looking(icon(kSpot), is == Left::Now ? Look::Plain : Look::Pale);
        b.x = x;
        b.y = y;
        b.tall = board.sheets[p.sheet].dot * d.mark / kEdged;
        b.storey = floor_of(d, r, m.at[0], m.at[1], m.at[2]);
        b.rimmed = true;
        b.says = is == Left::Now ? scene->says(kColorless) : told(Guide::Later);
        b.of = &p;
        heaps.push_back({x, x, y, y, {b}});
    };
    std::vector<std::pair<const level_layout::Count*, int>> sums;  // the spots of floors that are drawn elsewhere
    for (const level_layout::Count& n : l.counts)
        if (d.seat(l.pieces[n.piece]) && found(l.pieces[n.piece]) && holds(n.when)) sums.push_back({&n, 0});
    std::set<int> counted;
    for (const Room& r : scene->rooms)
        for (const Mark& m : r.map->marks) {
            const Left is = scene->laid[r.index] && uncoloured(m) && hud.shown[1] ? left(m) : Left::None;
            if (is == Left::None) continue;
            const Piece &own = scene->piece(r, m), *seat = d.seat(own);
            if (!found(own)) continue;
            if (seat) add(r, m, is, *seat);
            const bool first = counted.insert(m.flag).second;
            for (auto& [n, sum] : sums) {
                if (std::find(n->spots.begin(), n->spots.end(), m.flag) == n->spots.end()) continue;
                if (n->at.empty()) add(r, m, is, *d.seat(l.pieces[n->piece]));
                else sum += first;
            }
        }
    const float round = kEdged * 38 * d.mark * unit;
    const auto size = [&](const Heap& h) { return h.spots.size() > 1 ? round : kEdged * h.spots[0].tall; };
    for (size_t i = 0; i < heaps.size(); i++)
        for (size_t k = 0; k < i; k++) {
            Heap &a = heaps[i], &b = heaps[k];
            if (std::hypot(a.x() - b.x(), a.y() - b.y()) >= (a.spots.size() + b.spots.size() > 2 ? .4f : .29f) * (size(a) + size(b))) continue;
            b.left = std::min(a.left, b.left), b.right = std::max(a.right, b.right), b.top = std::min(a.top, b.top), b.bottom = std::max(a.bottom, b.bottom);
            b.spots.insert(b.spots.end(), a.spots.begin(), a.spots.end());
            heaps.erase(heaps.begin() + (long)i);
            i = k = SIZE_MAX;  // the new one may cover others: from the start
            break;
        }
    std::vector<Round> covers;
    const auto cover = [&](float x, float y, float wide) { covers.push_back({x, y, .46f * wide}); };
    const auto number = [&](float x, float y, int n, const Piece* of) {
        show_count(d.over, x, y, d.mark, n, d.letters, of);
        cover(x, y, round);
    };
    for (const Heap& h : heaps) {
        if (h.spots.size() > 1) continue;
        const Marker& k = h.spots[0];
        show_floor(d, d.over, k);
        cover(k.x, k.y, kEdged * k.tall);
    }
    for (const Heap& h : heaps) {
        if (h.spots.size() < 2) continue;
        const auto hides = [&](float x, float y) {
            float sum = 0;
            for (const auto& o : clear) sum += crossed(o, {{x, y, .5f * round}});
            return sum;
        };
        float least = hides(h.x(), h.y()), x = h.x(), y = h.y();
        for (int step = 1; step <= 4 && least > 0; step++)
            for (int way = 0; way < 16; way++) {
                const float a = (float)way * 3.14159265f / 8, far = .15f * (float)step * round, to = h.x() + far * std::sin(a), down = h.y() - far * std::cos(a);
                if (const float worth = hides(to, down); worth < least) least = worth, x = to, y = down;
            }
        number(x, y, (int)h.spots.size(), h.spots[0].of);
    }
    for (const auto& [n, sum] : sums)
        if (sum) {
            const Piece* seat = d.seat(l.pieces[n->piece]);
            const auto at = on(d, *seat, n->at);
            number(std::clamp(at[0], round / 2, d.w - round / 2), std::clamp(at[1], round / 2, d.h - round / 2), sum, seat);
        }
    return covers;
}

// where a place that is only drawn by hand, without a paper, ends
Rect Page::by_hand_only(const Drawing& d, const Piece& p) const {
    float left = level_plan::kMost, top = left, right = level_plan::kLeast, bottom = right;
    if (level->rooms[index(&p)].image || d.of || p.sheet || p.front) return {};
    for (const level_layout::Shape& o : scene->layout->shapes)
        if (&scene->layout->pieces[o.piece] == &p && Scene::solid(o) && holds(o.when))
            for (const auto& a : d.board.of(o.points)) {
                const auto [x, y] = d.on(*scene->layout, p, a[0], a[1]);
                left = std::min(left, x), right = std::max(right, x), top = std::min(top, y), bottom = std::max(bottom, y);
            }
    return left > right ? Rect{} : Rect{left, top, right - left, bottom - top};
}

// letters, numbers, spots, bars and people stay where they are; what they or each other would hide goes to the nearest free place beside its own, on its own paper
void Page::set_beside(const Drawing& d, std::vector<Marker>& marks, const std::vector<Round>& covers, const std::vector<std::vector<Round>>& bars, const std::vector<std::vector<Round>>& clear) const {
    std::vector<Round> all = covers;
    for (const auto& line : clear) all.insert(all.end(), line.begin(), line.end());
    const size_t fixed = all.size();
    for (Marker& m : marks) {
        const float wide = m.tall * m.icon->w / m.icon->h, edge = m.rimmed ? kEdged / 2 : .5f;
        const Rect hand = by_hand_only(d, *m.of);
        const Rect paper = hand.w > 2 * wide && hand.h > 2 * m.tall ? hand : d.of || !m.of->sheet ? Rect{0, 0, d.w, d.h} : d.board.sheets[m.of->sheet].paper;
        const Rect in = paper.inset(std::min(edge * wide + 3 * unit, paper.w / 2), std::min(edge * m.tall + 3 * unit, paper.h / 2));
        const float x = m.x, y = m.y;
        m.x = within(x, in.x, in.right());
        m.y = within(y, in.y, in.bottom());
        const bool moved = std::hypot(m.x - x, m.y - y) > 4 * unit;
        const Round own = round({m.x - wide / 2, m.y - m.tall / 2, wide, m.tall});
        std::vector<Round> near, placed;
        for (size_t i = 0; i < all.size(); i++)
            if (const Round& o = all[i]; std::hypot(o.x - m.x, o.y - m.y) < o.r + own.r + 1.7f * m.tall) {
                near.push_back(o);
                if (i >= fixed) placed.push_back(o);
            }
        // what is hidden of it, or of another by it
        const auto lost = [&](const Round& at) {
            float most = hidden(at, near);
            for (const Round& o : placed) most = std::max(most, hidden(o, {at}));
            for (const auto& line : clear) most = std::max(most, crossed(line, {at}));
            return most;
        };
        const level_plan::Sprite& ground = level->rooms[index(m.of)];
        const auto covers_it = [&](const level_plan::Sprite& b, float x, float y) {
            const int px = (int)std::floor((x - d.left) / d.k) - b.x, py = (int)std::floor((y - d.top) / d.k) - b.y;
            return b.image && px >= 0 && py >= 0 && px < b.image->w && py < b.image->h && b.image->pixels[((size_t)py * b.image->w + px) * 4 + 3] >= 128;
        };
        // another place than the room it belongs to: free paper, another room, or the other side of a bar
        const auto beyond = [&](float x, float y) {
            float worse = ground.image && !covers_it(ground, x, y) ? .1f : 0;
            for (const auto& [u, v] : {std::array{0.0f, 0.0f}, {.35f, 0.0f}, {-.35f, 0.0f}, {0.0f, .35f}, {0.0f, -.35f}}) {
                const float px = x + u * m.tall, py = y + v * m.tall;
                if (!d.of && ground.image && !covers_it(ground, px, py) && std::any_of(level->rooms.begin(), level->rooms.end(), [&](const level_plan::Sprite& b) { return covers_it(b, px, py); })) worse += .07f;
            }
            const auto way = chain({own.x, own.y}, {x, y}, 3 * unit);
            for (const auto& bar : bars)
                if (std::any_of(way.begin(), way.end(), [&](const Round& p) { return std::any_of(bar.begin(), bar.end(), [&](const Round& o) { return std::hypot(o.x - p.x, o.y - p.y) < o.r; }); })) worse += .15f;
            return worse;
        };
        float least = m.stays ? 0 : lost(own);
        if (least > (moved ? .05f : kCovered))
            for (int step = 2; step <= 6 && least > .05f; step++)
                for (int way = 0; way < 16; way++) {
                    const float a = (float)way * 3.14159265f / 8, far = .28f * (float)step * m.tall, x = own.x + far * std::sin(a), y = own.y - far * std::cos(a);
                    if (!in.contains(x, y)) continue;
                    if (const float worth = lost({x, y, own.r}) + beyond(x, y); worth < least - .04f) least = worth, m.x = x, m.y = y;
                }
        all.push_back({m.x, m.y, own.r});
    }
}

// everything else the game has at a place
void Page::mark_things(Drawing& d, const std::vector<Round>& covers, const std::vector<std::vector<Round>>& bars, const std::vector<std::vector<Round>>& clear) const {
    const level_layout::Level& l = *scene->layout;
    const State& now = hud.state;
    const bool all = hud.source.all;
    const float u = d.mark * unit;
    std::vector<Marker> marks;
    const auto star_at = [&](const Piece& p, float x, float y, char colour, bool got, float strength) {
        Marker k;
        k.icon = star(colour, got);
        k.x = x;
        k.y = y;
        k.tall = kStarTall * u;
        k.strength = strength;
        k.storey = kAnyStorey;
        k.says = scene->says(kStarSaid);
        k.of = &p;
        if (k.icon) marks.push_back(k);
    };
    // the page shows this sign beside its place, where something else lies on it
    const auto placed_again = [&](const Room& r, const Mark& m) {
        return std::any_of(l.icons.begin(), l.icons.end(), [&](const level_layout::Icon& i) {
            return i.kind == m.colour && !i.from.empty() && Scene::is(l.pieces[i.piece].room, r) && std::hypot(i.from[0][0] - m.at[0], i.from[0][1] - m.at[2]) < 1;
        });
    };
    for (const Room& r : scene->rooms) {
        if (!scene->laid[r.index] || !open(r)) continue;
        for (const Mark& m : r.map->marks) {
            if (m.at[1] <= kNowhere || uncoloured(m) || m.kind == lm::Exit || m.kind == lm::Landing) continue;
            const Piece &own = scene->piece(r, m), *seat = d.seat(own);
            if (!seat || !found(own) || (m.kind == lm::Site && placed_again(r, m))) continue;
            const Piece& p = *seat;
            const auto [x, y] = on(d, p, m.at);
            const bool got = now.flag(m.flag), there = now.holds(m.when), left = there && !got;
            const int storey = floor_of(d, r, m.at[0], m.at[1], m.at[2]);
            const auto add = [&](const ImagePtr& b, char says, float tall, Foot foot, bool is) {
                if (is) put(marks, b, x, y, tall * u, foot, storey, says, &p);
            };
            if (m.kind == lm::Star) {
                const level_layout::Change* c = change(m.flag);
                if (c && !holds(c->when)) continue;
                if (got ? there : all && this->left(m) != Left::None) star_at(p, x, y, m.colour, got, there ? 1 : kFaint);
            } else if (m.kind == lm::Save) {
                add(icon(kSave), kSaveSaid, kSaveTall, Foot::Middle, there);
                if (there) marks.back().rimmed = marks.back().lit = true;
            } else if (m.kind == lm::Thing) add(icon(kUnknown), kThingSaid, kThingTall, Foot::Pin, left && all && hud.shown[2]);
            else if (m.kind == lm::Bonus) add(icon(kBonus), kBonusSaid, kThingTall, Foot::Pin, left);
            else if (m.kind == lm::Hiding) add(icon(level_art::icon(m.colour)), m.colour, kPinTall, Foot::Pin, there && all && hud.shown[0]);
            else if (m.kind == lm::Standing && &r != here) {
                const size_t n = marks.size();
                add(icon(sign(m.colour)), m.colour, kPinTall, Foot::Pin, there && hud.shown[0]);
                if (marks.size() > n) marks.back().stays = true;
            }
            else if (m.kind == lm::Site) add(icon(sign(m.colour)), m.colour, kSignTall, Foot::Middle, there);
            else if (m.kind == lm::Find && left && all && hud.shown[2]) put(marks, icon(sign(m.colour)), x, y, kSignTall * u, Foot::Middle, storey, m.colour == 'c' ? (char)kCardSaid : m.colour, &p, kTogether);
            else if (m.kind == lm::Door) add(icon(sign(m.colour)), m.colour, kSignTall, Foot::Middle, there);
        }
        for (const lm::Healing& h : r.map->healing) {
            if (h.at[1] <= kNowhere || !now.holds(h.when) || (&r == here && !h.person.empty())) continue;
            const Piece &own = scene->piece(r, h.at[0], h.at[1], h.at[2]), *seat = d.seat(own);
            if (!seat || !found(own)) continue;
            const Piece& p = *seat;
            const auto [x, y] = on(d, p, h.at);
            put(marks, icon(kHeart), x, y, kSignTall * u, Foot::Middle, floor_of(d, r, h.at[0], h.at[1], h.at[2]), kHeartSaid, &p);
            if (!marks.empty()) marks.back().rimmed = true;
        }
    }
    for (const level_layout::Icon& i : l.icons) {
        const Piece* seat = d.seat(l.pieces[i.piece]);
        if (!seat || !found(l.pieces[i.piece]) || !holds(i.when)) continue;
        const Piece& p = *seat;
        const auto [x, y] = on(d, p, i.at);
        if (i.kind != level_layout::kAnyStar) {
            const bool save = i.kind == 'P', heart = i.kind == 'H';
            put(marks, icon(save ? kSave : heart ? kHeart : sign(i.kind)), x, y, (save ? kSaveTall : kSignTall) * u, Foot::Middle, kAnyStorey, save ? (char)kSaveSaid : heart ? (char)kHeartSaid : i.kind, &p);
            if ((save || heart) && !marks.empty()) marks.back().rimmed = true, marks.back().lit = save;
            continue;
        }
        for (const Room& r : scene->rooms)
            for (const Mark& m : r.map->marks)
                if (m.kind == lm::Star && m.colour == i.colour && (all || now.flag(m.flag))) star_at(p, x, y, m.colour, now.flag(m.flag), 1);
    }
    set_beside(d, marks, covers, bars, clear);
    for (Marker& k : marks) {
        if (k.n > 1) {  // at the corner of the sign where the least lies on it or beside it
            std::vector<Round> others = covers;
            for (const auto& line : clear) others.insert(others.end(), line.begin(), line.end());
            for (const Marker& o : marks)
                if (&o != &k) others.push_back({o.x, o.y, .46f * o.tall});
            float least = 2;
            for (const auto& [x, y] : {std::array{.38f, .32f}, {-.38f, .32f}, {.38f, -.32f}, {-.38f, -.32f}})
                if (const float part = hidden({k.x + x * k.tall, k.y + y * k.tall, .4f * k.tall}, others); part < least - .03f) least = part, k.number_x = x, k.number_y = y;
        }
        show_floor(d, d.under, k);
    }
}

// names and storeys last: a name grows smaller or breaks where a mark, another name or the edge of its paper is
void Page::mark_names(Drawing& d) const {
    const level_layout::Level& l = *scene->layout;
    std::vector<Rect> taken, cards;
    for (const auto* all : {&d.under, &d.over})
        for (const Stamp& s : *all) taken.push_back(s.at);
    if (d.badge.image && !d.larger_than_window()) taken.push_back(d.badge.at);
    if (!d.of) cards.push_back(d.board.card);
    for (size_t i = 1; i < d.board.sheets.size() && !d.of; i++)
        if (holds(l.papers[i])) cards.push_back(d.board.sheets[i].paper);
    const Dark* page_dark = (d.of && level ? *level : d).dark.get();
    // the largest way to write it near (x, y) that is clear of everything else
    const auto write = [&](const Piece& p, float x, float y, float most, const std::vector<std::vector<std::string>>& ways, float tall, uint32_t fill, bool needed) {
        const Rect page{0, 0, d.w, d.h}, edge = (d.of || !p.sheet ? page : d.board.sheets[p.sheet].paper).inset(5 * unit, 3 * unit);
        const float room = most > 0 ? std::min(edge.w, most * d.board.places[&p - l.pieces.data()].scale) : edge.w, smallest = std::max(hud.source.least * unit, (float)kLeastPixels);
        ImagePtr best;
        Rect to;
        float least = level_plan::kMost;
        const auto attempt = [&](float size, std::initializer_list<float> downs, std::initializer_list<float> asides) {
            for (const auto& way : ways) {
                const ImagePtr b = word(way, size * d.letters, fill);
                if (!b) continue;
                const float wide = (float)b->w / d.letters, high = (float)b->h / d.letters;
                for (const float down : downs)
                    for (const float aside : asides) {
                        const Rect at{std::clamp(x + aside * wide - wide / 2, edge.x, std::max(edge.x, edge.right() - wide)), std::clamp(y + down * high - high / 2, edge.y, std::max(edge.y, edge.bottom() - high)), wide, high};
                        float worth = 1e3f * (std::max(0.0f, wide - room) + std::max(0.0f, high - edge.h));
                        const Rect ink = at.inset(0, .12f * high);
                        for (const Rect& o : taken) worth += 2 * shared(ink, o);
                        for (size_t k = 0; k < cards.size() && !p.sheet; k++) worth += 9 * shared(at, cards[k]);
                        if (worth < least && fill == kBrown && page_dark) worth += .5f * d.k * d.k * darkness(*page_dark, {(ink.x - d.left) / d.k, (ink.y - d.top) / d.k, ink.w / d.k, ink.h / d.k});
                        if (worth >= least) continue;
                        least = worth;
                        best = b;
                        to = at;
                    }
            }
        };
        const auto sizes = [&](const auto& with) {
            for (float size = tall; least > 0; size = std::max(smallest, size - tall / 10)) {
                with(size);
                if (size <= smallest) break;
            }
        };
        sizes([&](float size) { attempt(size, {0.0f, .25f, -.25f, .5f, -.5f, 1.0f, -1.0f}, {0.0f, .25f, -.25f, .5f, -.5f}); });
        sizes([&](float size) { attempt(size, {0.0f, 1.0f, -1.0f, 1.5f, -1.5f, 2.0f, -2.0f}, {0.0f, .5f, -.5f, 1.0f, -1.0f}); });
        if (!best || (!needed && least > .35f * to.w * to.h)) return;
        d.over.push_back({best, to});
        d.over.back().of = &p;
        taken.push_back(to);
    };
    for (const level_layout::Text& t : l.texts) {
        const Piece* p = d.seat(l.pieces[t.piece]);
        if (!p || !found(l.pieces[t.piece]) || !holds(t.when)) continue;
        const auto [x, y] = on(d, *p, t.at);
        write(*p, x, y, 0, {{t.text}}, kNameTall * d.mark * unit, 0xFFFFFF, true);
    }
    for (size_t i = 0; i < l.names.size(); i++) {
        const level_layout::Name& n = l.names[i];
        const Piece* p = d.seat(l.pieces[n.piece]);
        if (!p || !found(l.pieces[n.piece]) || !holds(n.when) || scene->names[i].empty()) continue;
        std::vector<std::vector<std::string>> ways{scene->names[i]};
        std::string one;
        for (const std::string& part : scene->names[i]) one += (one.empty() || (unsigned char)part[0] >= 0xE3 ? "" : " ") + part;
        ways.insert(ways.begin(), {one});
        for (int rows = 2; rows <= 3; rows++)
            if (auto broken = broken_into(one, rows); (int)broken.size() == rows) ways.push_back(broken);
        const auto [x, y] = on(d, *p, n.at);
        write(*p, x, y, n.wide, ways, kNameTall * std::min(d.mark, 1.25f) * unit, kBrown, false);
    }
}

// the people of Mario's room and the hearts that lie there
std::vector<Marker> Page::crowd(const Drawing& d) {
    std::vector<Marker> people;
    if (!here || !scene->laid[here->index] || (d.of && !Scene::is(d.of->room, *here))) return people;
    healing = false;
    const State& now = hud.state;
    const double time = seconds();
    std::vector<Person> was;
    was.swap(stood);
    const float u = d.mark * unit, scale = board.places[&scene->first(*here) - scene->layout->pieces.data()].scale;
    const auto stand = [&](const ImagePtr& b, float x, float y, float z, float tall, Foot foot, char says) {
        if (!b || y <= kLost) return;
        Person who{b, x, z, was.empty() ? 0 : time};
        const auto same = std::find_if(was.begin(), was.end(), [&](const Person& o) { return o.icon == b && std::hypot(o.x - x, o.z - z) * scale < unit; });
        if (same != was.end()) {
            who = *same;
            same->icon = nullptr;
        }
        stood.push_back(who);
        const Piece* seat = d.seat(scene->piece(*here, who.x, y, who.z));
        if (!seat) return;
        const auto at = on(d, *seat, std::array{who.x, y, who.z});
        // one that walks stays by itself
        put(people, b, at[0], at[1], tall * u, foot, time - who.since < kSettled ? (int)stood.size() + 100 : 0, says, seat);
    };
    const auto heal = [&](float x, float y, float z) {
        healing = true;
        const size_t n = people.size();
        stand(icon(kHeart), x, y, z, kSignTall, Foot::Middle, kHeartSaid);
        if (people.size() > n) people.back().rimmed = true;
    };
    for (int i = 0; i < now.people(); i++) {
        const std::string who = now.person(i);
        float x = now.person_at(i, 0), y = now.person_at(i, 1), z = now.person_at(i, 2);
        if (here->map->side && y > kLost) {
            z = -y;
            y = 0;
        }
        if (const char kind = hud.shown[0] ? this->kind(*here, who) : 0) stand(icon(sign(kind)), x, y, z, kPinTall, Foot::Pin, kind);
        if (healer(who)) heal(x, y, z);
    }
    for (const Mark& m : here->map->marks)
        if (hud.shown[0] && m.kind == lm::Standing && now.holds(m.when)) stand(icon(sign(m.colour)), m.at[0], m.at[1], m.at[2], kPinTall, Foot::Pin, m.colour);
    return people;
}

void Page::draw_round(Canvas& c, const Rect& to, bool down, bool cards) const {
    const ImagePtr ring = icon(kFrame), b = cards ? (scene->art.cards ? scene->art.cards : icon(kNote)) : scene->art.book;
    const bool full = cards && scene->art.cards;
    float x = to.cx(), y = to.cy();
    const float tall = to.h * (down ? .92f : 1), wide = tall * ring->w / ring->h;
    c.image(ring, {x - wide / 2, y - tall / 2, wide, tall});
    const Rect s = full ? Rect{0, 0, (float)b->w, (float)b->h} : solid(*b, 200);
    const float k = full ? ring_share * tall / s.h : std::min(.52f * tall / s.h, .54f * tall / s.w);
    x -= s.cx() * k;
    y -= s.cy() * k + (full ? 0 : tall / 90);
    c.image(b, {x, y, b->w * k, b->h * k});
}

ImagePtr Page::disc(const std::string& sign, bool grey) const {
    ImagePtr& made = discs[{sign, grey}];
    if (made) return made;
    const ImagePtr ring = icon(kFrame), text = label(sign, 60, 0xFFFFFF, 0).image;
    Raster b(ring->w * 88 / ring->h, 88);
    b.image(*ring, 0, 0, (float)b.w(), 88);
    if (text) {
        const Rect s = solid(*text, 128);
        const float k = std::min(.5f * 88 / s.h, .62f * b.w() / s.w);
        b.image(*text, b.w() / 2.0f - s.cx() * k, 43 - s.cy() * k, text->w * k, text->h * k);
    }
    return made = looking(b.take(), grey ? Look::Grey : Look::Plain);
}

ImagePtr Page::arrow() const {
    if (!triangle) {
        Raster b(40, 40);
        b.fill(b.mask({{{20, 35, 5}, {7, 33, 33}}}, 4.5f), 0);
        b.fill(b.mask({{{20, 31, 9}, {12, 30, 30}}}, 1), 0xFFFFFF);
        triangle = b.take();
    }
    return triangle;
}

// higher or lower than Mario: two lines, never the triangle of a way
ImagePtr Page::chevron() const {
    if (!height) {
        Raster b(40, 40);
        const auto lines = [&](float grow, uint32_t colour) { b.fill(b.mask({{{6, 20, 20}, {28, 12, 12}}, {{20, 34, 34}, {12, 28, 28}}}, grow), colour); };
        lines(6.5f, 0x46301C);
        lines(3, 0xFFFFFF);
        height = b.take();
    }
    return height;
}

ImagePtr Page::closing() const {
    if (!cross) {
        Raster b(80, 80);
        b.fill(b.mask({{{18, 62, 62}, {18, 62, 62}}, {{62, 18, 18}, {18, 62, 62}}}, 7), 0xFFFFFF);
        cross = b.take();
    }
    return cross;
}

ImagePtr Page::returning() const {
    if (!leftward) {
        Raster b(80, 80);
        b.fill(b.mask({{{14, 40, 40}, {40, 16, 64}}, {{38, 66, 66}, {33, 33, 47}}, {{38, 66, 38}, {33, 47, 47}}}, 4), 0xFFFFFF);
        leftward = b.take();
    }
    return leftward;
}

// around the map while the buttons belong to it
ImagePtr Page::frame() const {
    if (!ring) {
        Raster b(kRing, kRing);
        constexpr float kLow = kRing * .375f, kHigh = kRing - kLow;
        const Shape inside{{{kLow, kHigh, kHigh}, {kLow, kLow, kHigh}}, {{kLow, kHigh, kLow}, {kLow, kHigh, kHigh}}};
        b.clip(b.mask(inside, kLow - 12), true);
        b.fill(b.mask(inside, kLow - 1), kBrown);
        b.fill(b.mask(inside, kLow - 3), 0xFFD23C);
        b.unclip();
        ring = b.take();
    }
    return ring;
}

ImagePtr Page::word(const std::vector<std::string>& lines, float tall, uint32_t fill) const {
    std::string key;
    for (const std::string& l : lines) key += l + "\n";
    ImagePtr& made = words[{key, (int)std::lround(4 * tall)}];  // a text has one colour: names and counts are brown, storeys white
    if (made) return made;
    std::vector<ImagePtr> rows;
    int wide = 0;
    for (const std::string& l : lines) {
        if (const ImagePtr b = label(l, tall, fill, fill == kBrown ? kCream : 0, fill == kBrown ? kTextOutline : kTitle).image) rows.push_back(b), wide = std::max(wide, b->w);
    }
    if (rows.empty()) return nullptr;
    const int step = rows[0]->h * 4 / 5;
    Raster all(wide, step * ((int)rows.size() - 1) + rows[0]->h);
    for (size_t i = 0; i < rows.size(); i++) all.image(*rows[i], (wide - rows[i]->w) / 2.0f, (float)(step * (int)i), (float)rows[i]->w, (float)rows[i]->h);
    return made = all.take();
}

void Page::stamp_top() {
    const auto stamp = [&](const ImagePtr& b, float x, float y, float tall, float ax = .5f, Look look = Look::Plain) {
        if (!b) return;
        const float wide = tall * b->w / b->h;
        stamps.push_back({looking(b, look), {x - wide * ax, y - tall / 2, wide, tall}, look == Look::Grey ? 0x96FFFFFF : kWhite});
    };
    struct Cell {
        int filter = -1;
        std::vector<std::pair<ImagePtr, float>> icons;
        ImagePtr text;
        float wide = 0;
    };
    constexpr float kTall = 62, kText = 42, kApart = 14;
    const float u = unit;
    const State& now = hud.state;
    const lm::Map& map = scene->map;
    const auto words = [&](int got, int all) -> ImagePtr {
        const ImagePtr b = label(std::to_string(got) + "/" + std::to_string(all), kText * u, 0xFFFFFF, 0).image;
        if (!b) return nullptr;
        const Rect s = solid(*b, 1).inset(-6 * u, 0);
        return Raster(*b).cut((int)s.x, 0, (int)s.w, b->h);
    };
    std::vector<Cell> cells;
    const auto count = [&](int filter, auto is) {
        int got = 0, all = 0;
        std::set<int> met;
        for (const lm::Room& r : map.rooms)
            for (const Mark& m : r.marks)
                if (is(m) && (m.flag < 0 || met.insert(m.flag).second)) all++, got += now.flag(m.flag);
        if (all) cells.push_back({filter, {{icon(filter == 1 ? kSpot : kUnknown), filter == 1 ? .6f : .9f}}, words(got, all)});
    };
    count(1, [](const Mark& m) { return uncoloured(m) && m.at[1] > kNowhere; });
    bool toads = false;
    for (size_t i = 0, to; i < map.toads.size(); i = to) {
        int got = 0, all = 0;
        for (to = i; to < map.toads.size() && map.toads[to].kind == map.toads[i].kind; to++) {
            all += map.toads[to].many;
            if (now.holds(map.toads[to].when)) got += map.toads[to].many;
        }
        cells.push_back({0, {{icon(level_art::icon(map.toads[i].kind)), .9f}}, words(got, all)});
        toads = true;
    }
    if (!toads && offered[0]) cells.push_back({0, {{icon("Bln.0"), .9f}}, nullptr});
    if (hud.source.all) count(2, [](const Mark& m) { return m.kind == lm::Thing; });
    if (hud.source.all && offered[2] && std::none_of(cells.begin(), cells.end(), [](const Cell& k) { return k.filter == 2; })) cells.push_back({2, {{icon(kUnknown), .9f}}, nullptr});
    if (hud.source.all && std::any_of(map.cards.begin(), map.cards.end(), [&](int f) { return !now.flag(f); })) cells.push_back({-1, {{icon(kCards), 1}}, nullptr});
    Cell stars;
    for (const lm::Room& r : map.rooms)
        for (const Mark& m : r.marks)
            if (m.kind == lm::Star) stars.icons.push_back({star(m.colour, now.flag(m.flag)), .85f});
    if (map.bigStar >= 0) stars.icons.push_back({icon(now.flag(map.bigStar) ? "PaintStar.0" + std::to_string(area(course)) : "PaintStar.07"), 1.1f});
    if (!stars.icons.empty()) cells.push_back(stars);
    for (Cell& k : cells) {
        std::erase_if(k.icons, [](const auto& i) { return !i.first; });
        for (const auto& [b, size] : k.icons) k.wide += std::max(k.filter < 0 ? 0 : kTall, kTall * size * b->w / b->h) + 4;
        if (k.text) k.wide += kText * k.text->w / k.text->h;
    }
    const float from = kMargin + kTitleWide + 20, room = help.x / u - from - kHang;
    float best = 0;
    size_t first = cells.size();  // the cells of the first row
    const auto across = [&](size_t a, size_t b) {
        float wide = -kApart;
        for (size_t i = a; i < b; i++) wide += cells[i].wide + kApart;
        return std::max(1.0f, wide);
    };
    for (size_t n = cells.size(); n > 0; n--) {
        const int rows = n < cells.size() ? 2 : 1;
        const float k = std::min({room / std::max(across(0, n), across(n, cells.size())), 124 / (rows * (kTall + 6)), 1.25f});
        if (k > best) best = k, first = n;
    }
    std::fill(filters.begin(), filters.end(), Rect{});
    float end = from, x = from;
    for (size_t i = 0; i < cells.size(); i++) {
        if (i == first) x = from;
        const Cell& k = cells[i];
        const float y = kMargin + 64 + (first == cells.size() ? 0 : i < first ? -.5f : .5f) * (kTall + 6) * best;
        const bool button = k.filter >= 0 && offered[k.filter];
        const Look look = button && !hud.shown[k.filter] ? Look::Grey : Look::Plain;
        const float size = button && hud.pressed == k.filter ? .92f : 1;
        const float wide = k.wide * best, left = x;
        if (button) {
            stamp(icon(kFrame), (x + kTall / 2 * best) * u, y * u, kTall * best * size * u, .5f, look);
            Rect& f = filters[k.filter];
            const Rect own = box(left - kApart / 2, y - (kTall + 6) * best / 2, wide + kApart, (kTall + 6) * best);
            if (!f.w) f = own;
        }
        for (const auto& [b, tall] : k.icons) {
            const float own = std::max(k.filter < 0 ? 0 : kTall, kTall * tall * b->w / b->h) * best, high = kTall * tall * best * size * (button ? .65f : 1);
            stamp(b, (x + own / 2) * u, y * u - (button ? u : 0), high * u, .5f, look);
            x += own + 4 * best;
        }
        if (k.text) stamp(k.text, x * u, y * u, kText * best * u, 0);
        x = left + wide + kApart * best;
        end = std::max(end, left + wide);
    }
    const float round = kRound * (hud.pressed == kHelp ? .92f : 1);
    stamp(icon(kFrame), help.cx(), help.cy(), round * u);
    if (const ImagePtr b = label("?", .8f * kRound * u, 0xFFFFFF, 0).image) {
        const Rect s = solid(*b, 128);
        const float k = .46f * round * u / s.h;
        stamps.push_back({b, {help.cx() - s.cx() * k, help.cy() - s.cy() * k - u, b->w * k, b->h * k}});
    }
    free = {(end + 8) * u, 0, help.x - (end + 16) * u, (kBoardY - 8) * u};
}

void Page::paint(Canvas& c, const Stamp& s, const Fit& at) const {
    const Rect to = at.of(s.at);
    if (s.turn != 0) c.turned(s.image, to.cx(), to.cy(), to.w, to.h, s.turn, false, s.tint);
    else c.image(s.image, to, s.tint);
}

// the part `in` of the page: the normal pictures enlarged, and the sharp one where it lies
void Page::paint_ground(Canvas& c, const Drawing& d, const Fit& at, const Sharp& sharp, const Rect& in, float strength) const {
    Rect to;
    if (sharp.image) {
        const Rect& r = sharp.at;
        to = at.of({d.left + r.x * d.k, d.top + r.y * d.k, r.w * d.k, r.h * d.k});
    }
    const Rect sharp_in = in.both(inner(to));
    for (const Rect& r : around(in, sharp_in)) {
        c.push_clip(r);
        for (size_t i = d.of ? 1 : 0; i < d.ground.size(); i++) paint(c, weaker(d.ground[i], strength), at);
        if (d.rim.image) paint(c, weaker(d.rim, strength), at);
        c.pop_clip();
    }
    if (!sharp.image || sharp_in.w <= 0 || sharp_in.h <= 0) return;
    c.push_clip(sharp_in);
    paint(c, weaker({sharp.image, to}, strength), {});
    c.pop_clip();
}

// a sign goes at once when its place leaves the window of a room: a pale one means something else
float Page::inside(const Drawing& d, float x, float y) const {
    const Rect& r = d.window;
    return !d.edges[0] ? 1 : within(1 + std::min({x - r.x, y - r.y, r.right() - x, r.bottom() - y}) / unit, 0, 1);
}

// where a sign of the place x, y stands: it stays whole as long as its place is in the window
std::array<float, 2> Page::whole(const Drawing& d, const Stamp& s, float x, float y, float size) const {
    if (!d.edges[0] || inside(d, x, y) <= 0) return {x, y};
    const Rect& in = d.window;
    const Rect all = s.x == Stamp::kOwnMiddle ? Rect{-s.at.w / 2, -s.at.h / 2, s.at.w, s.at.h} : s.all;
    return {within(x, in.x - all.x * size, in.right() - all.right() * size), within(y, in.y - all.y * size, in.bottom() - all.bottom() * size)};
}

// where a sign of the layout `l` lies while `d` is drawn
Rect Page::seen(const Stamp& s, const Drawing& l, const Drawing& d, const Fit& at, float lit) const {
    const float far = at.k * d.k / l.k, own = mark_size(at.k * d.k) / l.mark * lerp(1, kChosenSign, lit);
    const auto [x, y] = s.place();
    const auto [px, py] = whole(d, s, at.x + x * far, at.y + y * far, own);
    const float wide = s.at.w * own, high = s.at.h * own, cx = px + (s.at.cx() - x) * own, cy = py + (s.at.cy() - y) * own;
    return {cx - wide / 2, cy - high / 2, wide, high};
}

// each sign stays at its place on the map in the size that fits the scale, also between two layouts
void Page::paint_marks(Canvas& c, const Drawing& d, const Fit& at, bool over) const {
    const bool main = &d == picture() && signs;
    for (const bool last : {true, false}) {
        const Drawing* l = !main ? (last ? nullptr : &d) : last ? signs_before.get() : signs.get();
        if (!l) continue;
        const float share = std::min(1.0f, last ? 2 - 2 * signs_share : 2 * signs_share);
        for (Stamp s : over ? l->over : l->under) {
            if (last && !s.fresh) continue;
            const auto [x, y] = s.place();
            const float seen_of = std::min(main && s.fresh ? share : 1, inside(d, at.x + x * at.k * d.k / l->k, at.y + y * at.k * d.k / l->k));
            if (seen_of <= 0) continue;
            s = weaker(s, seen_of);
            const auto door = main && s.letter ? lit_doors.find(s.letter) : lit_doors.end();
            const float lit = door == lit_doors.end() ? 0 : door->second;
            s.at = seen(s, *l, d, at, lit);
            paint(c, s);
            if (lit <= 0) continue;
            s.image = looking(s.image, Look::Lit);
            s.tint = faded((float)(s.tint >> 24) / 255 * lit);
            paint(c, s);
        }
    }
}

void Page::draw_drawing(Canvas& c, Drawing& d, const Drawing* before, float dt) {
    const bool main = &d == picture(), sharpened = main && (sharp.image || sharp_before.image);
    const Fit at = fit(d, main ? shown : usual(d, dt));
    const bool clipped = d.of;
    const Rect in = clipped ? d.window : Rect{0, 0, c.width(), c.height()};
    if (clipped) c.push_clip(in);
    if (before && !sharpened) {
        Fit was = before->at;
        if (before->of == d.of) was = {at.k * d.k / before->k, at.x + at.k * (d.left - before->left * d.k / before->k), at.y + at.k * (d.top - before->top * d.k / before->k)};
        for (const Stamp& s : before->ground) paint(c, s, was);
    }
    d.at = at;
    const float share = before && !sharpened ? fade : 1;
    if (d.of) {
        Stamp paper = d.ground[0];
        if (share < 1) paper.tint = faded(share);
        paint(c, paper, at);
    }
    if (main && sharp_share < 1) {
        const Rect own = sharp.image ? in.both(inner(at.of({d.left + sharp.at.x * d.k, d.top + sharp.at.y * d.k, sharp.at.w * d.k, sharp.at.h * d.k}))) : in;
        for (const Rect& r : around(in, own)) paint_ground(c, d, at, sharp_before, r, 1);
        paint_ground(c, d, at, sharp_before, own, std::min(1.0f, 2 - 2 * sharp_share));
        paint_ground(c, d, at, sharp, own, std::min(1.0f, 2 * sharp_share));
    } else paint_ground(c, d, at, main ? sharp : Sharp{}, in, share);
    if (d.edges[0]) {
        const float pad = 15 * unit, left = d.window.x - at.x, top = d.window.y - at.y, right = at.k * d.w - d.window.w - left, bottom = at.k * d.h - d.window.h - top;
        const auto edge = [&](const ImagePtr& b, float x, float y, float hidden) {
            if (hidden > pad) c.image(b, {d.window.x + x, d.window.y + y, (float)b->w, (float)b->h}, faded(std::min(1.0f, (hidden - pad) / (40 * unit))));
        };
        edge(d.edges[0], 0, 0, left);
        edge(d.edges[1], d.window.w - d.edges[1]->w, 0, right);
        edge(d.edges[2], 0, 0, top);
        edge(d.edges[3], 0, d.window.h - d.edges[3]->h, bottom);
    }
    paint_marks(c, d, at, false);
    std::vector<Stamp> people;
    for (const Marker& m : crowd(at.k == 1 ? d : larger(d, at.k))) show(people, m);
    for (Stamp& s : people) {
        const auto [x, y] = s.place();
        s.x = x + at.x, s.y = y + at.y;
        const auto [px, py] = whole(d, s, s.x, s.y, 1);
        s.at.x += px - x, s.at.y += py - y;
        if (const float share = inside(d, s.x, s.y); share > 0) paint(c, weaker(s, share));
    }
    paint_marks(c, d, at, true);
    if (d.badge.image) paint(c, d.badge, {1, d.window.x, d.window.y});
    const bool moved = main && (chosen || gliding < 1 || at.k > 1);  // Mario may be outside of it
    if (clipped && !moved) c.pop_clip();
    if (main) mario_at = {};
    if (const auto m = mario(d)) {
        const auto [x, y] = d.of ? std::array{mx, mz} : *m;
        if (d.of || (x >= 0 && y >= 0 && x <= d.w && y <= d.h)) {
            const ImagePtr b = icon(kMario);
            const float tall = kMarioTall * mark_size(at.k * d.k) * unit, wide = tall * b->w / b->h;
            const Rect to{at.x + x * at.k - wide / 2, at.y + y * at.k - tall * .9f, wide, tall};
            c.image(b, to);
            if (main) mario_at = to;
        }
    }
    if (clipped && moved) c.pop_clip();
    if (main) this->people = std::move(people);
}

std::optional<std::array<float, 2>> Page::mario(const Drawing& d) const {
    if (!here || !stands || !hud.state.placed() || (d.of && (!Scene::is(d.of->room, *here) || (d.of == subject() && !d.seat(*stands))))) return {};
    const Piece& p = d.of ? *d.of : *stands;
    const Rect& in = p.in;
    const bool cut = in.w > 0;
    return on(d, p, std::array{cut ? within(hud.state.x(), in.x, in.right()) : hud.state.x(), mario_y(), cut ? within(mario_z(), in.y, in.bottom()) : mario_z()});
}

Fit Page::fit(const Drawing& d, const View& v) const {
    return {v.scale, d.window.cx() - v.scale * (d.left + v.x * d.k), d.window.cy() - v.scale * (d.top + v.y * d.k)};
}

View Page::within_limits(const Drawing& d, View v, float below) const {
    v.scale = std::clamp(v.scale, 1.0f, most(d));
    const auto hold = [](float at, float size, float seen) { return seen >= size ? size / 2 : std::clamp(at, seen / 2, size - seen / 2); };
    v.x = (hold(d.left + v.x * d.k, d.w, d.window.w / v.scale) - d.left) / d.k;
    v.y = (hold(d.top + v.y * d.k, d.h + below / v.scale, d.window.h / v.scale) - d.top) / d.k;
    return v;
}

// the view nobody chose: all of the level, or the room around Mario
View Page::usual(const Drawing& d, float dt) {
    float x = d.window.w / 2, y = d.window.h / 2;
    if (d.of) {
        const auto m = mario(d);
        if (m) {
            x = within((*m)[0], 0, d.w);
            y = within((*m)[1], 0, d.h);
            const float k = mx == kLost ? 1 : std::min(1.0f, dt * 12);
            x = mx = mx == kLost ? x : lerp(mx, x, k);
            y = mz = k == 1 ? y : lerp(mz, y, k);
        } else x = d.w / 2, y = d.h / 2;
        y -= .05f * d.window.h;
    }
    return within_limits(d, {1, (x - d.left) / d.k, (y - d.top) / d.k});
}

// every chosen view comes in here
void Page::look(const View& v) {
    const Drawing& d = *picture();
    view = shown = within_limits(d, v, below());
    chosen = view.scale > 1 || d.larger_than_window() || std::fabs(view.y - within_limits(d, view).y) * d.k > .5f;
    about_mario = false;
    gliding = 1;
}

void Page::go(const View& v) {
    const View from = shown;
    look(v);
    left_at = shown = from;
    gliding = 0;
}

void Page::zoom(float factor, std::optional<std::array<float, 2>> at) {
    const Drawing& d = *picture();
    const Fit now = fit(d, shown);
    const float middle[2] = {d.window.cx(), d.window.cy()};
    std::array<float, 2> p{middle[0], middle[1]};
    const bool about = !at && (!chosen || about_mario);
    if (at) p = {within((*at)[0], d.window.x, d.window.right()), within((*at)[1], d.window.y, d.window.bottom())};
    else if (const auto m = about ? mario(d) : std::nullopt) p = {now.x + (*m)[0] * now.k, now.y + (*m)[1] * now.k};
    View v = shown;
    v.scale = std::clamp(shown.scale * factor, 1.0f, most(d));
    v.x = ((p[0] - now.x) / now.k - d.left) / d.k - (p[0] - middle[0]) / (v.scale * d.k);
    v.y = ((p[1] - now.y) / now.k - d.top) / d.k - (p[1] - middle[1]) / (v.scale * d.k);
    look(v.scale > 1 ? v : within_limits(d, v));
    about_mario = about;
    if (about && view.scale == 1) normal();
}

void Page::move(float dx, float dy) {
    const float k = shown.scale * picture()->k;
    look({shown.scale, shown.x - dx / k, shown.y - dy / k});
}

void Page::normal() {
    door_text.clear();
    if (!chosen) return;
    go(shown);
    chosen = false;
}

void Page::centre() {
    door_text.clear();
    const Drawing& d = *picture();
    const auto m = mario(d);
    if (!m) return;
    if (shown.scale == 1) return normal();
    go({shown.scale, ((*m)[0] - d.left) / d.k, ((*m)[1] - d.top) / d.k});
    about_mario = true;
}

// both sides of a door at once where a scale that helps shows both, else one after the other
void Page::door(int step) {
    const Drawing& d = *picture();
    const Rect& f = d.window;
    std::map<std::pair<size_t, std::string>, std::map<int, std::array<float, 2>>> doors;
    for (const level_layout::Sign& s : scene->layout->signs) {
        const Piece* seat = s.number() ? nullptr : d.seat(scene->layout->pieces[s.piece]);
        if (seat && shows(s) && leads_on(s)) doors[{strlen(s.text), s.text}].try_emplace(s.end, on(d, *seat, s.at));
    }
    struct Stop {
        std::string text;
        int end;
        View to;
    };
    std::vector<Stop> stops;
    const float scale = std::min(std::max(shown.scale, kDoorScale), most(d));
    const auto add = [&](const std::string& text, int end, float k, float x, float y) { stops.push_back({text, end, {k, (x - d.left) / d.k, (y - d.top) / d.k}}); };
    for (const auto& [key, ends] : doors) {
        float left = level_plan::kMost, top = left, right = level_plan::kLeast, bottom = right;
        for (const auto& [end, p] : ends) left = std::min(left, p[0]), right = std::max(right, p[0]), top = std::min(top, p[1]), bottom = std::max(bottom, p[1]);
        const float room = kDoorRoom * unit, fits = std::min((f.w - 2 * room) / std::max(1.0f, right - left), (f.h - 2 * room) / std::max(1.0f, bottom - top));
        if (ends.size() > 1 && fits >= std::min(kDoorScale, scale)) add(key.second, -1, std::min(fits, scale), (left + right) / 2, (top + bottom) / 2);
        else
            for (const auto& [end, p] : ends) add(key.second, end, scale, p[0], p[1]);
    }
    if (stops.empty()) return;
    const int n = (int)stops.size();
    int at = -1;
    for (int i = 0; i < n; i++)
        if (stops[i].text == door_text && (at < 0 || stops[i].end == door_end)) at = i;
    at = at < 0 ? (step > 0 ? 0 : n - 1) : (at + step % n + n) % n;
    door_text = stops[at].text;
    door_end = stops[at].end;
    go(stops[at].to);
}

void Page::filter(int step) {
    std::vector<int> all;
    for (const int k : {1, 0, 2})  // as in the row at the top
        if (offered[k]) all.push_back(k);
    const int n = (int)all.size() + 1, on = (int)std::count_if(all.begin(), all.end(), [&](int k) { return hud.shown[k]; });
    const int now = on == 1 && n > 2 ? 1 + (int)(std::find_if(all.begin(), all.end(), [&](int k) { return hud.shown[k]; }) - all.begin()) : 0, next = ((now + step) % n + n) % n;
    for (int i = 0; i + 1 < n; i++) hud.shown[all[i]] = !next || next == i + 1;
    hud.touched++;
}

void Page::reset() {
    chosen = about_mario = false;
    gliding = 1;
    signs_share = 1;
    signs = signs_before = nullptr;
    rest();
}

void Page::leave() {
    hud.opened = hud.picked = -1;
    views.clear();
    reset();
}

void Page::open(int piece) {
    if (piece < 0 && !opens(*stands)) return;
    hud.opened = piece;
    hud.large = true;
}

void Page::close_room() { hud.large = false; }

// the next room on the page of the level, in the order of their numbers
void Page::pick(int step) {
    std::vector<std::pair<int, int>> all;
    for (const Piece& p : scene->layout->pieces)
        if (opens(p) == &p) all.push_back({scene->number(*scene->placed(p.room)), index(&p)});
    if (all.empty()) return;
    std::sort(all.begin(), all.end());
    const int n = (int)all.size(), now = hud.picked < 0 ? index(stands) : hud.picked;
    const int at = (int)(std::find_if(all.begin(), all.end(), [&](const auto& o) { return o.second == now; }) - all.begin());
    const int next = all[at == n ? (step > 0 ? 0 : n - 1) : (at + step + n) % n].second;
    hud.picked = next == index(stands) ? -1 : next;
}

void Page::tap(float x, float y) {
    if (large) return read_sign(x, y);
    if (const Piece* p = room_at(x, y)) open(p == stands ? -1 : index(p));
}

// the room under a finger on the page of the level: its signs, then its ground, then what is nearest within a fingertip
const Piece* Page::room_at(float x, float y) const {
    const Fit& at = level->at;
    const Rect& card = board.card;
    if (carded() && Rect{panel().x + card.x, panel().y + card.y, card.w, card.h}.contains(x, y)) return opens(*stands);
    if (mario_at.contains(x, y)) return opens(*stands);
    std::vector<std::pair<Rect, const Piece*>> all;
    for (const Stamp& s : level->under) all.push_back({at.of(s.at), s.of});
    for (const Stamp& s : people) all.push_back({s.at, s.of});
    for (const Stamp& s : level->over) all.push_back({at.of(s.at), s.of});
    for (auto s = all.rbegin(); s != all.rend(); ++s)
        if (s->second && s->first.contains(x, y))
            if (const Piece* p = opens(*s->second)) return p;
    const auto& pieces = scene->layout->pieces;
    std::vector<std::pair<const Piece*, Points>> drawn;  // by hand, the topmost first
    const auto& shapes = scene->layout->shapes;
    for (auto o = shapes.rbegin(); o != shapes.rend(); ++o) {
        const Piece& p = pieces[o->piece];
        if (!Scene::solid(*o) || !holds(o->when) || !found(p) || !opens(p)) continue;
        drawn.push_back({opens(p), {}});
        for (const auto& a : board.of(o->points)) drawn.back().second.push_back(level->on(*scene->layout, p, a[0], a[1]));
    }
    const auto ground = [&](float px, float py) -> const Piece* {
        px = (px - at.x) / at.k, py = (py - at.y) / at.k;
        for (size_t i = pieces.size(); i-- > 0;) {
            const level_plan::Sprite& b = level->rooms[i];
            const int sx = (int)std::floor(px) - b.x, sy = (int)std::floor(py) - b.y;
            if (b.image && sx >= 0 && sy >= 0 && sx < b.image->w && sy < b.image->h && b.image->pixels[((size_t)sy * b.image->w + sx) * 4 + 3] > 128)
                if (const Piece* p = opens(pieces[i])) return p;
        }
        for (const auto& [own, outline] : drawn)
            if (!away_from(outline, px, py, true)) return own;
        return nullptr;
    };
    if (const Piece* p = ground(x, y)) return p;
    for (int ring = 1; ring <= 4; ring++)
        for (int way = 0; way < 16; way++) {
            const float a = (float)way * 3.14159265f / 8, far = (float)ring * kFinger / 4 * unit;
            if (const Piece* p = ground(x + far * std::sin(a), y - far * std::cos(a))) return p;
        }
    return nullptr;
}

// the nearest sign within a fingertip says what it is
void Page::read_sign(float x, float y) {
    const Drawing& d = *picture();
    const Fit& at = d.at;
    const std::string* says = nullptr;
    Rect sign;
    bool fixed = false;
    std::array<float, 2> place{};
    float least = kFinger * unit;
    const auto nearest = [&](float far, const std::string* words) {
        if (!words || far >= least) return false;
        least = far, says = words;
        return true;
    };
    const auto of_sign = [&](const Stamp& s) { return std::array{at.x + at.k * d.k / signs->k * s.place()[0], at.y + at.k * d.k / signs->k * s.place()[1]}; };
    std::vector<std::pair<Rect, const Stamp*>> all;
    for (const auto* some : {&signs->under, &signs->over})
        for (const Stamp& s : *some)
            if (const auto [px, py] = of_sign(s); inside(d, px, py) > 0) all.push_back({seen(s, *signs, d, at), &s});
    const auto off = [&](const Rect& r) { return std::hypot(std::max({r.x - x, x - r.right(), 0.0f}), std::max({r.y - y, y - r.bottom(), 0.0f})) + .1f * std::hypot(r.cx() - x, r.cy() - y); };
    for (const auto& [r, s] : all)
        if (nearest(off(r), s->says)) {
            sign = r, place = of_sign(*s);
            for (const auto& [other, o] : all)
                if (o->says && o->place() == s->place()) sign = join(sign, other);
        }
    for (const Stamp& s : people)
        if (inside(d, s.place()[0], s.place()[1]) > 0 && nearest(off(s.at), s.says)) sign = s.at, place = s.place();
    if (d.badge.image)
        if (const Rect r{d.window.x + d.badge.at.x, d.window.y + d.badge.at.y, d.badge.at.w, d.badge.at.h}; nearest(off(r), d.badge.says)) sign = r, fixed = true;
    // lines and areas: a sign on them goes first
    const float px = (x - at.x) / at.k, py = (y - at.y) / at.k, later = 10 * unit;
    const auto along = [&](const Points& line, bool area, const std::string* words) {
        std::array<float, 2> near{px, py};
        if (!nearest(at.k * away_from(line, px, py, area, &near) + later, words)) return;
        fixed = false;
        place = {at.x + near[0] * at.k, at.y + near[1] * at.k};
        sign = {place[0] - later, place[1] - later, 2 * later, 2 * later};
    };
    for (const auto& bar : bars(d)) {
        Points line;
        for (const Round& o : bar) line.push_back({o.x, o.y});
        along(line, false, told(Guide::Bar));
    }
    const level_layout::Level& l = *scene->layout;
    const auto placed = [&](const Piece& p, Points all) {
        for (auto& a : all) a = d.on(l, p, a[0], a[1]);
        return all;
    };
    for (const level_layout::Shape& o : l.shapes)
        if (o.style == o.Dashed && &l.pieces[o.piece] == d.of && holds(o.when)) along(placed(*d.of, board.of(o.points)), true, told(Guide::Dashes));
    for (const level_layout::Way& o : l.ways) {
        const Piece &p = l.pieces[o.piece], &q = l.pieces[o.to], *own = d.seat(p);
        if (level_plan::above(o.line) && (own || &q == d.of) && found(p) && found(q) && holds(o.when)) along(placed(own ? *own : p, board.of(o.points)), false, o.line == level_layout::Dots ? told(Guide::Dots) : scene->says(kOneWay));
    }
    if (!says) return;
    if (fixed) return void(note = {panel_of(*says), 0, 0, sign, kNoteStays, true});
    const float size = mark_size(at.k * d.k);
    note = {panel_of(*says), ((place[0] - at.x) / at.k - d.left) / d.k, ((place[1] - at.y) / at.k - d.top) / d.k, {(sign.x - place[0]) / size, (sign.y - place[1]) / size, sign.w / size, sign.h / size}, kNoteStays};
}

ImagePtr Page::panel_of(const std::string& text) const {
    const float most = panel().w - 32 * unit, edge = 3 * unit, corner = 14 * unit;
    float tall = std::max(kNoteTall, 1.5f * hud.source.least) * unit;
    Label l = label(text, tall, kBrown, kBrown, kTextLight);
    if (!l.image) return nullptr;
    Rect ink = solid(*l.image, 1);
    const float k = std::min(1.0f, (most - 2 * corner) / ink.w), pad = .3f * tall;
    Raster out((int)std::ceil(ink.w * k + 2 * corner + 2 * edge), (int)std::ceil(tall * k + 2 * pad));
    const float right = (float)out.w() - corner, low = (float)out.h() - corner;
    const Shape box{{{corner, right, right}, {corner, corner, low}}, {{corner, right, corner}, {corner, low, low}}};
    out.fill(out.mask(box, corner - 1), kBrown);
    out.fill(out.mask(box, corner - 1 - edge), kCream);
    out.image(*l.image, ((float)out.w() - ink.w * k) / 2 - ink.x * k, ((float)out.h() - (float)l.image->h * k) / 2, (float)l.image->w * k, (float)l.image->h * k);
    return out.take();
}

// over its sign, or under it where the map ends; always inside the map
void Page::draw_note(Canvas& c, float dt) {
    if (!note.panel) return;
    const Drawing& d = *picture();
    const Rect in = d.window.inset(8 * unit, 8 * unit);
    const float size = note.fixed ? 1 : mark_size(d.at.k * d.k), x = note.fixed ? 0 : d.at.x + d.at.k * (d.left + note.x * d.k), y = note.fixed ? 0 : d.at.y + d.at.k * (d.top + note.y * d.k);
    const Rect sign{x + note.sign.x * size, y + note.sign.y * size, note.sign.w * size, note.sign.h * size};
    note.left -= dt;
    if (note.left <= 0 || sign.cx() < in.x || sign.cx() > in.right() || sign.bottom() < in.y || sign.y > in.bottom()) {
        note = {};
        return;
    }
    if (!pointer) {
        Raster b(40, 24);
        b.fill(b.mask({{{3, 37, 20}, {0, 0, 20}}}, 2), kBrown);
        b.fill(b.mask({{{6, 34, 20}, {-3, -3, 14}}}, 2), kCream);
        pointer = b.take();
    }
    const float wide = (float)note.panel->w, high = (float)note.panel->h, tip = 18 * unit, lap = 4 * unit, gap = 4 * unit;
    const bool over = sign.y - gap - tip - high >= in.y;
    const float left = within(sign.cx() - wide / 2, in.x, in.right() - wide), top = over ? sign.y - gap - tip - high : std::min(sign.bottom() + gap + tip, in.bottom() - high);
    const Color tint = faded(note.left / kNoteFade);
    c.image(note.panel, {left, top, wide, high}, tint);
    const float px = within(sign.cx(), left + 30 * unit, left + wide - 30 * unit), py = over ? top + high + tip / 2 - lap : top - tip / 2 + lap;
    c.turned(pointer, px, py, tip * 40 / 24, tip, over ? 0 : 180, false, tint);
}

void Page::rest() {
    still = 0;
    sharp = sharp_before = {};
    sharp_asked.clear();
    sharp_share = 1;
    door_text.clear();
    lit_doors.clear();
    note = {};
}

void Page::step(float dt) {
    const Drawing& d = *picture();
    const auto on = [&](float& v, float whole, bool up = true) { v = std::clamp(v + (up ? dt : -dt) / whole, 0.0f, 1.0f); };
    on(gliding, kGlide), on(signs_share, kExchange), on(sharp_share, kExchange), on(control, kExchange, hud.controlled);
    if (!door_text.empty()) lit_doors.try_emplace(door_text, 0.0f);
    for (auto& [text, lit] : lit_doors) on(lit, kExchange, text == door_text);
    std::erase_if(lit_doors, [](const auto& d) { return d.second <= 0; });
    if (signs_share >= 1) signs_before = nullptr;
    if (sharp_share >= 1) sharp_before = {};
    const View usual = this->usual(d, dt);
    if (chosen) view = within_limits(d, view, below());
    shown = chosen ? view : usual;
    if (gliding < 1) {
        const float t = gliding * gliding * (3 - 2 * gliding);
        shown = {1 / lerp(1 / left_at.scale, 1 / shown.scale, t), lerp(left_at.x, shown.x, t), lerp(left_at.y, shown.y, t)};
    }
    const Fit at = fit(d, shown);
    constexpr float kSame = .01f;
    const bool same = at.k == drawn_at.k && std::fabs(at.x - drawn_at.x) < kSame && std::fabs(at.y - drawn_at.y) < kSame;
    still = same ? still + dt : 0;
    if (!same) drawn_at = at;
}

// the marks for another scale: those that stay where they are are not touched, the others come and go
void Page::lay_out(float scale, bool fading) {
    const Drawing& d = *picture();
    DrawingPtr next = large ? room : level;
    if (scale != 1) {
        next = std::make_shared<Drawing>(larger(d, scale));
        mark(*next);
    }
    fading = fading && signs && signs != next;
    for (auto* all : {&next->under, &next->over})
        for (Stamp& s : *all) s.fresh = fading;
    if (fading) {
        constexpr float kSame = .75f;
        const float grown = next->k / signs->k, size = next->mark / signs->mark;
        for (const auto& [was, now] : {std::pair{&signs->under, &next->under}, {&signs->over, &next->over}}) {
            for (Stamp& s : *was) s.fresh = true;
            for (Stamp& s : *now)
                for (Stamp& o : *was) {
                    if (!o.fresh || o.image != s.image || o.tint != s.tint || std::fabs(o.at.h * size - s.at.h) > kSame) continue;
                    const auto [x, y] = o.place();
                    if (std::hypot(x * grown + (o.at.cx() - x) * size - s.at.cx(), y * grown + (o.at.cy() - y) * size - s.at.cy()) > kSame) continue;
                    s.fresh = o.fresh = false;
                    break;
                }
        }
    }
    signs_before = fading ? signs : nullptr;
    signs_share = fading ? 0 : 1;
    signs = std::move(next);
    std::erase_if(words, [](const auto& w) { return w.second.use_count() == 1; });
}

void Page::sharpen() {
    const Drawing& d = *picture();
    if (shown.scale == 1) {
        if (sharp.image && sharp_share >= 1) {
            sharp_before = std::exchange(sharp, {});
            sharp_share = 0;
        }
        sharp_asked.clear();
        return;
    }
    if (still < kRest || sharp_share < 1 || d.of != subject()) return;
    const std::string ground = room_key, asked = ground + "/" + std::to_string(drawn_at.k) + "/" + std::to_string(drawn_at.x) + "/" + std::to_string(drawn_at.y);
    if (asked == sharp_asked) return;
    sharp_asked = asked;
    const Rect to = inner(d.window);
    const Rect seen = {((to.x - drawn_at.x) / drawn_at.k - d.left) / d.k, ((to.y - drawn_at.y) / drawn_at.k - d.top) / d.k, to.w / (drawn_at.k * d.k), to.h / (drawn_at.k * d.k)};
    const auto self = shared_from_this();
    hud.run(self, Shared::Zoom, [self, s = scene, d = room, at = drawn_at, storey = subject_storey(), seen_rooms = opened(), met = met(), ground, asked, seen]() -> std::function<void()> {
        return [self, ground, asked, now = Sharp{self->sharp_part(*s, *d, at, storey, seen_rooms, met), seen}] {
            if (asked != self->sharp_asked) return;
            if (ground != self->room_key) return self->sharp_asked.clear();
            self->sharp_before = std::exchange(self->sharp, now);
            self->sharp_share = 0;
        };
    });
}

// a sign as the map draws it, on a piece of ground of kSampleWide x kSampleTall
void Page::sample(Raster& out, int sign, float x, float y, float k) const {
    using enum Guide::Sign;
    const float mark = 1.15f * k / unit, tall = kDisc * mark * unit, line = k;
    const int colour = area(course);
    std::vector<Stamp> marks;
    const auto at = [&](float px, float py) { return std::array{x + px * k, y + py * k}; };
    const auto box = [&](float left, float top, float right, float bottom) { return Points{at(left, top), at(right, top), at(right, bottom), at(left, bottom)}; };
    const auto ground = [&](float left, float top, float right, float bottom) { level_plan::polygon(out, box(left, top, right, bottom), level_layout::kGround, colour, .8f * line); };
    const auto put = [&](const ImagePtr& b, float px, float py, float high, float turn = 0) {
        if (!b) return;
        const auto [cx, cy] = at(px, py);
        const float wide = high * b->w / b->h;
        marks.push_back({b, {cx - wide / 2, cy - high / 2, wide, high}, kWhite, turn});
    };
    if (sign == Letters) {
        ground(4, 46, 58, 92);
        ground(72, 4, 126, 50);
        put(disc("A", false), 31, 69, tall);
        put(disc("A", false), 99, 27, tall);
    } else if (sign == Bar || sign == Dashes || sign == Dots) {
        const float gap = sign == Bar ? 9 : 24;
        ground(4, 16, 65 - gap, 80);
        ground(65 + gap, 16, 126, 80);
        if (sign == Bar) {
            level_plan::polygon(out, box(56, 32, 74, 64), level_layout::kPathway, colour, .8f * line);
            level_plan::bar(out, box(61, 30, 69, 66), .8f * line);
        } else if (sign == Dashes) level_plan::dashes(out, box(42, 32, 88, 64), line);
        else level_plan::line(out, {at(25, 48), at(105, 48)}, level_layout::Dots, 0, colour, .8f * line);
    } else {
        if (sign == Spikes) level_plan::polygon(out, box(12, 8, 118, 88), level_plan::kSpikes, colour, .8f * line);
        else ground(12, 8, 118, 88);
        if (sign == Number) put(disc("3", false), 65, 48, tall);
        else if (sign == Unknown) put(disc("?", true), 65, 48, tall);
        else if (sign == Count) show_count(marks, at(65, 48)[0], at(65, 48)[1], mark, 5);
        else if (sign == Height)
            for (const int up : {1, -1}) {
                const float px = up > 0 ? 39 : 91, dot = 27 * mark * unit, high = .76f * dot;
                put(looking(icon(kSpot), Look::Dark), px, 48, kEdged * dot);
                put(icon(kSpot), px, 48, dot);
                put(chevron(), px, 48 - (float)up * .78f * dot / k, high, up > 0 ? 0 : 180);
            }
        else if (sign == Later) {
            put(looking(icon(kSpot), Look::Dark), 65, 48, kEdged * 34 * mark * unit);
            put(looking(icon(kSpot), Look::Pale), 65, 48, 34 * mark * unit);
        }
    }
    for (const Stamp& s : marks) out.turned(*s.image, s.at.cx(), s.at.cy(), s.at.w, s.at.h, s.turn, (float)(s.tint >> 24) / 255);
}

ImagePtr Page::explained() const {
    constexpr float kHead = 76, kSide = 24, kGap = 18, kLargest = 46, kSmallest = 20, kSampleMost = 1.1f;
    const std::vector<std::string>& all = hud.source.help;
    const Rect to = panel();
    Raster out((int)to.w, (int)to.h);
    const int n = (int)all.size() - 1;
    if (n < 1) return out.take();
    const auto broken = [&](const std::string& text, float high, float room) {
        const std::u32string s = wide(text);
        const Font& f = font(kTextLight, s);
        return wrap(f, s, high / f.height(1), room);
    };
    const auto cut = [](const std::vector<std::u32string>& lines, const std::string& text) {  // within a word
        for (size_t j = 1; j < lines.size(); j++)
            if (const char32_t c = lines[j - 1].back(); c < 0x3000 && c != U'-' && wide(text).find(lines[j - 1] + lines[j]) != std::u32string::npos) return true;
        return false;
    };
    // as many columns as give the largest letters and signs together
    int columns = 1;
    float high = 0, k = 0;
    for (int c = 1; c <= 2; c++) {
        const float row = (to.h - kHead * unit) / (float)((n + c - 1) / c) - kGap * unit, size = std::min(row / kSampleTall, kSampleMost * unit), room = to.w / (float)c - (2 * kSide + kGap) * unit - kSampleWide * size;
        float fits = kLargest * unit;
        const auto large = [&](const std::string& t) {
            const auto lines = broken(t, fits, room);
            return (float)lines.size() * fits > row || cut(lines, t);
        };
        while (fits > kSmallest * unit && std::any_of(all.begin() + 1, all.end(), large)) fits -= unit;
        if (fits * size > high * k) columns = c, high = fits, k = size;
    }
    const auto write = [&](const std::u32string& s, float tall, float x, float y) {
        const Label l = label(s, tall, kBrown, kBrown, kTextLight);
        if (l.image) out.image(*l.image, x - l.inset * l.image->h, y - l.image->h / 2.0f, (float)l.image->w, (float)l.image->h);
    };
    write(wide(all[0]), 60 * unit, kSide * unit, kHead / 2 * unit);
    const int rows = (n + columns - 1) / columns;
    const float row = (to.h - kHead * unit) / rows, room = to.w / columns - (2 * kSide + kGap) * unit - kSampleWide * k;
    for (int i = 0; i < n; i++) {
        const float x = to.w / columns * (i / rows) + kSide * unit, y = kHead * unit + row * (i % rows + .5f);
        sample(out, i + 1, x, y - kSampleTall * k / 2, k);
        const auto lines = broken(all[i + 1], high, room);
        for (size_t j = 0; j < lines.size(); j++) write(lines[j], high, x + kSampleWide * k + kGap * unit, y + ((float)j - ((float)lines.size() - 1) / 2) * high);
    }
    return out.take();
}

void Page::draw(Canvas& c, float dt) {
    c.image(back, {0, 0, (float)w, (float)h});
    for (const Stamp& n : name) paint(c, n);
    stand(dt);
    if (fade < 1) fade = std::min(1.0f, fade + dt / kStoreyFade);
    if (fade == 1) before = nullptr;
    size_t is = stamped;
    if (changes != hud.state.changes() || hud.touched != touched || healing != healed) {
        changes = hud.state.changes();
        touched = hud.touched;
        healed = healing;
        is = now();
    }
    if (const std::array now{(int)hud.large, hud.opened, hud.picked}; is != stamped || now != asked) {
        asked = now;
        plans();
    }
    if (viewed != picture()->of) {
        if (viewed && chosen) views[viewed] = view;
        else views.erase(viewed);
        viewed = picture()->of;
        reset();
        if (const auto v = views.find(viewed); v != views.end()) view = shown = v->second, chosen = true;
    }
    const float laid = signs && signs->k > 0 ? signs->apart : 1;
    if (is != stamped || room != stamped_room || level != stamped_level) {
        stamped = is;
        stamped_room = room;
        stamped_level = level;
        stamps.clear();
        layout();
        stamp_top();
        mark(*level);
        if (room && subject() && !strcmp(room->of->room, subject()->room)) mark(*room);  // the one that was left keeps its marks until the next is made
        lay_out(laid, false);
    } else if (!signs) lay_out(1, false);
    step(dt);
    if (const float off = shown.scale / laid; signs_share >= 1 && off != 1 && (still >= kRest || shown.scale == 1 || off > kAnew || off < 1 / kAnew)) lay_out(shown.scale, true);
    sharpen();
    for (const Stamp& s : stamps) paint(c, s);
    if (!hud.help) {
        guide = nullptr;
        const Rect to = panel();
        if (!large) {
            draw_drawing(c, *level, nullptr, dt);
            if (card.image) paint(c, card, {1, std::round(to.x), std::round(to.y)});
        }
        if (room) draw_drawing(c, *room, before.get(), dt);
    } else {
        if (!guide) guide = shown_only(explained());
        const Rect to = panel();
        c.image(guide, {to.x, to.y, (float)guide->w, (float)guide->h});
    }
    if (control > 0) {
        const float side = kRing * .375f;
        c.nine({frame(), side, side, side, side, {}}, box(kMargin, kBoardY, at.right() - kMargin, at.bottom() - kBoardY), unit, faded(control));
    }
    const auto button = [&](const Rect& to, const ImagePtr& b, bool down) {
        const float tall = to.h * (down ? .92f : 1);
        const auto put = [&](const ImagePtr& b, float high, float up) { c.image(b, {to.cx() - high * b->w / b->h / 2, to.cy() - high / 2 - up, high * b->w / b->h, high}); };
        put(icon(kFrame), tall, 0);
        put(b, .62f * tall, unit);
    };
    if (close.w > 0) button(close, closing(), hud.pressed == kClose);
    if (level_button.w > 0 && !hud.help) {
        button(level_button, returning(), hud.pressed == kLevel);
        draw_note(c, dt);
    }
    if (hud.source.corner != LevelHud::Corner::Drawn) return;
    draw_round(c, game, hud.pressed == kGame, true);
    draw_round(c, settings, hud.pressed == kSettings, false);
}

}  // namespace

struct LevelHud::Impl {
    Shared shared;
    std::shared_ptr<Page> page, next;
    int w = 0, h = 0;
    double sized = 0;
    bool away = true, usable = false;

    static void drop(std::shared_ptr<Page>& p) {
        if (p) p->gone = true;
        p = nullptr;
    }
    ~Impl() {
        drop(page);
        drop(next);
    }
    // the page, if the map is on it
    Page* map() const { return usable && !shared.help ? page.get() : nullptr; }
    // the same, if it shows one room large
    Page* room() const {
        Page* p = map();
        return p && p->is_large() ? p : nullptr;
    }
    void start(std::shared_ptr<Page>& p, const std::string& course) {
        const std::shared_ptr<Scene> known = page && page->course == course ? page->scene : nullptr;
        drop(p);
        p = std::make_shared<Page>(shared, course, w, h);
        p->begin(known);
    }
};

LevelRooms::LevelRooms(std::function<Names(const std::string&)> read, std::function<void(const std::string&, const Names&)> write) : read_(std::move(read)), write_(std::move(write)) {}

LevelRooms::~LevelRooms() = default;

bool LevelRooms::visited(const std::string& room) const { return names_.contains(room); }

void LevelRooms::look() {
    if (!own_) own_ = std::make_unique<State>();
    if (own_->poll()) look(*own_);
}

void LevelRooms::look(const State& now) {
    if (now.elsewhere()) {  // another game may be loaded there
        room_.clear();
        course_.clear();
        return;
    }
    const std::string room = now.map();
    if (room == room_) return;
    const uint32_t code = level::course_of(room.c_str());
    if (!code) return;
    room_ = room;
    if (const std::string course{(char)(code >> 8), (char)code}; course != course_) {
        course_ = course;
        names_ = now.flag(lm::visited(course)) ? read_(course) : Names{};
    }
    if (names_.insert(room).second) write_(course_, names_);
}

LevelHud::LevelHud(Source source) : impl_(new Impl) { impl_->shared.source = std::move(source); }

LevelHud::~LevelHud() = default;

bool LevelHud::ready(int w, int h) {
    Impl& i = *impl_;
    State& state = i.shared.state;
    const uint32_t code = level::course();
    const bool named = state.poll();
    if (w != i.w || h != i.h) {
        i.w = w;
        i.h = h;
        i.sized = seconds();
    }
    i.usable = false;
    i.shared.source.rooms->look(state);
    i.shared.work.take();
    if (state.elsewhere()) i.away = true;
    else if (state.placed()) i.away = false;
    if (i.away) {
        hide();
        if (i.page) i.page->leave();
        return false;
    }
    if (code && named) {
        const std::string course = {(char)(code >> 8), (char)code};
        const bool fits = i.page && i.page->w == w && i.page->h == h;
        if (!i.page || i.page->course != course) {
            i.drop(i.next);
            i.shared.opened = i.shared.picked = -1;
            i.start(i.page, course);
        } else if ((i.next ? i.next->w != w || i.next->h != h : !fits) && seconds() - i.sized > kSettle) {
            i.start(i.next, course);
        }
        i.page->update();
        if (i.next) i.next->update();
    }
    if (i.next && i.next->failed) i.drop(i.next);
    if (i.next && i.next->drawn() && i.next->shows()) {
        i.drop(i.page);
        i.page = std::move(i.next);
        i.next = nullptr;
    }
    i.usable = i.page && i.page->shows() && i.page->drawn();
    i.shared.help &= i.usable;
    return i.usable;
}

bool LevelHud::working() const { return impl_->shared.work.busy(); }

void LevelHud::spare() {
    for (const auto& p : {impl_->page, impl_->next})
        if (p) p->spare();
}

bool LevelHud::away() const { return impl_->away; }

bool LevelHud::drawn() const { return impl_->page && impl_->page->drawn(); }

bool LevelHud::held() const { return impl_->shared.pressed >= 0; }

LevelHud::Spots LevelHud::spots() const {
    const Page& p = *impl_->page;
    return {p.game, p.settings, p.free, p.unit};
}

void LevelHud::button(Canvas& canvas, const Rect& to, bool game, bool down) const { impl_->page->draw_round(canvas, to, down, game); }

bool LevelHud::loading() const { return !impl_->usable && !impl_->away && level::course() && impl_->page && impl_->page->busy(); }

void LevelHud::draw(Canvas& canvas, float dt) {
    canvas.begin((float)impl_->page->w, (float)impl_->page->h);
    impl_->page->draw(canvas, dt);
}

LevelHud::Hit LevelHud::press(float x, float y) {
    Shared& s = impl_->shared;
    drop();
    if (!impl_->usable) return Hit::None;
    Page& p = *impl_->page;
    p.leave_door();
    s.pressed_at = {x *= p.w, y *= p.h};
    for (int k = 0; k < 3; k++)
        if (p.filters[k].contains(x, y)) s.pressed = k;
    const bool game = p.game.contains(x, y), settings = p.settings.contains(x, y), close = p.close.contains(x, y);
    if (s.source.corner == Corner::Drawn && (game || settings)) s.pressed = game ? kGame : kSettings;
    if (close) s.pressed = kClose;
    if (p.level_button.contains(x, y)) s.pressed = kLevel;
    if (s.pressed < 0 && y >= kBoardY * p.unit) s.pressed = kMap;
    const bool others = game || settings || close;
    if (p.help.contains(x, y) || (s.help && !others)) s.pressed = kHelp;
    s.help &= !others;
    if (s.pressed == kMap) s.fingers = {s.pressed_at}, s.tap = true;
    return Hit::Map;
}

void LevelHud::fingers(const std::vector<Point>& all) {
    Shared& s = impl_->shared;
    if (s.pressed != kMap || !impl_->usable || all.empty()) return;
    Page& p = *impl_->page;
    std::vector<Point> now;
    for (const Point& o : all) now.push_back({o.x * p.w, o.y * p.h});
    struct Hand {
        float x = 0, y = 0, wide = 0;
    };
    const auto hand = [](const std::vector<Point>& all) {
        Hand h;
        const float n = (float)all.size();
        for (const Point& o : all) h.x += o.x / n, h.y += o.y / n;
        for (const Point& o : all) h.wide += std::hypot(o.x - h.x, o.y - h.y) / n;
        return h;
    };
    const bool other = now.size() != s.fingers.size();
    if (now.size() > 1) s.tap = false;
    if (s.tap && std::hypot(now[0].x - s.pressed_at.x, now[0].y - s.pressed_at.y) < kTap * p.unit) return;
    if (!other && !s.tap && p.is_large()) {
        const Hand from = hand(s.fingers), to = hand(now);
        if (from.wide > 1 && to.wide > 1) zoom(to.wide / from.wide, from.x / p.w, from.y / p.h);
        move(to.x - from.x, to.y - from.y);
    }
    s.tap = false;
    s.fingers = std::move(now);
}

LevelHud::Hit LevelHud::release(float x, float y) {
    Shared& s = impl_->shared;
    const int was = s.pressed;
    const bool tap = s.tap;
    drop();
    if (was < 0 || !impl_->usable) return Hit::None;
    Page& p = *impl_->page;
    x *= p.w;
    y *= p.h;
    if (was == kHelp) {
        if (!s.help && !p.help.contains(x, y)) return Hit::None;
        guide();
        return Hit::Map;
    }
    if (was == kMap) {
        if (!tap || std::hypot(x - s.pressed_at.x, y - s.pressed_at.y) >= kTap * p.unit) return Hit::None;
        p.tap(x, y);
        return Hit::Map;
    }
    if (!(was < 3 ? p.filters[was] : was == kGame ? p.game : was == kClose ? p.close : was == kLevel ? p.level_button : p.settings).contains(x, y)) return Hit::None;
    if (was == kGame) return Hit::Game;
    if (was == kSettings) return Hit::Settings;
    if (was == kClose) return Hit::Close;
    if (was == kLevel) {
        p.close_room();
        return Hit::Map;
    }
    s.shown[was] = !s.shown[was];
    return Hit::Map;
}

void LevelHud::drop() {
    Shared& s = impl_->shared;
    s.pressed = -1;
    s.tap = false;
    s.fingers.clear();
    s.touched++;
}

void LevelHud::zoom(float factor, float x, float y) {
    if (Page* p = impl_->room()) p->zoom(factor, std::array{x * p->w, y * p->h});
}

void LevelHud::zoom(float factor) {
    if (Page* p = impl_->room()) p->zoom(factor, std::nullopt);
}

void LevelHud::move(float dx, float dy) {
    if (Page* p = impl_->room()) p->move(dx, dy);
}

void LevelHud::turn_over() {
    Page* p = impl_->map();
    if (!p) return;
    if (p->is_large()) p->close_room();
    else p->open(impl_->shared.picked);
}

void LevelHud::centre() {
    Page* p = impl_->map();
    if (!p) return;
    if (!p->is_large()) impl_->shared.picked = -1;
    else if (p->elsewhere()) p->open(-1);
    else p->centre();
}

void LevelHud::next(int step) {
    Page* p = impl_->map();
    if (!p) return;
    if (p->is_large()) p->door(step);
    else p->pick(step);
}

void LevelHud::filter(int step) {
    if (Page* p = impl_->map()) p->filter(step);
}

void LevelHud::guide() {
    if (impl_->usable) impl_->shared.help = !impl_->shared.help;
}

bool LevelHud::back() { return std::exchange(impl_->shared.help, false); }

void LevelHud::closed() {
    Shared& s = impl_->shared;
    s.help = false;
    s.picked = -1;
    if (s.source.corner == Corner::Close || s.source.corner == Corner::None) s.opened = -1;
}

void LevelHud::hide() {
    impl_->shared.help = false;
    if (impl_->shared.pressed >= 0) drop();
    if (impl_->page) impl_->page->rest();
}

void LevelHud::controlled(bool on) { impl_->shared.controlled = on; }

void LevelHud::corner(Corner now) {
    if (std::exchange(impl_->shared.source.corner, now) != now) impl_->shared.touched++;
}

}  // namespace ui
