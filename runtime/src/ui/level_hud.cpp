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

constexpr int kHelp = 6;  // Shared::pressed on the button "?"; 0 to 2: a filter, 3: the game's menu, 4: the settings, 5: the map
constexpr float kLook = .25f, kSure = 2, kSettle = .3f, kLost = -1000, kMarioTall = 52, kStarTall = 34, kSaveTall = 28, kSignTall = 36, kPinTall = 46, kThingTall = 40, kExitTall = 28, kStoreyFade = .35f,
                kStoreyWait = .25f, kFaint = .5f, kFadeEdge = 60, kHidden = .35f, kSettled = .5f, kDisc = 40, kRound = 112, kHang = 130, kNameTall = 30, kLarger = 1.4f, kLargestScale = 14.3f, kPixels = 3000000;
constexpr uint32_t kBrown = 0x46301C, kCream = 0xF8EED2;
constexpr float kBeside = 120, kCovered = .25f, kLeastName = 18, kLeastPixels = 14, kTogether = .9f;
constexpr int kAnyStorey = -9;  // of a sign without a height
constexpr uint32_t kRim = 0xFFFAEB;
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
    // a job that still waits for the same `kind` of the same page is outdated: this one takes its place
    void run(const void* page, int kind, std::function<void()> job) {
        {
            std::lock_guard lock(mutex_);
            const auto old = std::find_if(jobs_.begin(), jobs_.end(), [&](const Job& o) { return o.page == page && o.kind == kind; });
            if (old != jobs_.end()) old->run = std::move(job);
            else jobs_.push_back({page, kind, std::move(job)});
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

bool uncoloured(const Mark& m) { return m.kind == lm::Spot || (m.kind == lm::Find && m.colour == 'S'); }

struct Scene {
    std::string course;
    std::shared_ptr<lm::Map> read = std::make_shared<lm::Map>();  // what the files say: every scene of this level has the same one
    lm::Map& map = *read;
    const level_layout::Level* layout = nullptr;
    std::vector<Room> rooms;
    std::vector<bool> laid;
    std::vector<std::shared_ptr<const Storeys>> storeys;
    std::vector<Way> ways;
    std::vector<std::vector<std::string>> names;
    std::map<std::string, size_t> asked;
    std::vector<bool> always;  // of these conditions: also true while everything is shown
    lm::AreaKind usual = lm::Floor;
    Art art;

    const Room* room(const std::string& name) const {
        for (const char* end : {"", "_A_PM", "_PM", "_A"})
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
    // a floor on a card is its heights and the ground drawn there
    bool holds(const Piece& p, float x, float y, float z) const {
        constexpr float kNear = 3;
        if (!p.holds(x, y, z)) return false;
        bool any = false;
        for (const level_layout::Shape& o : layout->shapes) {
            if (&layout->pieces[o.piece] != &p || o.style > o.Over) continue;
            any = true;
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
        return !any;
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
};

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
    float w = 0, h = 0, mark = 1, x = 0, y = 0;
    float k = 1, left = 0, top = 0;  // a point p of the page is at p * k + (left, top) here
    std::vector<Stamp> ground;
    Stamp rim, badge;  // badge: the number of the room, in the corner of the window
    std::vector<level_plan::Sprite> rooms;  // of each piece
    std::vector<int> standing;
    std::shared_ptr<const Dark> dark;
    std::array<ImagePtr, 4> edges;
    std::vector<Stamp> under, over;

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

enum class Look { Plain, Grey, Dark, Lit };

float slide(float at, float room) { return room <= 0 ? room / 2 : std::clamp(at, 0.0f, room); }

float within(float v, float least, float most) { return std::max(least, std::min(most, v)); }

struct Page;

struct Shared {
    LevelHud::Source source;
    State state;
    Work work;
    std::set<std::string> seen;
    std::string seen_of;
    bool shown[3] = {true, true, true}, large = false, help = false;
    int pressed = -1;
    unsigned touched = 0;

    enum Job { Load, Ground, Level, Rim, Near };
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
        for (auto* all : {&dark, &grey, &lit}) all->clear();
        numbers.clear();
        discs.clear();
        words.clear();
    }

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
    Rect game, settings, help, free;

private:
    using DrawingPtr = std::shared_ptr<Drawing>;

    std::shared_ptr<Scene> read() const;
    void follow(const std::string& map);
    bool astray();
    bool open(const Room& r) const;
    bool finished() const;
    void layout();
    void stand(float dt);
    void plans();
    using Flags = std::vector<bool>;
    // `was`: an earlier drawing of this page, whose rooms are taken over where nothing changed
    DrawingPtr overview(const Scene& s, const Piece* present, const Flags& seen, const Flags& met, const Drawing* was = nullptr) const;
    // `page`: has the rooms around this one, and this one itself until it is painted in its new size (`sharp`)
    DrawingPtr closer(const Scene& s, const Piece& of, int storey, bool large, const Flags& seen, const Flags& met, const Drawing* page = nullptr, bool sharp = true) const;
    bool there(const Scene& s, const Piece& p, const Flags& seen, const Flags& met) const {
        const Room* r = s.placed(p.room);
        return r && seen[r->index] && s.met(s.layout->papers[p.sheet], met);
    }
    void shapes(Raster& out, const Scene& s, const Drawing& d, const Flags& seen, const Flags& met, bool over) const;
    Stamp rim(const Scene& s, const Drawing& d, const Room& present, const Flags& seen, const Flags& met) const;
    std::set<const Piece*> beside(const Scene& s, const Piece& of) const;
    void show(DrawingPtr d, bool wanted);
    size_t now() const;
    std::string sign(char kind) const;
    std::string sign(const Room& r, const std::string& person) const;
    bool sought() const;
    bool healer(const std::string& person) const;
    bool heals(const Room& r) const;

    // the marks of a drawing; `under` lie below the people of the room
    void mark(Drawing& d) const;
    std::vector<Letter> mark_signs(Drawing& d) const;
    std::vector<Round> mark_spots(Drawing& d) const;
    void mark_things(Drawing& d, const std::vector<Round>& covers, const std::vector<std::vector<Round>>& bars) const;
    void step_aside(const Drawing& d, std::vector<Letter>& letters, const std::vector<Round>& spots, const std::vector<std::vector<Round>>& bars) const;
    void set_beside(const Drawing& d, std::vector<Marker>& marks, const std::vector<Round>& covers, const std::vector<std::vector<Round>>& bars) const;
    int floor_of(const Drawing& d, const Room& r, float x, float y, float z) const;
    void floor_sign(Drawing& d, const Marker& k) const;
    std::vector<std::vector<Round>> bars(const Drawing& d) const;
    void mark_names(Drawing& d) const;
    std::vector<Marker> crowd(const Drawing& d);
    void put(std::vector<Marker>& all, const ImagePtr& icon, float x, float y, float tall, Foot foot, int storey, float near = kHidden) const;
    void show(std::vector<Stamp>& to, const Marker& m) const;
    void show_count(std::vector<Stamp>& to, float x, float y, float mark, int n) const;
    void stamp_top();
    void paint(Canvas& c, const Stamp& s, float ox, float oy) const;
    void draw_drawing(Canvas& c, Drawing& d, const Drawing* before, float dt);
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
    bool known = false, off_map = false, healing = false, large = false, healed = false, asked = false;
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
    DrawingPtr stamped_level, stamped_room;
    std::vector<Person> stood;
    std::vector<Stamp> stamps, name;
    float ring_share = 1;  // of the height of the round frame, without its soft edge
    ImagePtr signs;
    mutable std::unordered_map<uint64_t, ImagePtr> dark, grey, lit;
    mutable std::map<int, ImagePtr> numbers;
    mutable std::map<std::pair<std::string, bool>, ImagePtr> discs;
    mutable ImagePtr triangle, height;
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
            return [self, s, back = shown_only(backdrop(s->art, from.folder, s->course, from.art.get(), self->at, self->w, self->h)), board = level_layout::place(*s->layout, to.w, to.h)] {
                self->back = back;
                self->board = board;
                self->enter(s);
            };
        });
}

void Page::enter(std::shared_ptr<Scene> s) {
    scene = std::move(s);
    standing = scene->standing();
    if (const ImagePtr ring = icon(kFrame)) ring_share = solid(*ring, 200).h / ring->h;
    if (hud.seen_of != course) {
        hud.seen_of = course;
        hud.seen = hud.state.flag(scene->map.visited) ? hud.source.seen(course) : std::set<std::string>{};
    }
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
    if (now && hud.seen.insert(now->map->id).second) hud.source.remember(course, hud.seen);
    stand(0);
    plans();
}

bool Page::astray() {
    const double now = seconds();
    if (now - looked < kLook) return off_map;
    looked = now;
    const bool off = here && here->known() && hud.state.placed() && !here->near(hud.state.x(), mario_z());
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

bool Page::open(const Room& r) const {
    return scene->laid[r.index] && (hud.source.all || hud.seen.count(r.map->id) || std::any_of(r.map->signs.begin(), r.map->signs.end(), [&](int f) { return hud.state.flag(f); }) || finished());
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
    settings = box(at.right() - kRound, kMargin + 10, kRound, kRound);
    game = box(at.right() - 2 * kRound, kMargin + 10, kRound, kRound);
    help = box(at.right() - 3 * kRound, kMargin + 10, kRound, kRound);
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
    plans();
}

void Page::plans() {
    const bool wanted = hud.large, needed = here && stands && (wanted || carded()) && !scene->bare(*stands);
    const Flags met = this->met();
    Flags seen;
    for (const Room& r : scene->rooms) seen.push_back(open(r));
    std::string k;
    for (const Flags* all : {&std::as_const(seen), &met})
        for (const bool b : *all) k += b ? '1' : '0';
    for (const int n : scene->standing()) k += "," + std::to_string(n);
    const std::string who = k + "/" + (here ? here->map->id : ""), key = needed ? who + (wanted ? "+" : "-") + std::to_string(stands - scene->layout->pieces.data()) + "/" + std::to_string(storey) : "";
    const auto self = shared_from_this();
    if (key != room_key) {
        room_key = key;
        if (!needed) large = false, room = before = nullptr;
        else {
            if (level && (!room || room->of != stands || large != wanted) && (!stands->drawn || level->rooms[stands - scene->layout->pieces.data()].image)) show(closer(*scene, *stands, storey, wanted, seen, met, level.get(), false), wanted);
            hud.run(self, Shared::Near, [self, s = scene, page = level, of = stands, storey = storey, wanted, seen, met, key]() -> std::function<void()> {
                return [self, key, wanted, d = self->closer(*s, *of, storey, wanted, seen, met, page ? page.get() : self->painted.get())] {
                    if (key == self->room_key) self->show(d, wanted);
                };
            });
        }
    }
    const bool other = k != level_key;
    if (!other && who == rim_key) return;
    level_key = k;
    rim_key = who;
    if (other) hud.run(self, Shared::Level, [self, s = scene, r = here, seen, met, k]() -> std::function<void()> {
            self->painted = self->overview(*s, r ? &s->first(*r) : nullptr, seen, met, self->painted.get());
            return [self, d = self->painted, k] {
                if (k == self->level_key) self->level = d;
            };
        });
    else hud.run(self, Shared::Rim, [self, s = scene, r = here, seen, met, who]() -> std::function<void()> {
            return [self, who, rim = r && self->painted ? self->rim(*s, *self->painted, *r, seen, met) : Stamp{}] {
                if (who == self->rim_key && self->level) self->level->rim = rim;
            };
        });
}

// the drawing of Mario's room; over the one before it, where that showed the same room
void Page::show(DrawingPtr d, bool wanted) {
    const bool same = room && large == wanted && here && Scene::is(room->of->room, *here);
    before = same ? room : nullptr;
    fade = before ? 0 : 1;
    if (!same || room->of != d->of) mx = kLost;
    large = wanted;
    room = std::move(d);
}

Page::DrawingPtr Page::overview(const Scene& s, const Piece* present, const Flags& seen, const Flags& met, const Drawing* was) const {
    const level_layout::Level& l = *s.layout;
    const int colour = area(course);
    const Room* own = present ? s.placed(present->room) : nullptr;
    auto d = std::make_shared<Drawing>();
    d->board = board;
    d->window = panel();
    d->w = std::floor(d->window.w);
    d->h = std::floor(d->window.h);
    d->standing = s.standing();
    Raster out((int)d->w, (int)d->h);
    const auto paper = [&](const Rect& r, uint32_t fill, float edge) { level_plan::polygon(out, {{r.x, r.y}, {r.right(), r.y}, {r.right(), r.bottom()}, {r.x, r.bottom()}}, fill, colour, edge); };
    const auto used = [&](int sheet) { return std::any_of(l.pieces.begin(), l.pieces.end(), [&](const Piece& p) { return p.sheet == sheet && there(s, p, seen, met); }); };
    for (int i = 0; i < (int)board.sheets.size(); i++) {
        if (!used(i)) continue;
        if (i) paper(board.sheets[i].paper, level_layout::kPaper, unit);
        for (const level_layout::Shape& o : l.shapes)
            if (o.style == o.Sea && l.pieces[o.piece].sheet == i && s.met(o.when, met)) paper(i ? board.sheets[i].paper : Rect{0, 0, d->w, d->h}, o.fill, i ? unit : 0);
    }
    shapes(out, s, *d, seen, met, false);
    for (size_t i = 0; i < l.pieces.size(); i++) {
        const Piece& p = l.pieces[i];
        level_plan::Sprite& b = d->rooms.emplace_back();
        if (!p.drawn || !there(s, p, seen, met)) continue;
        const Room& r = *s.placed(p.room);
        if (was && was->rooms[i].image && was->standing[r.index] == r.standing) b = was->rooms[i];
        else b = level_plan::lay(r, p, board.places[i], out.w(), out.h(), colour, s.usual, .8f * unit);
        if (b.image) out.image(*b.image, (float)b.x, (float)b.y, (float)b.image->w, (float)b.image->h);
    }
    shapes(out, s, *d, seen, met, true);
    if (carded()) paper(board.card, level_layout::kPaper, unit);
    d->dark = std::make_shared<Dark>(out);
    d->ground.push_back({shown_only(out.take()), {0, 0, d->w, d->h}});
    if (own) d->rim = rim(s, *d, *own, seen, met);
    return d;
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
        if (o.style == o.Dashed) level_plan::dashes(out, all, unit);
        else level_plan::polygon(out, all, o.fill, colour, o.edge ? .8f * unit : 0);
    }
    for (const level_layout::Way& o : l.ways) {
        const Piece &p = l.pieces[o.piece], &q = l.pieces[o.to], *own = d.of ? d.seat(p) : nullptr;  // a piece of a room shows the ways of its others too
        const Piece& on = own ? *own : p;
        if (level_plan::above(o.line) == over && (here(on) || here(q)) && there(s, p, seen, met) && there(s, q, seen, met) && s.met(o.when, met))
            level_plan::line(out, placed(on, d.board.of(o.points)), o.line, o.wide * d.board.places[&on - l.pieces.data()].scale, colour, .8f * unit);
    }
    for (const level_layout::Shape& o : l.shapes)
        if (over && o.style == o.Bar && shown(o)) level_plan::bar(out, placed(l.pieces[o.piece], d.board.of(o.points)), .8f * unit);
}

Stamp Page::rim(const Scene& s, const Drawing& d, const Room& present, const Flags& seen, const Flags& met) const {
    const float wide = 3.2f * unit;
    const int pad = (int)std::ceil(wide) + 1;
    const auto& all = s.layout->pieces;
    const auto own = [&](size_t i) { return Scene::is(all[i].room, present); };
    const auto here = [&](size_t i) { return (bool)d.rooms[i].image; };
    int left = (int)d.w, top = (int)d.h, right = 0, bottom = 0;
    for (size_t i = 0; i < all.size(); i++) {
        if (!here(i) || !own(i)) continue;
        const level_plan::Sprite& b = d.rooms[i];
        left = std::min(left, std::max(0, b.x - pad)), top = std::min(top, std::max(0, b.y - pad));
        right = std::max(right, std::min((int)d.w, b.x + b.image->w + pad)), bottom = std::max(bottom, std::min((int)d.h, b.y + b.image->h + pad));
    }
    if (left >= right || top >= bottom) return {};
    level_plan::Rim out(left, top, right - left, bottom - top);
    for (size_t i = 0; i < all.size(); i++) {
        if (!here(i)) continue;
        if (own(i)) out.around(d.rooms[i], wide);
        out.under(d.rooms[i]);
    }
    Drawing part;
    part.board = level_layout::moved(d.board, 1, (float)-left, (float)-top);
    Raster over(right - left, bottom - top);
    shapes(over, s, part, seen, met, true);
    out.under({over.take(), left, top});
    return {shown_only(out.take(kRim)), {(float)left, (float)top, (float)(right - left), (float)(bottom - top)}};
}

// the rooms one walks into from here: a way of the page leads there, or both ends lie side by side
std::set<const Piece*> Page::beside(const Scene& s, const Piece& of) const {
    const level_layout::Level& l = *s.layout;
    std::set<const Piece*> out;
    const auto add = [&](const Piece& a, const Piece& b) {
        for (const auto& [p, q] : {std::pair{&a, &b}, {&b, &a}})
            if (!strcmp(p->room, of.room) && strcmp(q->room, of.room) && p->sheet == of.sheet && q->sheet == of.sheet) out.insert(q);
    };
    for (const level_layout::Way& w : l.ways) add(l.pieces[w.piece], l.pieces[w.to]);
    for (const Way& w : s.ways) {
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
    if (of.whole()) d->storeys = s.storeys[r.index];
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
    d->mark = std::clamp(std::sqrt(k), 1.0f, 1.45f);  // grows less than the room, so marks that touch on the page come apart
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
        for (const Piece* p : beside(s, of)) enlarged(*p, .3f);
    if (!sharp && of.drawn) enlarged(of, 1);
    else {
        Raster out((int)d->w, (int)d->h);
        shapes(out, s, *d, seen, met, false);
        if (of.drawn)
            if (const level_plan::Sprite b = level_plan::lay(r, of, d->board.places[index], out.w(), out.h(), colour, s.usual, .8f * unit, &s.of(r), storey); b.image)
                out.image(*b.image, (float)b.x, (float)b.y, (float)b.image->w, (float)b.image->h);
        shapes(out, s, *d, seen, met, true);
        if (const Rect in = solid(out, 1); in.w > 0) d->ground.push_back({shown_only(out.cut((int)in.x, (int)in.y, (int)in.w, (int)in.h)), in});
    }
    if (d->w > d->window.w + 1 || d->h > d->window.h + 1) d->edges = level_plan::edges(plain((int)d->window.w, (int)d->window.h), 0, 0, d->window.w, d->window.h, kFadeEdge * unit);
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
    size_t k = hud.pressed + 2;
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

std::string Page::sign(const Room& r, const std::string& person) const {
    const auto& all = r.map->people;
    for (auto p = all.rbegin(); p != all.rend(); ++p)
        if (p->name == person && hud.state.holds(p->when)) return sign(p->kind);
    return "";
}

bool Page::sought() const {  // somebody of Mario's room is on the page
    for (int i = 0; i < hud.state.people(); i++)
        if (hud.state.person_at(i, 1) > kLost && !sign(*here, hud.state.person(i)).empty()) return true;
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
    ImagePtr& made = (look == Look::Dark ? dark : look == Look::Lit ? lit : grey)[b->id];
    if (!made) made = shaded(b, look == Look::Dark ? kDark : look == Look::Lit ? kLit : kGrey);
    return made;
}

// marks of one kind that would hide each other become one with their number
void Page::put(std::vector<Marker>& all, const ImagePtr& icon, float x, float y, float tall, Foot foot, int storey, float near) const {
    if (!icon) return;
    if (foot == Foot::Pin) {
        x -= .1f * tall * icon->w / icon->h;
        y -= .45f * tall;
    }
    const auto k = std::find_if(all.begin(), all.end(), [&](const Marker& o) { return o.icon == icon && (o.storey == storey || o.storey == kAnyStorey || storey == kAnyStorey) && std::hypot(o.first_x - x, o.first_y - y) < near * tall; });
    if (k == all.end()) {
        Marker m;
        m.icon = icon;
        m.x = m.first_x = x;
        m.y = m.first_y = y;
        m.tall = tall;
        m.storey = storey;
        all.push_back(m);
        return;
    }
    k->n++;
    k->x += (x - k->x) / k->n;
    k->y += (y - k->y) / k->n;
}

void Page::show(std::vector<Stamp>& to, const Marker& m) const {
    const auto put = [&](const ImagePtr& b, float x, float y, float tall, float strength) {
        if (b) to.push_back({b, {x - tall * b->w / b->h / 2, y - tall / 2, tall * b->w / b->h, tall}, faded(strength)});
    };
    if (m.rimmed) put(looking(m.icon, Look::Dark), m.x, m.y, 1.22f * m.tall, m.strength * m.strength);
    put(looking(m.icon, m.lit ? Look::Lit : Look::Plain), m.x, m.y, m.tall, m.strength);
    if (m.n < 2) return;
    ImagePtr& number = numbers[m.n];
    if (!number) number = label(std::to_string(m.n), 34 * unit, 0xFFFFFF, 0).image;
    put(number, m.x + .38f * m.tall, m.y + .32f * m.tall, .6f * m.tall, m.strength);
}

void Page::show_count(std::vector<Stamp>& to, float x, float y, float mark, int n) const {
    Marker k;
    k.icon = icon(kSpot);
    k.x = x;
    k.y = y;
    k.tall = 38 * mark * unit;
    k.rimmed = true;
    show(to, k);
    const ImagePtr b = word({std::to_string(n)}, 28 * mark * unit);
    if (!b) return;
    const Rect ink = solid(*b, 128);
    to.push_back({b, {x - ink.cx(), y - ink.cy(), (float)b->w, (float)b->h}});
}

void Page::mark(Drawing& d) const {
    d.under.clear();
    d.over.clear();
    const auto shut = bars(d);
    std::vector<Letter> letters = mark_signs(d);
    std::vector<Round> covers = mark_spots(d);
    step_aside(d, letters, covers, shut);
    for (const Letter& o : letters)
        for (const Stamp& s : o.stamps) covers.push_back(round(s.at));
    mark_things(d, covers, shut);
    for (const bool arrows : {true, false})
        for (const Letter& o : letters)
            for (size_t i = 0; i < o.stamps.size(); i++)
                if (arrows == (i || o.exit)) d.over.push_back(o.stamps[i]);
    mark_names(d);
}

std::vector<std::vector<Round>> Page::bars(const Drawing& d) const {
    std::vector<std::vector<Round>> out;
    for (const level_layout::Shape& o : scene->layout->shapes) {
        const Piece* p = o.style == o.Bar ? d.seat(scene->layout->pieces[o.piece]) : nullptr;
        if (!p || (d.of && scene->layout->pieces[o.piece].detail()) || !found(scene->layout->pieces[o.piece]) || !holds(o.when)) continue;
        const Points all = d.board.of(o.points);
        float longest = -1;
        std::array<float, 2> from{}, to{};
        for (const auto& a : all)
            for (const auto& b : all)
                if (const float far = std::hypot(a[0] - b[0], a[1] - b[1]); far > longest) longest = far, from = a, to = b;
        from = d.on(*scene->layout, *p, from[0], from[1]), to = d.on(*scene->layout, *p, to[0], to[1]);
        const float r = 5 * unit;
        const int n = 1 + (int)(std::hypot(to[0] - from[0], to[1] - from[1]) / r);
        auto& bar = out.emplace_back();
        for (int i = 0; i <= n; i++) bar.push_back({from[0] + (to[0] - from[0]) * (float)i / (float)n, from[1] + (to[1] - from[1]) * (float)i / (float)n, r});
    }
    return out;
}

// letters, numbers, question marks and the arrows out of the level
std::vector<Letter> Page::mark_signs(Drawing& d) const {
    const level_layout::Level& l = *scene->layout;
    const float tall = kDisc * d.mark * unit;
    std::vector<Rect> discs;
    std::vector<Letter> out;
    const auto put = [&](const std::string& text, float x, float y) -> Letter* {
        x = within(x, tall / 2, d.w - tall / 2);
        y = within(y, tall / 2, d.h - tall / 2);
        const Rect to{x - tall / 2, y - tall / 2, tall, tall};
        const bool lost = text == "?";
        if (lost && std::any_of(discs.begin(), discs.end(), [&](const Rect& o) { return std::hypot(o.cx() - x, o.cy() - y) < .8f * tall; })) return nullptr;
        discs.push_back(to);
        const ImagePtr b = disc(text, lost);
        return &out.emplace_back(Letter{{{b, {x - tall * b->w / b->h / 2, to.y, tall * b->w / b->h, tall}}}});
    };
    const auto shown = [&](const level_layout::Sign& s) { return holds(s.when) && found(l.pieces[s.piece]); };
    std::set<std::string> marked;
    for (const level_layout::Sign& s : l.signs) {
        const Piece* seat = d.seat(l.pieces[s.piece]);
        if (!seat || !shown(s) || (d.of && ((s.number() && !*s.exit) || marked.count(s.text + std::string(s.exit))))) continue;
        const Piece& p = *seat;
        bool there = s.number() && (!*s.exit || found(scene->first(*scene->placed(l.order[atoi(s.text) - 1]))));
        for (const level_layout::Sign& o : l.signs) there |= !s.number() && !strcmp(o.text, s.text) && o.end != s.end && shown(o);
        const auto at = on(d, p, s.at);
        Letter* letter = put(there ? s.text : "?", at[0], at[1]);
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
            if (!open(to)) put("?", at[0], at[1]);
            else if (const std::string number = numbered(to); d.of && !number.empty() && &to != &r) put(number, at[0], at[1]);
        }
    d.badge = {};
    if (const std::string own = d.of ? numbered(*scene->placed(d.of->room)) : ""; !own.empty()) {
        const ImagePtr b = disc(own, false);
        const float wide = tall * b->w / b->h;
        d.badge = {b, {36 * unit - wide / 2, 36 * unit - tall / 2, wide, tall}};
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
        }
    return out;
}

// where the letters are larger than designed, one that would hide a bar, a spot or another letter moves over with its arrow, at most by its own size
void Page::step_aside(const Drawing& d, std::vector<Letter>& letters, const std::vector<Round>& spots, const std::vector<std::vector<Round>>& bars) const {
    for (Letter& own : letters) {
        const Rect was = own.stamps[0].at;
        const auto hides = [&](float x, float y) {
            std::vector<Round> here;
            for (const Stamp& s : own.stamps) here.push_back(round({s.at.x + x, s.at.y + y, s.at.w, s.at.h}));
            float sum = 0;
            for (const auto& bar : bars) sum += crossed(bar, here);
            const auto add = [&](const Round& o, float most) {
                if (std::hypot(o.x - here[0].x, o.y - here[0].y) > o.r + 3 * here[0].r) return;
                if (const float part = hidden(o, here); part > most) sum += part;
            };
            for (const Round& o : spots) add(o, .22f);
            for (const Letter& o : letters)
                if (&o != &own)
                    for (const Stamp& s : o.stamps) add(round(s.at), .28f);
            return sum;
        };
        float least = hides(0, 0), x = 0, y = 0;
        for (int step = 1; step <= 10 && least > 0; step++)
            for (int way = 0; way < 16; way++) {
                const float a = (float)way * 3.14159265f / 8, far = .1f * (float)step * was.h, to = far * std::sin(a), down = -far * std::cos(a);
                if (was.x + to < 0 || was.y + down < 0 || was.right() + to > d.w || was.bottom() + down > d.h) continue;
                if (const float worth = hides(to, down); worth < least - .1f || (!worth && least > 0)) least = worth, x = to, y = down;
            }
        for (Stamp& s : own.stamps) s.at.x += x, s.at.y += y;
    }
}

int Page::floor_of(const Drawing& d, const Room& r, float x, float y, float z) const { return d.storeys ? d.storeys->floor(part, d.storeys->part(x, y, z)) : scene->of(r).storey(x, y, z, 0, 0); }

// on a card or in the large view: a chevron over what is on a floor above Mario's, under what is on one below
void Page::floor_sign(Drawing& d, const Marker& k) const {
    if (k.storey == kAnyStorey || !k.storey || !d.storeys) return;
    const float wide = std::min(std::max(.76f * k.tall, 12 * unit), 18 * d.mark * unit), up = (float)k.storey;
    d.over.push_back({chevron(), {k.x - wide / 2, k.y - up * (k.rimmed ? .78f : .62f) * k.tall - wide / 2, wide, wide}, kWhite, up > 0 ? 0.0f : 180.0f});
}

// white spots stand at their places; only those that cover each other are one number, in their middle
std::vector<Round> Page::mark_spots(Drawing& d) const {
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
        b.icon = icon(kSpot);
        b.x = x;
        b.y = y;
        b.tall = board.sheets[p.sheet].dot * d.mark / 1.22f;
        b.strength = is == Left::Now ? 1 : kFaint;
        b.storey = floor_of(d, r, m.at[0], m.at[1], m.at[2]);
        b.rimmed = true;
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
    const float round = 1.22f * 38 * d.mark * unit;
    const auto size = [&](const Heap& h) { return h.spots.size() > 1 ? round : 1.22f * h.spots[0].tall; };
    for (size_t i = 0; i < heaps.size(); i++)
        for (size_t k = 0; k < i; k++) {
            Heap &a = heaps[i], &b = heaps[k];
            if (std::hypot(a.x() - b.x(), a.y() - b.y()) >= (a.spots.size() + b.spots.size() > 2 ? .4f : .29f) * (size(a) + size(b))) continue;
            b.left = std::min(a.left, b.left), b.right = std::max(a.right, b.right), b.top = std::min(a.top, b.top), b.bottom = std::max(a.bottom, b.bottom);
            b.spots.insert(b.spots.end(), a.spots.begin(), a.spots.end());
            heaps.erase(heaps.begin() + (long)i);
            i = k = -1ul;  // the new one may cover others: from the start
            break;
        }
    std::vector<Round> covers;
    const auto cover = [&](float x, float y, float wide) { covers.push_back({x, y, .46f * wide}); };
    const auto number = [&](float x, float y, int n) {
        show_count(d.over, x, y, d.mark, n);
        cover(x, y, round);
    };
    for (const Heap& h : heaps) {
        if (h.spots.size() > 1) continue;
        const Marker& k = h.spots[0];
        show(d.over, k);
        cover(k.x, k.y, 1.22f * k.tall);
        floor_sign(d, k);
    }
    for (const Heap& h : heaps)
        if (h.spots.size() > 1) number(h.x(), h.y(), (int)h.spots.size());
    for (const auto& [n, sum] : sums)
        if (sum) {
            const auto at = on(d, *d.seat(l.pieces[n->piece]), n->at);
            number(std::clamp(at[0], round / 2, d.w - round / 2), std::clamp(at[1], round / 2, d.h - round / 2), sum);
        }
    return covers;
}

// letters, numbers, spots, bars and people stay where they are; what they or each other would hide goes to the nearest free place beside its own
void Page::set_beside(const Drawing& d, std::vector<Marker>& marks, const std::vector<Round>& covers, const std::vector<std::vector<Round>>& bars) const {
    std::vector<Round> all = covers;
    for (const auto& bar : bars) all.insert(all.end(), bar.begin(), bar.end());
    const size_t fixed = all.size();
    for (Marker& m : marks) {
        const float wide = m.tall * m.icon->w / m.icon->h;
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
            for (const auto& bar : bars) most = std::max(most, crossed(bar, {at}));
            return most;
        };
        float least = m.stays ? 0 : lost(own);
        if (least > kCovered)
            for (int step = 2; step <= 6 && least > .05f; step++)
                for (int way = 0; way < 16; way++) {
                    const float a = (float)way * 3.14159265f / 8, far = .28f * (float)step * m.tall, x = own.x + far * std::sin(a), y = own.y - far * std::cos(a);
                    if (x < wide / 2 || y < m.tall / 2 || x > d.w - wide / 2 || y > d.h - m.tall / 2) continue;
                    if (const float worth = lost({x, y, own.r}); worth < least - .04f) least = worth, m.x = x, m.y = y;
                }
        all.push_back({m.x, m.y, own.r});
    }
}

// everything else the game has at a place
void Page::mark_things(Drawing& d, const std::vector<Round>& covers, const std::vector<std::vector<Round>>& bars) const {
    const level_layout::Level& l = *scene->layout;
    const State& now = hud.state;
    const bool all = hud.source.all;
    const float u = d.mark * unit;
    std::vector<Marker> marks;
    const auto star_at = [&](float x, float y, char colour, bool got, float strength) {
        Marker k;
        k.icon = star(colour, got);
        k.x = x;
        k.y = y;
        k.tall = kStarTall * u;
        k.strength = strength;
        k.storey = kAnyStorey;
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
            const auto add = [&](const ImagePtr& b, float tall, Foot foot, bool is) {
                if (is) put(marks, b, x, y, tall * u, foot, storey);
            };
            if (m.kind == lm::Star) {
                const level_layout::Change* c = change(m.flag);
                if (c && !holds(c->when)) continue;
                if (got ? there : all && this->left(m) != Left::None) star_at(x, y, m.colour, got, there ? 1 : kFaint);
            } else if (m.kind == lm::Save) {
                add(icon(kSave), kSaveTall, Foot::Middle, there);
                if (there) marks.back().rimmed = marks.back().lit = true;
            } else if (m.kind == lm::Thing) add(icon(kUnknown), kThingTall, Foot::Pin, left && all && hud.shown[2]);
            else if (m.kind == lm::Bonus) add(icon(kBonus), kThingTall, Foot::Pin, left);
            else if (m.kind == lm::Hiding) add(icon(level_art::icon(m.colour)), kPinTall, Foot::Pin, there && all && hud.shown[0]);
            else if (m.kind == lm::Standing && &r != here) {
                const size_t n = marks.size();
                add(icon(sign(m.colour)), kPinTall, Foot::Pin, there && hud.shown[0]);
                if (marks.size() > n) marks.back().stays = true;
            }
            else if (m.kind == lm::Site) add(icon(sign(m.colour)), kSignTall, Foot::Middle, there);
            else if (m.kind == lm::Find && left && all && hud.shown[2]) put(marks, icon(sign(m.colour)), x, y, kSignTall * u, Foot::Middle, storey, kTogether);
            else if (m.kind == lm::Door) add(icon(sign(m.colour)), kSignTall, Foot::Middle, there);
        }
        for (const lm::Healing& h : r.map->healing) {
            if (h.at[1] <= kNowhere || !now.holds(h.when) || (&r == here && !h.person.empty())) continue;
            const Piece &own = scene->piece(r, h.at[0], h.at[1], h.at[2]), *seat = d.seat(own);
            if (!seat || !found(own)) continue;
            const Piece& p = *seat;
            const auto [x, y] = on(d, p, h.at);
            put(marks, icon(kHeart), x, y, kSignTall * u, Foot::Middle, floor_of(d, r, h.at[0], h.at[1], h.at[2]));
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
            put(marks, icon(save ? kSave : heart ? kHeart : sign(i.kind)), x, y, (save ? kSaveTall : kSignTall) * u, Foot::Middle, kAnyStorey);
            if ((save || heart) && !marks.empty()) marks.back().rimmed = true, marks.back().lit = save;
            continue;
        }
        for (const Room& r : scene->rooms)
            for (const Mark& m : r.map->marks)
                if (m.kind == lm::Star && m.colour == i.colour && (all || now.flag(m.flag))) star_at(x, y, m.colour, now.flag(m.flag), 1);
    }
    set_beside(d, marks, covers, bars);
    for (const Marker& k : marks) {
        show(d.under, k);
        floor_sign(d, k);
    }
}

// names and storeys last: a name grows smaller or breaks where a mark, another name or the edge of its paper is
void Page::mark_names(Drawing& d) const {
    const level_layout::Level& l = *scene->layout;
    std::vector<Rect> taken, cards;
    for (const auto* all : {&d.under, &d.over})
        for (const Stamp& s : *all) taken.push_back(s.at);
    if (d.badge.image && !d.edges[0]) taken.push_back(d.badge.at);
    if (!d.of) cards.push_back(d.board.card);
    for (size_t i = 1; i < d.board.sheets.size() && !d.of; i++)
        if (holds(l.papers[i])) cards.push_back(d.board.sheets[i].paper);
    const Dark* page_dark = (d.of && level ? *level : d).dark.get();
    // the largest way to write it near (x, y) that is clear of everything else
    const auto write = [&](const Piece& p, float x, float y, float most, const std::vector<std::vector<std::string>>& ways, float tall, uint32_t fill, bool needed) {
        const Rect page{0, 0, d.w, d.h}, edge = (d.of || !p.sheet ? page : board.sheets[p.sheet].paper).inset(5 * unit, 3 * unit);
        const float room = most > 0 ? std::min(edge.w, most * d.board.places[&p - l.pieces.data()].scale) : edge.w, smallest = std::max(kLeastName * unit, (float)kLeastPixels);
        ImagePtr best;
        Rect to;
        float least = level_plan::kMost;
        const auto attempt = [&](float size, std::initializer_list<float> downs, std::initializer_list<float> asides) {
            for (const auto& way : ways) {
                const ImagePtr b = word(way, size, fill);
                if (!b) continue;
                for (const float down : downs)
                    for (const float aside : asides) {
                        const Rect at{std::clamp(x + aside * b->w - b->w / 2.0f, edge.x, std::max(edge.x, edge.right() - b->w)), std::clamp(y + down * b->h - b->h / 2.0f, edge.y, std::max(edge.y, edge.bottom() - b->h)), (float)b->w, (float)b->h};
                        float worth = 1e3f * (std::max(0.0f, b->w - room) + std::max(0.0f, b->h - edge.h));
                        const Rect ink = at.inset(0, .12f * b->h);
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
    const auto stand = [&](const ImagePtr& b, float x, float y, float z, float tall, Foot foot) {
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
        put(people, b, at[0], at[1], tall * u, foot, time - who.since < kSettled ? (int)stood.size() + 100 : 0);
    };
    const auto heal = [&](float x, float y, float z) {
        healing = true;
        const size_t n = people.size();
        stand(icon(kHeart), x, y, z, kSignTall, Foot::Middle);
        if (people.size() > n) people.back().rimmed = true;
    };
    for (int i = 0; i < now.people(); i++) {
        const std::string who = now.person(i);
        float x = now.person_at(i, 0), y = now.person_at(i, 1), z = now.person_at(i, 2);
        if (here->map->side && y > kLost) {
            z = -y;
            y = 0;
        }
        if (hud.shown[0]) stand(icon(sign(*here, who)), x, y, z, kPinTall, Foot::Pin);
        if (healer(who)) heal(x, y, z);
    }
    for (const Mark& m : here->map->marks)
        if (hud.shown[0] && m.kind == lm::Standing && now.holds(m.when)) stand(icon(sign(m.colour)), m.at[0], m.at[1], m.at[2], kPinTall, Foot::Pin);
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

void Page::paint(Canvas& c, const Stamp& s, float ox, float oy) const {
    if (s.turn != 0) c.turned(s.image, ox + s.at.cx(), oy + s.at.cy(), s.at.w, s.at.h, s.turn, false, s.tint);
    else c.image(s.image, {ox + s.at.x, oy + s.at.y, s.at.w, s.at.h}, s.tint);
}

void Page::draw_drawing(Canvas& c, Drawing& d, const Drawing* before, float dt) {
    const bool inside = here && stands && hud.state.placed() && (!d.of || Scene::is(d.of->room, *here));
    float ox = d.window.x, oy = d.window.y, x = 0, y = 0;
    if (inside) {
        const Piece& p = d.of ? *d.of : *stands;
        const Rect& in = p.in;
        const bool cut = in.w > 0;
        const auto at = on(d, p, std::array{cut ? within(hud.state.x(), in.x, in.right()) : hud.state.x(), mario_y(), cut ? within(mario_z(), in.y, in.bottom()) : mario_z()});
        x = at[0];
        y = at[1];
    }
    if (d.of) {
        if (inside) {
            x = within(x, 0, d.w);
            y = within(y, 0, d.h);
            const float k = mx == kLost ? 1 : std::min(1.0f, dt * 12);
            x = mx = mx == kLost ? x : lerp(mx, x, k);
            y = mz = k == 1 ? y : lerp(mz, y, k);
        }
        ox -= slide((inside ? x : d.w / 2) - d.window.w / 2, d.w - d.window.w);
        oy -= slide((inside ? y : d.h / 2) - d.window.h * .55f, d.h - d.window.h);
        c.push_clip(d.window);
    }
    d.x = ox;
    d.y = oy;
    const bool still = before && before->of == d.of && before->w == d.w && before->h == d.h;
    for (size_t i = 0; before && i < before->ground.size(); i++) paint(c, before->ground[i], still ? ox : before->x, still ? oy : before->y);
    for (Stamp s : d.ground) {
        if (before) s.tint = faded((float)(s.tint >> 24) / 255 * fade);
        paint(c, s, ox, oy);
    }
    if (d.rim.image) paint(c, d.rim, ox, oy);
    for (const Stamp& s : d.under) paint(c, s, ox, oy);
    std::vector<Stamp> people;
    for (const Marker& m : crowd(d)) show(people, m);
    for (const Stamp& s : people) paint(c, s, ox, oy);
    for (const Stamp& s : d.over) paint(c, s, ox, oy);
    if (d.edges[0]) {
        const float pad = 15 * unit, left = d.window.x - ox, top = d.window.y - oy, right = d.w - d.window.w - left, bottom = d.h - d.window.h - top;
        const auto edge = [&](const ImagePtr& b, float x, float y, float hidden) {
            if (hidden > pad) c.image(b, {d.window.x + x, d.window.y + y, (float)b->w, (float)b->h}, faded(std::min(1.0f, (hidden - pad) / (40 * unit))));
        };
        edge(d.edges[0], 0, 0, left);
        edge(d.edges[1], d.window.w - d.edges[1]->w, 0, right);
        edge(d.edges[2], 0, 0, top);
        edge(d.edges[3], 0, d.window.h - d.edges[3]->h, bottom);
    }
    if (d.badge.image) paint(c, d.badge, d.window.x, d.window.y);
    if (d.of) c.pop_clip();
    if (!inside || (!d.of && (x < 0 || y < 0 || x > d.w || y > d.h))) return;
    const ImagePtr b = icon(kMario);
    const float tall = kMarioTall * d.mark * unit, wide = tall * b->w / b->h;
    c.image(b, {ox + x - wide / 2, oy + y - tall * .9f, wide, tall});
}

// a sign as the map draws it, on a piece of ground of kSampleWide x kSampleTall; the order is that of Source::help
void Page::sample(Raster& out, int sign, float x, float y, float k) const {
    enum { Letters, Number, Bar, Dashes, Dots, Unknown, Count, Later, Height, Spikes };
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
                put(looking(icon(kSpot), Look::Dark), px, 48, 1.22f * dot);
                put(icon(kSpot), px, 48, dot);
                put(chevron(), px, 48 - (float)up * .78f * dot / k, high, up > 0 ? 0 : 180);
            }
        else if (sign == Later) {
            put(looking(icon(kSpot), Look::Dark), 65, 48, 1.22f * 34 * mark * unit);
            put(icon(kSpot), 65, 48, 34 * mark * unit);
            for (Stamp& s : marks) s.tint = faded(kFaint);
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
        sample(out, i, x, y - kSampleTall * k / 2, k);
        const auto lines = broken(all[i + 1], high, room);
        for (size_t j = 0; j < lines.size(); j++) write(lines[j], high, x + kSampleWide * k + kGap * unit, y + ((float)j - ((float)lines.size() - 1) / 2) * high);
    }
    return out.take();
}

void Page::draw(Canvas& c, float dt) {
    c.image(back, {0, 0, (float)w, (float)h});
    for (const Stamp& n : name) paint(c, n, 0, 0);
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
    if (is != stamped || hud.large != asked) {
        asked = hud.large;
        plans();
    }
    if (is != stamped || room != stamped_room || level != stamped_level) {
        stamped = is;
        stamped_room = room;
        stamped_level = level;
        stamps.clear();
        layout();
        stamp_top();
        mark(*level);
        if (room) mark(*room);
    }
    for (const Stamp& s : stamps) paint(c, s, 0, 0);
    if (!hud.help) {
        signs = nullptr;
        if (!large) draw_drawing(c, *level, nullptr, dt);
        if (room) draw_drawing(c, *room, before.get(), dt);
    } else {
        if (!signs) signs = shown_only(explained());
        const Rect to = panel();
        c.image(signs, {to.x, to.y, (float)signs->w, (float)signs->h});
    }
    if (!hud.source.buttons) return;
    draw_round(c, game, hud.pressed == 3, true);
    draw_round(c, settings, hud.pressed == 4, false);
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
    void start(std::shared_ptr<Page>& p, const std::string& course) {
        const std::shared_ptr<Scene> known = page && page->course == course ? page->scene : nullptr;
        drop(p);
        p = std::make_shared<Page>(shared, course, w, h);
        p->begin(known);
    }
};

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
    i.shared.work.take();
    if (state.elsewhere()) i.away = true;
    else if (state.placed()) i.away = false;
    if (i.away) {
        i.shared.help = false;
        return false;
    }
    if (code && named) {
        const std::string course = {(char)(code >> 8), (char)code};
        const bool fits = i.page && i.page->w == w && i.page->h == h;
        if (!i.page || i.page->course != course) {
            i.drop(i.next);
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
    int& pressed = impl_->shared.pressed;
    pressed = -1;
    impl_->shared.touched++;
    if (!impl_->usable) return Hit::None;
    const Page& p = *impl_->page;
    x *= p.w;
    y *= p.h;
    for (int k = 0; k < 3; k++)
        if (p.filters[k].contains(x, y)) pressed = k;
    if (impl_->shared.source.buttons) {
        if (p.game.contains(x, y)) pressed = 3;
        if (p.settings.contains(x, y)) pressed = 4;
    }
    if (pressed < 0 && y >= kBoardY * p.unit) pressed = 5;
    const bool menus = p.game.contains(x, y) || p.settings.contains(x, y);
    bool& help = impl_->shared.help;
    if (p.help.contains(x, y) || (help && !menus)) pressed = kHelp;
    help &= !menus;
    return Hit::Map;
}

LevelHud::Hit LevelHud::release(float x, float y) {
    const int was = std::exchange(impl_->shared.pressed, -1);
    impl_->shared.touched++;
    if (was < 0 || !impl_->usable) return Hit::None;
    const Page& p = *impl_->page;
    if (was == kHelp) {
        bool& help = impl_->shared.help;
        if (!help && !p.help.contains(x * p.w, y * p.h)) return Hit::None;
        help = !help;
        return Hit::Map;
    }
    if (was == 5) {
        if (y * p.h < kBoardY * p.unit) return Hit::None;
        impl_->shared.large = !impl_->shared.large;
        return Hit::Map;
    }
    if (!(was < 3 ? p.filters[was] : was == 3 ? p.game : p.settings).contains(x * p.w, y * p.h)) return Hit::None;
    if (was >= 3) return was == 3 ? Hit::Game : Hit::Settings;
    impl_->shared.shown[was] = !impl_->shared.shown[was];
    return Hit::Map;
}

void LevelHud::drop() {
    impl_->shared.pressed = -1;
    impl_->shared.touched++;
}

}  // namespace ui
