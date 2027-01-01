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
                kStoreyWait = .25f, kFaint = .35f, kFadeEdge = 60, kHidden = .35f, kSettled = .5f, kDisc = 40, kRound = 112, kHang = 130, kNameTall = 30, kLarger = 1.4f, kNearlyWhole = .8f, kLargestScale = 14.3f, kPixels = 3000000;
constexpr uint32_t kBrown = 0x46301C, kCream = 0xF8EED2;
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
            for (const auto& f : std::filesystem::directory_iterator(game + "/content/messages", e))
                if (("_" + f.path().filename().string()).ends_with("_" + std::string(name))) return f.path().filename().string();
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
        const auto trim = [&](std::string_view what) {
            while (one.starts_with(what)) one.erase(0, what.size());
            while (one.ends_with(what)) one.erase(one.size() - what.size());
        };
        for (int i = 0; i < 3; i++)
            for (const char* what : {" ", "\u00A0", "\u3000", "-", "\u2013", "\u2014", "\u2190", "\u2191", "\u2192", "\u2193", "\"", "\u201C", "\u201D", "\u201E", "\u00AB", "\u00BB", "\u300C", "\u300D", "\u300E", "\u300F", "[", "]", ":", "\uFF1A"}) trim(what);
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
    void run(std::function<void()> job) {
        {
            std::lock_guard lock(mutex_);
            jobs_.push_back(std::move(job));
        }
        wake_.notify_one();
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
            const auto job = std::move(jobs_.front());
            jobs_.pop_front();
            lock.unlock();
            job();
            lock.lock();
        }
    }

    std::mutex mutex_;
    std::condition_variable wake_;
    std::deque<std::function<void()>> jobs_, done_;
    bool closed_ = false;
    std::thread thread_;
};

struct Way {
    const Join* join;
    const Room* room[2];
    const Mark* at[2];
};

constexpr char kBigStar = 'P', kScissors = 'x';

bool uncoloured(const Mark& m) { return m.kind == lm::Spot || (m.kind == lm::Find && m.colour == 'S'); }

struct Scene {
    std::string course;
    lm::Map map;
    const level_layout::Level* layout = nullptr;
    std::vector<Room> rooms;
    std::vector<bool> laid;
    std::vector<Storeys> storeys;
    std::vector<Way> ways;
    std::vector<std::vector<std::string>> names;
    std::map<std::string, size_t> asked;
    lm::AreaKind usual = lm::Floor;
    Art art;

    const Room* room(const std::string& name) const {
        for (const char* end : {"", "_A_PM", "_PM", "_A"})
            for (const Room& r : rooms)
                if (name == r.map->id + end) return &r;
        return nullptr;
    }
    const Storeys& of(const Room& r) const { return storeys[r.index]; }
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
            any = any ? any : &p;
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
    int number(const Room& r) const {
        const auto& all = layout->order;
        return (int)(std::find_if(all.begin(), all.end(), [&](const char* n) { return is(n, r); }) - all.begin()) + 1;
    }
    bool counted(int flag, const Piece& on) const {
        return std::any_of(layout->counts.begin(), layout->counts.end(), [&](const level_layout::Count& c) { return &layout->pieces[c.piece] == &on && std::find(c.spots.begin(), c.spots.end(), flag) != c.spots.end(); });
    }
    const Way* way(const Room& r, const Mark& m, int& end) const {
        for (const Way& w : ways)
            for (end = 0; end < 2; end++)
                if (w.room[end] == &r && w.at[end] && w.at[end]->exit == m.exit) return &w;
        return nullptr;
    }
    bool met(const char* when, const std::vector<bool>& met) const { return !*when || met[asked.at(when)]; }
    bool settle();
};

bool Scene::settle() {
    if (!layout) return false;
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

enum class Foot { Middle, Pin };

struct Marker {
    ImagePtr icon;
    float x = 0, y = 0, tall = 0, strength = 1;
    int n = 1, storey = 0;
    bool rimmed = false, lit = false;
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

// one drawing of the level: the page itself, or the piece Mario is in, closer
struct Drawing {
    level_layout::Page board;
    const Piece* of = nullptr;
    int storey = 0, without = -1;  // without: the card of a room that is on the card of Mario's room already
    Rect window;
    float w = 0, h = 0, mark = 1, x = 0, y = 0;
    ImagePtr ground;
    std::array<ImagePtr, 4> edges;
    std::vector<Stamp> under, over;

    // the piece a mark of `p` stands on here; all whole drawings of a room are the same ground
    const Piece* seat(const Piece& p) const {
        if (!of) return p.sheet == without ? nullptr : &p;
        return of == &p || (of->whole() && p.whole() && of->front == p.front && !strcmp(of->room, p.room)) ? of : nullptr;
    }
    std::array<float, 2> on(const level_layout::Level& l, const Piece& p, float x, float z) const {
        const level_layout::Place& o = board.places[&p - l.pieces.data()];
        return {o.x + x * o.scale, o.z + z * o.scale};
    }
};

void spread(std::vector<Marker>& all) {
    std::vector<bool> done(all.size());
    for (size_t i = 0; i < all.size(); i++) {
        if (done[i]) continue;
        std::vector<Marker*> same;
        const float x = all[i].x, y = all[i].y, tall = all[i].tall;
        for (size_t k = i; k < all.size(); k++)
            if (!done[k] && std::hypot(all[k].x - x, all[k].y - y) < kHidden * tall) done[k] = true, same.push_back(&all[k]);
        for (size_t k = 0; k < same.size() && same.size() > 1; k++) same[k]->x += ((float)k - ((float)same.size() - 1) / 2) * .8f * tall;
    }
}

// how much of a place on the ground is too dark for brown letters
float darkness(const Image& b, const Rect& at) {
    constexpr int kAcross = 16, kDown = 4;
    int n = 0;
    for (int i = 0; i < kAcross * kDown; i++) {
        const int x = (int)(at.x + at.w * ((float)(i % kAcross) + .5f) / kAcross), y = (int)(at.y + at.h * ((float)(i / kAcross) + .5f) / kDown);
        if (x < 0 || y < 0 || x >= b.w || y >= b.h) continue;
        const uint8_t* p = &b.pixels[4 * ((size_t)y * b.w + x)];
        n += .3f * p[0] + .59f * p[1] + .11f * p[2] + .9f * (float)(255 - p[3]) < 150;
    }
    return at.w * at.h * (float)n / (kAcross * kDown);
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

    void run(const std::shared_ptr<Page>& page, std::function<std::function<void()>()> job, std::function<void()> failed);
};

struct Page : std::enable_shared_from_this<Page> {
    Page(Shared& hud, const std::string& course, int w, int h) : hud(hud), course(course), w(w), h(h), at(w, h), unit(at.unit) {}

    void begin(std::shared_ptr<Scene> known);
    void enter(std::shared_ptr<Scene> s);
    void update();
    void draw(Canvas& c, float dt);
    void draw_round(Canvas& c, const Rect& to, bool down, bool cards) const;
    bool drawn() const { return scene && level && (room || !(large || carded())); }
    bool shows() { return known && !astray(); }
    bool busy() const { return !failed && (!scene || map.empty() || (known && !drawn())); }
    bool changed() const {
        if (!scene) return false;
        for (const Room& r : scene->rooms)
            if (r.ground(hud.state) != r.standing) return true;
        return false;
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
    DrawingPtr overview(const Scene& s, const Piece* present, const std::vector<bool>& seen, const std::vector<bool>& met) const;
    DrawingPtr closer(const Scene& s, const Piece& of, int storey, bool large, const std::vector<bool>& seen, const std::vector<bool>& met) const;
    void ground(Raster& out, const Scene& s, const Drawing& d, const Room* present, const std::vector<bool>& seen, const std::vector<bool>& met, const std::function<bool(const Piece&)>& which) const;
    size_t now() const;
    std::string sign(char kind) const;
    std::string sign(const Room& r, const std::string& person) const;
    bool sought(const Room& r) const;
    bool healer(const std::string& person) const;
    bool heals(const Room& r) const;

    // the marks of a drawing; `under` lie below the people of the room
    void mark(Drawing& d) const;
    void mark_signs(Drawing& d, std::vector<Rect>& discs) const;
    void mark_spots(Drawing& d) const;
    void mark_things(Drawing& d, const std::vector<Rect>& discs) const;
    void mark_names(Drawing& d) const;
    std::vector<Marker> crowd(const Drawing& d);
    void put(std::vector<Marker>& all, const ImagePtr& icon, float x, float y, float tall, Foot foot, int storey) const;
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
        for (const lm::When& when : scene->map.asked) out.push_back(hud.state.holds(when));
        return out;
    }
    bool holds(const char* when) const { return !*when || hud.state.holds(scene->map.asked[scene->asked.at(when)]); }
    bool found(const Piece& p) const {
        const Room* r = scene->placed(p.room);
        return r && open(*r) && holds(scene->layout->papers[p.sheet]);
    }
    ImagePtr disc(const std::string& sign, bool grey) const;
    ImagePtr arrow() const;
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
    const Room* here = nullptr;
    bool known = false, off_map = false, healing = false, large = false, healed = false, asked = false;
    std::string map, room_key, level_key;
    int storey = 0;
    size_t stamped = 0;
    unsigned changes = ~0u, touched = ~0u;
    const Piece* stands = nullptr;
    const Piece* next_stands = nullptr;
    int next_storey = 0;
    float stays = 0;
    double looked = 0, turned = 0;
    float mx = kLost, mz = 0, fade = 1;
    bool offered[3] = {};
    const Drawing *stamped_level = nullptr, *stamped_room = nullptr;
    std::vector<Person> stood;
    std::vector<Stamp> stamps, name;
    ImagePtr signs;
    mutable std::unordered_map<uint64_t, ImagePtr> dark, grey, lit;
    mutable std::map<int, ImagePtr> numbers;
    mutable std::map<std::pair<std::string, bool>, ImagePtr> discs;
    mutable ImagePtr triangle;
    mutable std::map<std::pair<std::string, int>, ImagePtr> words;
};

void Shared::run(const std::shared_ptr<Page>& page, std::function<std::function<void()>()> job, std::function<void()> failed) {
    work.run([this, page, job = std::move(job), failed = std::move(failed)] {
        if (page->gone) return;
        std::function<void()> then;
        try {
            then = job();
        } catch (const std::exception&) {
        }
        work.done([page, then = then ? std::move(then) : failed] {
            if (!page->gone) then();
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
    const auto ask = [&](const auto& all) {
        for (const auto& o : all)
            if (*o.when && s->asked.try_emplace(o.when, asked.size()).second) asked.push_back(o.when);
    };
    const level_layout::Level& l = *s->layout;
    ask(l.signs), ask(l.names), ask(l.texts), ask(l.counts), ask(l.shapes), ask(l.ways), ask(l.icons), ask(l.changes);
    for (const char* when : l.papers)
        if (*when && s->asked.try_emplace(when, asked.size()).second) asked.push_back(when);
    if (!lm::load(from.game, messages(from.game, from.language), s->course, asked, s->map)) return nullptr;
    State now;
    const bool there = now.poll();
    double size[lm::DeepSand + 1] = {};
    std::vector<char> kinds;
    for (const lm::Room& r : s->map.rooms) {
        Room& own = s->rooms.emplace_back();
        own.map = &r;
        own.index = (int)s->rooms.size() - 1;
        own.stand(there ? own.ground(now) : (int)r.changes.size());
        s->storeys.emplace_back(own).top(size);
        for (const lm::Person& p : r.people) kinds.push_back(p.kind);
        for (const Mark& m : r.marks)
            if (m.kind == lm::Standing || m.kind == lm::Door || m.kind == lm::Site || (m.kind == lm::Find && from.all)) kinds.push_back(m.colour);
    }
    for (const level_layout::Icon& i : s->layout->icons) kinds.push_back(i.kind);
    kinds.push_back(kScissors);
    std::sort(kinds.begin(), kinds.end());
    kinds.erase(std::unique(kinds.begin(), kinds.end()), kinds.end());
    if (!s->settle()) return nullptr;
    for (const level_layout::Name& n : s->layout->names) {
        const std::string text = lm::words(from.game, messages(from.game, from.language), n.file, n.label);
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
        self,
        [self, known]() -> std::function<void()> {
            const LevelHud::Source& from = self->hud.source;
            const std::shared_ptr<Scene> s = known ? known : self->read();
            if (!s) return nullptr;
            const Rect to = self->panel();
            return [self, s, back = backdrop(s->art, from.folder, s->course, from.art.get(), self->at, self->w, self->h), board = level_layout::place(*s->layout, to.w, to.h)] {
                self->back = back;
                self->board = board;
                self->enter(s);
            };
        },
        [self] { self->failed = true; });
}

void Page::enter(std::shared_ptr<Scene> s) {
    scene = std::move(s);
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
}

void Page::follow(const std::string& m) {
    map = m;
    const Room* now = scene->room(m);
    if (now && now == here) return;
    known = now && now->known();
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
    const bool off = here && hud.state.placed() && !here->near(hud.state.x(), mario_z());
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
        offered[0] |= sought(r);
        for (const Mark& k : r.map->marks) {
            if (now.flag(k.flag)) continue;
            offered[0] |= ((k.kind == lm::Hiding && all) || (k.kind == lm::Standing && !sign(k.colour).empty())) && now.holds(k.when);
            offered[1] |= uncoloured(k);
            offered[2] |= (k.kind == lm::Thing || (k.kind == lm::Find && k.colour != 'S' && now.holds(k.when))) && all;
        }
    }
    settings = box(at.right() - kRound, kMargin + 10, kRound, kRound);
    game = box(at.right() - 2 * kRound, kMargin + 10, kRound, kRound);
    help = box(at.right() - 3 * kRound, kMargin + 10, kRound, kRound);
}

// the piece and the storey Mario is on; a change counts once it lasts, so a step on a stair changes nothing
void Page::stand(float dt) {
    if (!here || !scene->laid[here->index]) return;
    const Piece* now = &scene->first(*here);
    int high = 0;
    if (hud.state.placed()) {
        const Storeys& g = scene->of(*here);
        const Piece& p = scene->piece(*here, hud.state.x(), g.height(hud.state.x(), mario_y(), mario_z()), mario_z());
        if (!p.whole()) now = &p;
        high = g.storey(hud.state.x(), mario_y(), mario_z(), storey, Storeys::kSlack);
    }
    stays = now == next_stands && high == next_storey ? stays + dt : 0;
    next_stands = now;
    next_storey = high;
    if (stands && ((now == stands && high == storey) || stays < kStoreyWait)) return;
    stands = now;
    storey = high;
    plans();
}

void Page::plans() {
    const bool wanted = hud.large, needed = here && stands && (wanted || carded());
    const std::vector<bool> met = this->met();
    std::vector<bool> seen;
    for (const Room& r : scene->rooms) seen.push_back(open(r));
    std::string k = here ? here->map->id : "";
    for (const std::vector<bool>* all : {&std::as_const(seen), &met})
        for (const bool b : *all) k += b ? '1' : '0';
    const std::string key = needed ? k + (wanted ? "+" : "-") + std::to_string(stands - scene->layout->pieces.data()) + "/" + std::to_string(storey) : "";
    const auto self = shared_from_this();
    if (key != room_key) {
        room_key = key;
        if (!needed) large = false, room = before = nullptr;
        else
            hud.run(
                self,
                [self, s = scene, of = stands, storey = storey, wanted, seen, met, key]() -> std::function<void()> {
                    const DrawingPtr d = self->closer(*s, *of, storey, wanted, seen, met);
                    return [self, d, key, wanted] {
                        if (key != self->room_key) return;
                        const bool same = self->room && self->large == wanted && self->here && Scene::is(self->room->of->room, *self->here);
                        self->before = same && (self->room->of != d->of || self->room->storey != d->storey) ? self->room : nullptr;
                        self->fade = self->before ? 0 : 1;
                        if (!same || self->room->of != d->of) self->mx = kLost;
                        self->large = wanted;
                        self->room = d;
                    };
                },
                [self] { self->failed = true; });
    }
    if (k == level_key) return;
    level_key = k;
    hud.run(
        self,
        [self, s = scene, r = here, seen, met, k]() -> std::function<void()> {
            const DrawingPtr d = self->overview(*s, r ? &s->first(*r) : nullptr, seen, met);
            return [self, d, k] {
                if (k == self->level_key) self->level = d;
            };
        },
        [self] { self->failed = true; });
}

Page::DrawingPtr Page::overview(const Scene& s, const Piece* present, const std::vector<bool>& seen, const std::vector<bool>& met) const {
    auto d = std::make_shared<Drawing>();
    d->board = board;
    d->window = panel();
    d->w = std::floor(d->window.w);
    d->h = std::floor(d->window.h);
    for (size_t i = 1; i < board.sheets.size() && present && carded(); i++) {
        const auto& all = s.layout->pieces;
        const auto own = [&](const Piece& p) { return p.whole() && !strcmp(p.room, present->room); };
        if (std::all_of(all.begin(), all.end(), [&](const Piece& p) { return p.sheet != (int)i || own(p); }) && std::any_of(all.begin(), all.end(), [&](const Piece& p) { return p.sheet != (int)i && own(p); })) d->without = (int)i;
    }
    Raster out((int)d->w, (int)d->h);
    ground(out, s, *d, present ? s.placed(present->room) : nullptr, seen, met, [&](const Piece& p) { return p.sheet != d->without; });
    if (carded()) {
        const Rect& r = board.card;
        level_plan::polygon(out, {{r.x, r.y}, {r.right(), r.y}, {r.right(), r.bottom()}, {r.x, r.bottom()}}, level_layout::kPaper, area(course), unit);
    }
    d->ground = out.take();
    return d;
}

Page::DrawingPtr Page::closer(const Scene& s, const Piece& of, int storey, bool large, const std::vector<bool>& seen, const std::vector<bool>& met) const {
    const level_layout::Level& l = *s.layout;
    const Rect to = panel(), &card = board.card;
    const int index = (int)(&of - l.pieces.data());
    const level_layout::Place& o = board.places[index];
    auto d = std::make_shared<Drawing>();
    d->of = &of;
    d->storey = storey;
    d->window = large ? to : Rect{to.x + card.x + 4 * unit, to.y + card.y + 4 * unit, card.w - 8 * unit, card.h - 8 * unit};
    float left = level_plan::kMost, top = left, right = level_plan::kLeast, bottom = right;
    const auto reach = [&](float x, float z) { left = std::min(left, x), right = std::max(right, x), top = std::min(top, z), bottom = std::max(bottom, z); };
    const Room& r = *s.placed(of.room);
    if (of.drawn)
        if (const Rect e = level_plan::extent(r, of); e.w > 0) reach(e.x, e.y), reach(e.right(), e.bottom());
    for (const level_layout::Shape& shape : l.shapes)
        if (shape.piece == index && shape.style != shape.Dashed)
            for (const auto& p : board.of(shape.points)) reach(p[0], p[1]);
    for (const Mark& m : r.map->marks)
        if ((m.kind == lm::Spot || m.kind == lm::Star) && m.at[1] > kNowhere && &s.piece(r, m) == &of) reach(m.at[0], of.front ? -m.at[1] : m.at[2]);
    for (const level_layout::Sign& sign : l.signs)
        if (sign.piece == index) reach(board.of(sign.at)[0], board.of(sign.at)[1]);
    if (left > right) left = r.lo[0], right = r.hi[0], top = r.lo[2], bottom = r.hi[2];
    const float side = 34 * unit, above = 46 * unit, wide = std::max(1.0f, (right - left) * o.scale), high = std::max(1.0f, (bottom - top) * o.scale);
    const float fit = std::min({(d->window.w - 2 * side) / wide, (d->window.h - side - above) / high, std::max(1.0f, kLargestScale * unit / o.scale)});
    const bool whole = !large && fit >= kNearlyWhole;  // a card shows all of a room that needs only a little less than its size on the page
    const float k = whole ? fit : std::min(std::max(fit, kLarger), std::max(fit, std::sqrt(kPixels / (wide * high))));
    d->w = std::floor(std::max(d->window.w, wide * k + 2 * side));
    d->h = std::floor(std::max(d->window.h, high * k + side + above));
    d->mark = std::clamp(k, 1.0f, 1.45f);
    d->board = level_layout::moved(board, k, (d->w - wide * k) / 2 - (o.x + left * o.scale) * k, above + (d->h - side - above - high * k) / 2 - (o.z + top * o.scale) * k);

    Raster out((int)d->w, (int)d->h), around((int)d->w, (int)d->h);
    const auto paper = [&](Raster& to, float unit) { level_plan::polygon(to, {{0, 0}, {(float)to.w(), 0}, {(float)to.w(), (float)to.h()}, {0, (float)to.h()}}, level_layout::kPaper, area(course), unit); };
    paper(out, 0);
    ground(around, s, *d, nullptr, seen, met, [&](const Piece& p) { return &p != &of && p.sheet == of.sheet; });
    const ImagePtr pale = around.take();
    out.image(*pale, 0, 0, d->w, d->h, .3f);
    ground(out, s, *d, nullptr, seen, met, [&](const Piece& p) { return &p == &of; });
    d->ground = out.take();
    if (d->w > d->window.w + 1 || d->h > d->window.h + 1) {
        Raster back((int)d->window.w, (int)d->window.h);
        paper(back, 0);
        d->edges = level_plan::edges(back, 0, 0, d->window.w, d->window.h, kFadeEdge * unit);
    }
    return d;
}

void Page::ground(Raster& out, const Scene& s, const Drawing& d, const Room* present, const std::vector<bool>& seen, const std::vector<bool>& met, const std::function<bool(const Piece&)>& which) const {
    const level_layout::Level& l = *s.layout;
    const int colour = area(course);
    const auto known = [&](const Piece& p) {
        const Room* r = s.placed(p.room);
        return r && seen[r->index] && s.met(l.papers[p.sheet], met);
    };
    for (size_t i = 1; i < d.board.sheets.size() && !d.of; i++)
        if ((int)i != d.without && std::any_of(l.pieces.begin(), l.pieces.end(), [&](const Piece& p) { return p.sheet == (int)i && known(p); })) {
            const Rect& r = d.board.sheets[i].paper;
            level_plan::polygon(out, {{r.x, r.y}, {r.right(), r.y}, {r.right(), r.bottom()}, {r.x, r.bottom()}}, level_layout::kPaper, colour, unit);
        }
    const auto placed = [&](const Piece& p, Points all) {
        for (auto& a : all) a = d.on(l, p, a[0], a[1]);
        return all;
    };
    const auto more = [&](bool over) {
        for (const level_layout::Shape& o : l.shapes) {
            const Piece& p = l.pieces[o.piece];
            if (o.style == o.Bar || (o.style == o.Under) == over || !which(p) || !known(p) || !s.met(o.when, met)) continue;
            const Points all = placed(p, d.board.of(o.points));
            if (o.style == o.Dashed) level_plan::dashes(out, all, unit);
            else level_plan::polygon(out, all, o.fill, colour, o.edge ? .8f * unit : 0);
        }
        for (const level_layout::Way& o : l.ways) {
            const Piece &p = l.pieces[o.piece], &q = l.pieces[o.to];
            if (level_plan::above(o.line) == over && (which(p) || which(q)) && known(p) && known(q) && s.met(o.when, met))
                level_plan::line(out, placed(p, d.board.of(o.points)), o.line, o.wide * d.board.places[o.piece].scale, colour, .8f * unit);
        }
    };
    more(false);
    for (size_t i = 0; i < l.pieces.size(); i++)
        if (const Piece& p = l.pieces[i]; p.drawn && which(p) && known(p)) {
            const Room& r = *s.placed(p.room);
            level_plan::lay(out, r, p, d.board.places[i], colour, s.usual, .8f * unit, &r == present, &p == d.of ? &s.of(r) : nullptr, d.storey);
        }
    more(true);
    for (const level_layout::Shape& o : l.shapes)
        if (const Piece& p = l.pieces[o.piece]; o.style == o.Bar && which(p) && known(p) && s.met(o.when, met)) level_plan::bar(out, placed(p, d.board.of(o.points)), .8f * unit);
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
        add(sought(r));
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

bool Page::sought(const Room& r) const {
    if (&r != here) return std::any_of(r.map->people.begin(), r.map->people.end(), [&](const lm::Person& p) { return !sign(r, p.name).empty(); });
    for (int i = 0; i < hud.state.people(); i++)
        if (hud.state.person_at(i, 1) > kLost && !sign(r, hud.state.person(i)).empty()) return true;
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
void Page::put(std::vector<Marker>& all, const ImagePtr& icon, float x, float y, float tall, Foot foot, int storey) const {
    if (!icon) return;
    if (foot == Foot::Pin) {
        x -= .1f * tall * icon->w / icon->h;
        y -= .45f * tall;
    }
    const auto k = std::find_if(all.begin(), all.end(), [&](const Marker& o) { return o.icon == icon && o.storey == storey && std::hypot(o.first_x - x, o.first_y - y) < kHidden * tall; });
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
    std::vector<Rect> discs;
    mark_signs(d, discs);
    mark_things(d, discs);
    std::vector<Stamp> signs = std::move(d.over);
    d.over.clear();
    mark_spots(d);
    d.over.insert(d.over.end(), signs.begin(), signs.end());
    mark_names(d);
}

// letters, numbers, question marks and the arrows out of the level
void Page::mark_signs(Drawing& d, std::vector<Rect>& discs) const {
    const level_layout::Level& l = *scene->layout;
    const float tall = kDisc * d.mark * unit;
    const auto put = [&](const std::string& text, float x, float y) {
        x = within(x, tall / 2, d.w - tall / 2);
        y = within(y, tall / 2, d.h - tall / 2);
        const Rect to{x - tall / 2, y - tall / 2, tall, tall};
        const bool lost = text == "?";
        if (lost && std::any_of(discs.begin(), discs.end(), [&](const Rect& o) { return std::hypot(o.cx() - x, o.cy() - y) < .8f * tall; })) return;
        discs.push_back(to);
        const ImagePtr b = disc(text, lost);
        d.over.push_back({b, {x - tall * b->w / b->h / 2, to.y, tall * b->w / b->h, tall}});
    };
    const auto shown = [&](const level_layout::Sign& s) { return holds(s.when) && found(l.pieces[s.piece]); };
    std::set<std::string> marked;
    for (const level_layout::Sign& s : l.signs) {
        const Piece* seat = d.seat(l.pieces[s.piece]);
        if (!seat || !shown(s) || (d.of && ((s.number() && !*s.exit) || marked.count(s.text + std::string(s.exit))))) continue;
        const Piece& p = *seat;
        bool there = s.number() && (!*s.exit || found(scene->first(*scene->placed(l.order[atoi(s.text) - 1]))));
        for (const level_layout::Sign& o : l.signs) there |= !s.number() && &o != &s && !strcmp(o.text, s.text) && (o.piece != s.piece || strcmp(o.exit, s.exit) || !*o.exit) && shown(o);
        const auto at = on(d, p, s.at);
        put(there ? s.text : "?", at[0], at[1]);
        if (*s.exit) marked.insert({s.exit, s.text + std::string(s.exit)});
        if (!there || s.arrow == s.Both) continue;
        float angle = 90;
        for (const Mark& m : scene->placed(p.room)->map->marks)
            if (m.kind == lm::Exit && *s.exit && m.exit == strchr(s.exit, '/') + 1) angle = m.angle;
        const float a = angle * 3.14159265f / 180, size = .55f * tall;
        d.over.push_back({arrow(), {at[0] + .74f * tall * std::sin(a) - size / 2, at[1] + .74f * tall * std::cos(a) - size / 2, size, size}, kWhite, (s.arrow == s.Out ? 180 : 0) - angle});
    }
    for (const Way& w : scene->ways)
        for (int k = 0; k < 2; k++) {
            const Room &r = *w.room[k], &to = *w.room[1 - k];
            const Piece &own = scene->piece(r, *w.at[k]), *seat = d.seat(own);
            if (!seat || !found(own) || marked.count(k ? w.join->to : w.join->from)) continue;
            const auto at = on(d, *seat, w.at[k]->at);
            if (!open(to)) put("?", at[0], at[1]);
            else if (const std::string number = numbered(to); d.of && !number.empty() && &to != &r) put(number, at[0], at[1]);
        }
    if (const std::string own = d.of ? numbered(*scene->placed(d.of->room)) : ""; !own.empty()) put(own, 36 * unit, 36 * unit);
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
            d.over.push_back({b, {x - wide / 2, y - size / 2, wide, size}, kWhite, 135 - turn});
        }
}

void Page::mark_spots(Drawing& d) const {
    const level_layout::Level& l = *scene->layout;
    std::vector<Marker> dots;
    std::set<int> waiting;
    const auto counted = [&](int flag, const Piece& on) {
        return std::any_of(l.counts.begin(), l.counts.end(), [&](const level_layout::Count& c) { return (d.of ? d.seat(l.pieces[c.piece]) == d.seat(on) : &l.pieces[c.piece] == &on) && holds(c.when) && std::find(c.spots.begin(), c.spots.end(), flag) != c.spots.end(); });
    };
    std::vector<std::pair<int, Marker>> bundled;
    for (const Room& r : scene->rooms) {
        if (!scene->laid[r.index]) continue;
        for (const Mark& m : r.map->marks) {
            const Left is = uncoloured(m) && hud.shown[1] ? left(m) : Left::None;
            if (is == Left::None) continue;
            const Piece &own = scene->piece(r, m), *seat = d.seat(own);
            if (!found(own)) continue;
            waiting.insert(m.flag);
            if (!seat) continue;
            const Piece& p = *seat;
            const level_layout::Change* c = change(m.flag);
            auto [x, y] = on(d, p, m.at);
            if (c) x += c->x * d.board.places[&p - l.pieces.data()].scale, y += c->z * d.board.places[&p - l.pieces.data()].scale;
            Marker k;
            k.icon = icon(kSpot);
            k.x = x;
            k.y = y;
            k.tall = board.sheets[p.sheet].dot * d.mark / 1.22f;
            k.strength = is == Left::Now ? 1 : kFaint;
            k.storey = scene->of(r).storey(m.at[0], m.at[1], m.at[2], 0, 0);
            k.rimmed = true;
            if (counted(m.flag, own)) bundled.push_back({m.flag, k});
            else dots.push_back(k);
        }
    }
    std::vector<const level_layout::Count*> counts;
    for (const level_layout::Count& n : l.counts) {
        const Piece& p = l.pieces[n.piece];
        if (!d.seat(p) || !found(p) || !holds(n.when)) continue;
        std::vector<Marker> own;
        for (const auto& [flag, k] : bundled)
            if (std::find(n.spots.begin(), n.spots.end(), flag) != n.spots.end()) own.push_back(k);
        bool apart = d.of != nullptr && own.size() == (size_t)std::count_if(n.spots.begin(), n.spots.end(), [&](int f) { return waiting.count(f); });
        for (size_t i = 0; i < own.size(); i++)
            for (size_t k = 0; k < i; k++) apart &= std::hypot(own[i].x - own[k].x, own[i].y - own[k].y) > .7f * own[i].tall;
        if (apart) dots.insert(dots.end(), own.begin(), own.end());
        else counts.push_back(&n);
    }
    spread(dots);
    const ImagePtr up = arrow();
    for (const Marker& k : dots) {
        show(d.over, k);
        if (const int step = d.of && d.of->whole() && !scene->of(*scene->placed(d.of->room)).cuts().empty() ? (k.storey > d.storey) - (k.storey < d.storey) : 0)
            d.over.push_back({up, {k.x + .3f * k.tall, k.y + .15f * k.tall, .55f * k.tall, .55f * k.tall}, kWhite, step > 0 ? 0.0f : 180.0f});
    }
    for (const level_layout::Count* n : counts) {
        const auto left = std::count_if(n->spots.begin(), n->spots.end(), [&](int f) { return waiting.count(f); });
        if (!left) continue;
        const auto at = on(d, *d.seat(l.pieces[n->piece]), n->at);
        show_count(d.over, at[0], at[1], d.mark, (int)left);
    }
}

// everything else the game has at a place
void Page::mark_things(Drawing& d, const std::vector<Rect>& discs) const {
    const level_layout::Level& l = *scene->layout;
    const State& now = hud.state;
    const bool all = hud.source.all;
    const float u = d.mark * unit;
    std::vector<Marker> marks;
    std::vector<Rect> doors = discs;
    const auto star_at = [&](float x, float y, char colour, bool got, float strength) {
        Marker k;
        k.icon = star(colour, got);
        k.x = x;
        k.y = y;
        k.tall = kStarTall * u;
        k.strength = strength;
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
            const int storey = scene->of(r).storey(m.at[0], m.at[1], m.at[2], 0, 0);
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
            else if (m.kind == lm::Standing && &r != here) add(icon(sign(m.colour)), kPinTall, Foot::Pin, there && hud.shown[0]);
            else if (m.kind == lm::Site) add(icon(sign(m.colour)), kSignTall, Foot::Middle, there);
            else if (m.kind == lm::Find) add(icon(sign(m.colour)), kSignTall, Foot::Middle, left && all && hud.shown[2]);
            else if (const ImagePtr b = m.kind == lm::Door && there ? icon(sign(m.colour)) : nullptr) {
                // beside the letter of its door, where nothing else is
                const float tall = kSignTall * u, far = .5f * (kDisc * u + tall) + 2 * unit, slant = .75f * far;
                Rect best;
                float least = level_plan::kMost;
                for (const auto& [dx, dy] : {std::pair{0.0f, -far}, {far, 0.0f}, {-far, 0.0f}, {0.0f, far}, {slant, -slant}, {-slant, -slant}, {slant, slant}, {-slant, slant}}) {
                    const Rect to{x + dx - tall / 2, y + dy - tall / 2, tall, tall};
                    float worth = to.x < 0 || to.y < 0 || to.right() > d.w || to.bottom() > d.h ? tall * tall : 0;
                    for (const Rect& o : doors) worth += shared(to, o);
                    if (worth < least) least = worth, best = to;
                }
                doors.push_back(best);
                put(marks, b, best.cx(), best.cy(), tall, Foot::Middle, storey);
            }
        }
        for (const lm::Healing& h : r.map->healing) {
            if (h.at[1] <= kNowhere || !now.holds(h.when) || (&r == here && !h.person.empty())) continue;
            const Piece &own = scene->piece(r, h.at[0], h.at[1], h.at[2]), *seat = d.seat(own);
            if (!seat || !found(own)) continue;
            const Piece& p = *seat;
            const auto [x, y] = on(d, p, h.at);
            put(marks, icon(kHeart), x, y, kSignTall * u, Foot::Middle, 0);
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
            put(marks, icon(save ? kSave : heart ? kHeart : sign(i.kind)), x, y, (save ? kSaveTall : kSignTall) * u, Foot::Middle, 0);
            if ((save || heart) && !marks.empty()) marks.back().rimmed = true, marks.back().lit = save;
            continue;
        }
        for (const Room& r : scene->rooms)
            for (const Mark& m : r.map->marks)
                if (m.kind == lm::Star && m.colour == i.colour && (all || now.flag(m.flag))) star_at(x, y, m.colour, now.flag(m.flag), 1);
    }
    for (const Marker& k : marks) show(d.under, k);
}

// names and storeys last: a name grows smaller or breaks where a mark, another name or the edge of its paper is
void Page::mark_names(Drawing& d) const {
    const level_layout::Level& l = *scene->layout;
    std::vector<Rect> taken, cards;
    for (const auto* all : {&d.under, &d.over})
        for (const Stamp& s : *all) taken.push_back(s.at);
    if (!d.of) cards.push_back(d.board.card);
    for (size_t i = 1; i < d.board.sheets.size() && !d.of; i++)
        if (holds(l.papers[i])) cards.push_back(d.board.sheets[i].paper);
    // the largest way to write it near (x, y) that is clear of everything else
    const auto write = [&](const Piece& p, float x, float y, float most, const std::vector<std::vector<std::string>>& ways, float tall, uint32_t fill) {
        const Rect page{0, 0, d.w, d.h}, edge = (d.of || !p.sheet ? page : board.sheets[p.sheet].paper).inset(5 * unit, 3 * unit);
        const float room = most > 0 ? std::min(edge.w, most * d.board.places[&p - l.pieces.data()].scale) : edge.w;
        ImagePtr best;
        Rect to;
        float least = level_plan::kMost;
        for (int size = 10; size >= 5 && least > 0; size--)
            for (const auto& way : ways) {
                const ImagePtr b = word(way, tall * size / 10, fill);
                if (!b) continue;
                for (const float down : {0.0f, .5f, -.5f, 1.0f, -1.0f})
                    for (const float aside : {0.0f, .25f, -.25f, .5f, -.5f}) {
                        const Rect at{std::clamp(x + aside * b->w - b->w / 2.0f, edge.x, std::max(edge.x, edge.right() - b->w)), std::clamp(y + down * b->h - b->h / 2.0f, edge.y, std::max(edge.y, edge.bottom() - b->h)), (float)b->w, (float)b->h};
                        float worth = 1e3f * (std::max(0.0f, b->w - room) + std::max(0.0f, b->h - edge.h));
                        const Rect ink = at.inset(0, .12f * b->h);
                        for (const Rect& o : taken) worth += shared(ink, o);
                        for (size_t k = 0; k < cards.size() && !p.sheet; k++) worth += 9 * shared(at, cards[k]);
                        if (worth < least && fill == kBrown) worth += .5f * darkness(*d.ground, ink);
                        if (worth >= least) continue;
                        least = worth;
                        best = b;
                        to = at;
                    }
            }
        if (!best) return;
        d.over.push_back({best, to});
        taken.push_back(to);
    };
    for (const level_layout::Text& t : l.texts) {
        const Piece* p = d.seat(l.pieces[t.piece]);
        if (!p || !found(l.pieces[t.piece]) || !holds(t.when)) continue;
        const auto [x, y] = on(d, *p, t.at);
        write(*p, x, y, 0, {{t.text}}, kNameTall * d.mark * unit, 0xFFFFFF);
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
        write(*p, x, y, n.wide, ways, kNameTall * std::min(d.mark, 1.25f) * unit, kBrown);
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
    static std::pair<uint64_t, float> share{0, 0};
    if (share.first != ring->id) share = {ring->id, solid(*ring, 200).h / ring->h};
    const Rect s = full ? Rect{0, 0, (float)b->w, (float)b->h} : solid(*b, 200);
    const float k = full ? share.second * tall / s.h : std::min(.52f * tall / s.h, .54f * tall / s.w);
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
        const bool part = p.drawn && in.w > 0;
        const auto at = on(d, p, std::array{part ? within(hud.state.x(), in.x, in.right()) : hud.state.x(), mario_y(), part ? within(mario_z(), in.y, in.bottom()) : mario_z()});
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
    if (before) c.image(before->ground, {before->x, before->y, before->w, before->h});
    c.image(d.ground, {ox, oy, d.w, d.h}, before ? faded(fade) : kWhite);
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
    if (d.of) c.pop_clip();
    if (!inside || (!d.of && (x < 0 || y < 0 || x > d.w || y > d.h))) return;
    const ImagePtr b = icon(kMario);
    const float tall = kMarioTall * d.mark * unit, wide = tall * b->w / b->h;
    c.image(b, {ox + x - wide / 2, oy + y - tall * .9f, wide, tall});
}

// a sign as the map draws it, on a piece of ground of kSampleWide x kSampleTall; the order is that of Source::help
void Page::sample(Raster& out, int sign, float x, float y, float k) const {
    enum { Letters, Number, Bar, Dashes, Dots, Arrow, Exit, Unknown, Count, Cutout };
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
        ground(sign == Exit ? 34 : 12, 8, 118, 88);
        if (sign == Number) put(disc("3", false), 65, 48, tall);
        else if (sign == Arrow) {
            put(disc("B", false), 46, 30, tall);
            put(arrow(), 80, 30, .55f * tall, 90);
            level_plan::line(out, {at(28, 70), at(102, 70)}, level_layout::Fall, 0, colour, .8f * line);
        } else if (sign == Exit) put(icon(kExit), 34, 48, 1.3f * kExitTall * mark * unit, -135);
        else if (sign == Unknown) put(disc("?", true), 65, 48, tall);
        else if (sign == Count) show_count(marks, at(65, 48)[0], at(65, 48)[1], mark, 5);
        else if (sign == Cutout) put(icon(level_art::icon(kScissors)), 65, 48, 1.3f * kSignTall * mark * unit);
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
    // as many columns as give the largest letters and signs together
    int columns = 1;
    float high = 0, k = 0;
    for (int c = 1; c <= 2; c++) {
        const float row = (to.h - kHead * unit) / (float)((n + c - 1) / c) - kGap * unit, size = std::min(row / kSampleTall, kSampleMost * unit), room = to.w / (float)c - (2 * kSide + kGap) * unit - kSampleWide * size;
        float fits = kLargest * unit;
        while (fits > kSmallest * unit && std::any_of(all.begin() + 1, all.end(), [&](const std::string& t) { return (float)broken(t, fits, room).size() * fits > row; })) fits -= unit;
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
    if (is != stamped || room.get() != stamped_room || level.get() != stamped_level) {
        stamped = is;
        stamped_room = room.get();
        stamped_level = level.get();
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
        if (!signs) signs = explained();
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
        const std::shared_ptr<Scene> known = page && page->course == course && !page->changed() ? page->scene : nullptr;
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
        } else if ((i.next ? i.next->w != w || i.next->h != h || i.next->changed() : !fits || i.page->changed()) && seconds() - i.sized > kSettle) {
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
