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

#include "../button_pictures.h"
#include "../platform.h"
#include "font.h"
#include "level_art.h"
#include "level_layout.h"
#include "level_plan.h"

namespace ui {
namespace {

using namespace level_art;
using level_layout::Join;
using level_layout::Piece;
using level_map::Mark;
using level_plan::kNowhere;
using level_plan::lerp;
using level_plan::Plan;
using level_plan::Room;
using level_plan::State;
using level_plan::Storeys;
namespace lm = level_map;

constexpr float kLook = .25f, kSure = 2, kSettle = .3f, kLost = -1000, kAbove = 1000, kPin = 34, kMarioTall = 76, kHeartTall = 54, kSignTall = 54, kSignGap = 4, kStoreyFade = .35f, kStoreyWait = .25f,
                kStoreyAgain = 5, kFaint = .35f, kFadeEdge = 60, kHidden = .35f, kSettled = .5f, kDot = 30, kDisc = 40, kRound = 112, kHang = 130, kWay = 8.5f;
constexpr uint32_t kBrown = 0x46301C;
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

Label label(const std::string& words, float high, uint32_t fill, uint32_t edge, Face face = kTitle) {
    static Canvas scratch;
    const std::u32string s = wide(words);
    scratch.begin(4096, 4096);
    const Font& f = font(face, s);
    f.draw(scratch, s, 512, 512, high / f.height(1), 0xFF000000 | fill, 0xFF000000 | edge, 0);
    if (scratch.batches().empty() || scratch.batches()[0].vertices.empty()) return {};
    const Batch& b = scratch.batches()[0];
    return {b.image, (512 - b.vertices[0].x) / (b.vertices[2].y - b.vertices[0].y)};
}

std::string line(const std::string& text, int which) {
    size_t from = 0;
    for (; which > 0 && from != std::string::npos; which--) from = text.find('\n', from) + 1;
    std::string out = text.substr(from, text.find('\n', from) - from);
    const auto trim = [&](std::string_view what) {
        while (out.starts_with(what)) out.erase(0, what.size());
        while (out.ends_with(what)) out.erase(out.size() - what.size());
    };
    for (int i = 0; i < 2; i++)
        for (const char* what : {" ", "-", "\u2190", "\u2191", "\u2192", "\u2193"}) trim(what);
    return out;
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

constexpr char kBigStar = 'P';

bool uncoloured(const Mark& m) { return m.kind == lm::Spot || (m.kind == lm::Find && m.colour == 'S'); }

struct Scene {
    std::string course;
    lm::Map map;
    const level_layout::Level* layout = nullptr;
    std::vector<Room> rooms;
    std::vector<bool> laid;
    std::vector<Storeys> storeys;
    std::vector<Way> ways;
    std::vector<std::string> names;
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
    const Piece& whole(const Room& r) const { return piece(r, 0, kNowhere, 0); }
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
            else if (!part && p.holds(x, y, z) && (flag < 0 || p.spots.empty())) part = &p;
        }
        return *(part ? part : whole ? whole : any);
    }
    int number(const Room& r) const {
        const auto& all = layout->order;
        return (int)(std::find_if(all.begin(), all.end(), [&](const level_layout::Number& n) { return is(n.room, r); }) - all.begin()) + 1;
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
        if (w.room[0] && w.room[1]) ways.push_back(w);
    }
    for (const Room& r : rooms) laid.push_back(std::any_of(layout->pieces.begin(), layout->pieces.end(), [&](const Piece& p) { return is(p.room, r); }));
    return std::all_of(rooms.begin(), rooms.end(), [&](const Room& r) { return laid[r.index] || !r.known(); });
}

enum class Foot { Middle, Pin };

struct Marker {
    ImagePtr icon;
    bool spot = false, exit = false, rimmed = false, lit = false, faint = false, faint_before = false, alone = false;
    float x = 0, y = 0, tall = 0, turn = 0, first_x = 0, first_y = 0;
    int n = 1, storey = 0;

    float wide() const { return tall * icon->w / icon->h; }
    int rank() const { return exit ? 4 : (spot ? 2 : 0) + !faint; }
    bool operator<(const Marker& o) const { return rank() != o.rank() ? rank() < o.rank() : y < o.y; }
};

struct Person {
    ImagePtr icon;
    float x, z;
    double since;
};

struct Stamp {
    ImagePtr image;
    Rect from, at;
    Color tint = kWhite;
    float turn = 0;
};

template <class T, class Is> void spread(std::vector<T>& all, Is is) {
    std::vector<bool> done(all.size());
    for (size_t i = 0; i < all.size(); i++) {
        if (done[i] || !is(all[i])) continue;
        std::vector<T*> same;
        const float x = all[i].x, y = all[i].y, tall = all[i].tall;
        for (size_t k = i; k < all.size(); k++)
            if (!done[k] && is(all[k]) && std::hypot(all[k].x - x, all[k].y - y) < kHidden * tall) done[k] = true, same.push_back(&all[k]);
        for (size_t k = 0; k < same.size() && same.size() > 1; k++) same[k]->x += ((float)k - ((float)same.size() - 1) / 2) * .8f * tall;
    }
}

enum class Look { Plain, Grey, Dark, Lit };

float slide(float at, float room) { return room <= 0 ? room / 2 : std::clamp(at, 0.0f, room); }

float within(float v, float edge, float room) { return std::max(edge, std::min(room - edge, v)); }

struct Page;

struct Shared {
    LevelHud::Source source;
    State state;
    Work work;
    std::set<std::string> seen;
    std::string seen_of;
    bool shown[3] = {true, true, true}, large = false;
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
    Rect game, settings, free;

private:
    using PlanPtr = std::shared_ptr<const Plan>;

    std::shared_ptr<Scene> read() const;
    void follow(const std::string& map);
    bool astray();
    bool open(const Room& r) const;
    bool finished() const;
    void layout();
    void plans();
    ImagePtr ground(const Scene& s, const Room* present, const std::vector<bool>& seen, const std::vector<bool>& met) const;
    void additions(Raster& out, const level_layout::Level& level, const std::vector<bool>& met, bool over, bool close, const std::function<float(const Piece&, level_layout::Points&)>& place) const;
    std::vector<std::array<float, 2>> path(const Scene& s, const Way& w) const;
    void picture(const Room& r, int storey, bool whole, std::function<void(PlanPtr)> take, std::function<void()> refused);
    void stand(PlanPtr p);
    void climb(float dt);
    size_t now() const;
    std::string sign(char kind) const;
    ImagePtr extra(char kind) const;
    mutable ImagePtr button;
    mutable uint64_t button_key = 0;
    std::string sign(const Room& r, const std::string& person) const;
    bool sought(const Room& r) const;
    bool healer(const std::string& person) const;
    bool heals(const Room& r) const;

    void mark();
    void signs(const float (&door)[3], const Marker& exit);
    void crowd();
    Marker* put(std::vector<Marker>& all, const ImagePtr& icon, const float (&at)[3], float tall, Foot foot, bool there = true, bool alone = false) const;
    void draw_room(Canvas& c, float dt);
    void draw_mario(Canvas& c, float dt);
    void draw_name(Canvas& c) const;
    void show(Canvas& c, const Marker& k, float ox, float oy) const;

    Stamp* stamp(const ImagePtr& b, float x, float y, float tall, float ax = .5f, Look look = Look::Plain);
    void stamp_rimmed(const ImagePtr& b, float x, float y, float tall, float strength = 1);
    void stamp_disc(const std::string& sign, bool grey, float x, float y, float strength = 1);
    void stamp_level();
    void stamp_top();
    bool numbered() const { return std::any_of(scene->layout->order.begin(), scene->layout->order.end(), [](const level_layout::Number& n) { return !n.at.empty(); }); }
    bool carded() const { return board.card.w > 0; }
    const level_layout::Place& place(const Piece& p, const Scene& s) const { return board.places[&p - s.layout->pieces.data()]; }
    std::array<float, 2> on(const Piece& p, float x, float z, const Scene& s) const {
        const level_layout::Place& o = place(p, s);
        const Rect to = panel();
        return {to.x + o.x + x * o.scale, to.y + o.z + z * o.scale};
    }
    std::array<float, 2> on(const Piece& p, float x, float z) const { return on(p, x, z, *scene); }
    template <class At> std::array<float, 2> on(const Piece& p, const At& at, const Scene& s) const { return on(p, at[0], p.front ? -at[1] : at[2], s); }
    std::array<float, 2> on(const Piece& p, const level_layout::Points& at) const { return on(p, board.of(at)[0], board.of(at)[1]); }
    enum class Left { None, Later, Now };
    Left left(const Mark& m) const;
    std::vector<bool> met() const {
        std::vector<bool> out;
        for (const lm::When& when : scene->map.asked) out.push_back(hud.state.holds(when));
        return out;
    }
    const Piece* found(int piece) const {
        const Piece& p = scene->layout->pieces[piece];
        const Room* r = scene->placed(p.room);
        return r && open(*r) ? &p : nullptr;
    }
    bool shut(const Room& r, const Mark& m) const;
    std::array<float, 4> bar(float x, float y, float angle, float half) const;
    void draw_bars(Canvas& c, const std::vector<std::array<float, 4>>& all, float ox, float oy, float thick) const;
    ImagePtr disc(const std::string& sign, bool grey) const;
    ImagePtr point(uint32_t colour) const;
    ImagePtr arrow() const;
    ImagePtr word(const std::string& s, int rows) const;

    ImagePtr icon(const std::string& name) const { return scene->art.get(name); }
    ImagePtr star(const Mark& m, bool got) const {
        const size_t i = kStars.find(m.colour);
        return icon("GoalStar.0" + std::to_string(got ? (i == kStars.npos ? 0 : i) : 6));
    }
    ImagePtr looking(const ImagePtr& b, Look look) const;
    Rect box(float x, float y, float width, float high) const { return {x * unit, y * unit, width * unit, high * unit}; }
    Rect panel() const { return box(kMargin + 16, kBoardY + 14, at.right() - kMargin - 32, at.bottom() - kBoardY - 52); }
    Rect room_panel(bool whole) const {
        const Rect to = panel(), c = board.card;
        return whole ? to : Rect{to.x + c.x + 4 * unit, to.y + c.y + 4 * unit, c.w - 8 * unit, c.h - 8 * unit};
    }
    float mario_y() const { return here->map->side ? 0 : hud.state.y(); }
    float mario_z() const { return here->map->side ? -hud.state.y() : hud.state.z(); }

    level_layout::Page board;
    ImagePtr level, stamped_level;
    PlanPtr room, stamped_room, before, other;
    const Room *here = nullptr;
    bool known = false, off_map = false, healing = false, large = false, healed = false, asked = false;
    std::string map, room_key, level_key;
    int storey = 0, building = -1;
    size_t stamped = 0;
    unsigned changes = ~0u, touched = ~0u;
    const Piece* stands = nullptr;
    float stays = 0;
    double looked = 0, turned = 0;
    float mx = kLost, mz = 0, fade = 1, waited = 0;
    bool offered[3] = {};
    std::vector<Marker> markers, people;
    std::vector<Person> stood;
    std::vector<Stamp> stamps;
    std::vector<std::array<float, 4>> gates, bars, level_bars;
    std::vector<std::array<float, 2>> ends, dots;
    mutable std::unordered_map<uint64_t, ImagePtr> dark, grey, lit;
    mutable std::map<int, ImagePtr> numbers;
    mutable std::map<std::pair<std::string, bool>, ImagePtr> discs;
    mutable std::map<uint32_t, ImagePtr> points;
    mutable ImagePtr triangle;
    mutable std::map<std::string, ImagePtr> words;
    std::vector<Stamp> name;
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
    for (const level_layout::Shape& o : s->layout->shapes) asked.push_back(o.when);
    for (const level_layout::Icon& o : s->layout->icons) asked.push_back(o.when);
    for (const level_layout::Way& o : s->layout->ways) asked.push_back(o.when);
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
    std::sort(kinds.begin(), kinds.end());
    kinds.erase(std::unique(kinds.begin(), kinds.end()), kinds.end());
    if (!s->settle()) return nullptr;
    for (const level_layout::Name& n : s->layout->names) {
        const std::string text = lm::words(from.game, messages(from.game, from.language), n.file, n.label);
        s->names.push_back(line(text, n.line));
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
            name.push_back({l.image, {}, {x - whole.inset / 2 * high - wide / 2, cy - high / 2, wide, high}});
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
    off_map = false;
    looked = 0;
    turned = seconds();
    mx = kLost;
    if (now && hud.seen.insert(now->map->id).second) hud.source.remember(course, hud.seen);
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
    game = box(at.right() - 2 * kRound - 10, kMargin + 10, kRound, kRound);
}

void Page::plans() {
    const bool wanted = hud.large, needed = here && (wanted || carded());
    const std::vector<bool> met = this->met();
    std::string key = needed ? (wanted ? "+" : "-") + here->map->id : "";
    for (size_t i = 0; i < scene->layout->shapes.size() && needed; i++)
        if (scene->is(scene->layout->pieces[scene->layout->shapes[i].piece].room, *here)) key += met[i] ? '1' : '0';
    for (size_t i = met.size() - scene->layout->ways.size(); i < met.size() && needed; i++) key += met[i] ? '1' : '0';
    if (room_key != key) {
        room_key = key;
        building = -1;
        if (needed) {
            storey = scene->of(*here).storey(hud.state.x(), mario_y(), mario_z(), 0, 0);
            picture(
                *here, storey, wanted,
                [this, key, wanted](PlanPtr p) {
                    if (key != room_key) return;
                    large = wanted;
                    stand(std::move(p));
                },
                [this] { failed = true; });
        } else if (here) {
            large = false;
            stand(nullptr);
        }
    }
    std::string k = here ? here->map->id : "";
    std::vector<bool> seen;
    for (const Room& r : scene->rooms) {
        seen.push_back(open(r));
        k += seen.back() ? '1' : '0';
    }
    for (const bool b : met) k += b ? '1' : '0';
    if (k == level_key) return;
    level_key = k;
    const auto self = shared_from_this();
    hud.run(
        self,
        [self, s = scene, r = here, seen, met, k]() -> std::function<void()> {
            const ImagePtr p = self->ground(*s, r, seen, met);
            return [self, p, k] {
                if (k == self->level_key) self->level = p;
            };
        },
        [self] { self->failed = true; });
}

ImagePtr Page::ground(const Scene& s, const Room* present, const std::vector<bool>& seen, const std::vector<bool>& met) const {
    const Rect to = panel();
    const int colour = area(course);
    Raster out((int)to.w, (int)to.h);
    const auto known = [&](const char* name) {
        const Room* r = s.placed(name);
        return r && seen[r->index];
    };
    std::vector<Rect> cards;
    for (size_t i = 1; i < board.sheets.size(); i++)
        if (std::any_of(s.layout->pieces.begin(), s.layout->pieces.end(), [&](const Piece& p) { return p.sheet == (int)i && known(p.room); })) cards.push_back(board.sheets[i].paper);
    if (carded()) cards.push_back(board.card);
    for (const Rect& r : cards) level_plan::polygon(out, {{r.x, r.y}, {r.right(), r.y}, {r.right(), r.bottom()}, {r.x, r.bottom()}}, level_layout::kPaper, colour, unit);
    const auto inside = [&](level_layout::Points all) {
        for (auto& p : all) p = {p[0] - to.x, p[1] - to.y};
        return all;
    };
    const auto more = [&](bool over) {
        additions(out, *s.layout, met, over, false, [&](const Piece& p, level_layout::Points& all) {
            if (!known(p.room)) return 0.0f;
            for (auto& a : all) a = on(p, a[0], a[1], s);
            all = inside(all);
            return place(p, s).scale;
        });
        for (const Way& w : s.ways)
            if (w.join->style == Join::Passage && level_plan::above(w.join->line) == over && w.at[0] && w.at[1] && seen[w.room[0]->index] && seen[w.room[1]->index])
                level_plan::line(out, inside(path(s, w)), w.join->line, w.join->wide * place(s.piece(*w.room[0], *w.at[0]), s).scale, colour, .8f * unit);
    };
    more(false);
    for (const Piece& p : s.layout->pieces)
        if (const Room* r = s.placed(p.room); p.drawn && r && seen[r->index]) level_plan::lay(out, *r, p, place(p, s), colour, s.usual, .8f * unit, r == present);
    more(true);
    return out.take();
}

void Page::additions(Raster& out, const level_layout::Level& level, const std::vector<bool>& met, bool over, bool close, const std::function<float(const Piece&, level_layout::Points&)>& place) const {
    const int colour = area(course);
    for (size_t i = 0; i < level.shapes.size(); i++) {
        const level_layout::Shape& o = level.shapes[i];
        level_layout::Points all = o.points;
        if ((o.style == o.Under) == over || (close ? o.fill == level_layout::kPaper : o.close) || !place(level.pieces[o.piece], all)) continue;
        if (met[i]) level_plan::polygon(out, all, o.fill, colour, o.style == o.Patch ? 0 : .8f * unit);
        else if (o.style == o.Dotted) all.push_back(all[0]), level_plan::line(out, all, level_layout::Dots, 0, colour, .7f * unit);
    }
    for (size_t i = 0; i < level.ways.size(); i++) {
        const level_layout::Way& o = level.ways[i];
        level_layout::Points all = o.points;
        const float k = level_plan::above(o.line) == over && met[level.shapes.size() + level.icons.size() + i] ? place(level.pieces[o.piece], all) : 0;
        if (k) level_plan::line(out, all, o.line, o.wide * k, colour, .8f * unit);
    }
}

Page::Left Page::left(const Mark& m) const {
    if (m.at[1] <= kNowhere || hud.state.flag(m.flag)) return Left::None;
    if (hud.state.holds(m.when)) return Left::Now;
    bool first = true;
    for (const Room& r : scene->rooms)
        for (const Mark& o : r.map->marks) {
            if (&o == &m) first = false;
            if (o.flag == m.flag && (o.kind == m.kind || (uncoloured(o) && uncoloured(m))) && &o != &m && (first || hud.state.holds(o.when))) return Left::None;
        }
    return Left::Later;
}

std::vector<std::array<float, 2>> Page::path(const Scene& s, const Way& w) const {
    const Piece& from = s.piece(*w.room[0], *w.at[0]);
    std::vector<std::array<float, 2>> out{on(from, w.at[0]->at, s)};
    for (const auto& v : board.of(w.join->via)) out.push_back(on(from, v[0], v[1], s));
    out.push_back(on(s.piece(*w.room[1], *w.at[1]), w.at[1]->at, s));
    return out;
}

void Page::picture(const Room& r, int which, bool whole, std::function<void(PlanPtr)> take, std::function<void()> refused) {
    const auto self = shared_from_this();
    hud.run(
        self,
        [self, s = scene, &r, which, whole, met = met(), view = room_panel(whole), take = std::move(take)]() -> std::function<void()> {
            auto p = std::make_shared<Plan>(level_plan::room_plan(r, s->of(r), which, area(self->course), s->usual, view.w, view.h, self->unit));
            Raster full(p->image->w, p->image->h);
            for (const bool over : {false, true}) {
                self->additions(full, *s->layout, met, over, true, [&](const Piece& o, level_layout::Points& all) {
                    if (!o.whole() || o.front || !s->is(o.room, r)) return 0.0f;
                    for (auto& a : all) a = {p->px(a[0]), p->py(a[1])};
                    return p->scale;
                });
                if (!over) full.image(*p->image, 0, 0, (float)p->image->w, (float)p->image->h);
            }
            p->image = full.take();
            if (p->image->w > view.w + 1 || p->image->h > view.h + 1) {
                Raster back = whole ? Raster(*self->back) : Raster(self->w, self->h);
                if (!whole) back.fill(back.mask({{{view.x, view.right(), view.right()}, {view.y, view.y, view.bottom()}}, {{view.x, view.right(), view.x}, {view.y, view.bottom(), view.bottom()}}}, 2), level_plan::kCardPaper);
                p->edges = level_plan::edges(back, view.x, view.y, view.w, view.h, kFadeEdge * self->unit);
            }
            return [take, p] { take(p); };
        },
        [self, refused = std::move(refused)] { refused(); });
}

void Page::stand(PlanPtr p) {
    room = std::move(p);
    before = other = nullptr;
    fade = 1;
    mx = kLost;
    stood.clear();
}

void Page::climb(float dt) {
    if (!here || !room || room->of != here) return;
    if (fade < 1) {
        fade = std::min(1.0f, fade + dt / kStoreyFade);
        if (fade == 1) other = std::move(before);
        if (fade == 1) before = nullptr;
    }
    const Storeys& g = scene->of(*here);
    if (g.cuts().empty() || !hud.state.placed()) return;
    const int now = g.storey(hud.state.x(), mario_y(), mario_z(), storey, Storeys::kSlack);
    waited = now == storey ? 0 : waited + dt;
    if (waited >= kStoreyWait) {
        storey = now;
        waited = 0;
    }
    if (fade < 1 || storey == room->storey) return;
    if (other && other->of == here && other->storey == storey) {
        before = room;
        room = std::move(other);
        other = nullptr;
        fade = 0;
    } else if (building < 0) {
        other = nullptr;
        building = storey;
        const Room* of = here;
        picture(
            *here, storey, large,
            [this, of](PlanPtr p) {
                if (here != of) return;
                building = -1;
                other = std::move(p);
            },
            [this, of] {
                if (!room || here != of || room->of != of) return;
                building = -1;
                storey = room->storey;
                waited = -kStoreyAgain;
            });
    }
}

size_t Page::now() const {
    const State& s = hud.state;
    size_t k = hud.pressed + 2;
    const auto add = [&](size_t v) { k = 31 * k + v; };
    for (const bool b : hud.shown) add(b);
    for (const Room& r : scene->rooms) {
        for (const Mark& o : r.map->marks) add(s.flag(o.flag) + 2 * s.holds(o.when));
        for (const lm::Pipe& o : r.map->pipes) add(s.holds(o.when));
        for (const lm::Pipe& o : r.map->bars) add(s.holds(o.when));
        add(sought(r));
        add(heals(r));
    }
    for (const bool b : met()) add(b);
    for (const lm::Toad& t : scene->map.toads) add(s.holds(t.when));
    for (const int f : scene->map.cards) add(s.flag(f));
    add(s.flag(scene->map.bigStar));
    return k;
}

ImagePtr Page::extra(char kind) const {
    if (kind == level_layout::kSaveBlock) return icon(kSave);
    if (kind != level_layout::kCutButton) return icon(sign(kind));
    constexpr float kRound = 48, kMiddle = 68;
    const button_pictures::Look look = button_pictures::look();
    if (button && button_key == look.key) return button;
    button_key = look.key;
    const std::string& name = look.names[button_pictures::kY];
    const button_art::Picture p = button_art::draw(button_art::Ground::Sticker, kMiddle, kMiddle, kRound, button_art::mark_of(name.empty() ? "Y" : name, look.style), look.style);
    return button = Image::straight(p.width, p.height, p.rgba);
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

Marker* Page::put(std::vector<Marker>& all, const ImagePtr& icon, const float (&at)[3], float tall, Foot foot, bool there, bool alone) const {
    if (!icon || at[1] <= kLost) return nullptr;
    const Plan& p = *room;
    const Storeys& g = scene->of(*p.of);
    const float w = (float)p.image->w, h = (float)p.image->h, px = p.px(at[0]), py = p.py(at[2]);
    const bool off = px < 0 || px > w || py < 0 || py > h, faint = off || g.hides(p, at[0], at[1], at[2]), faint_before = before ? off || g.hides(*before, at[0], at[1], at[2]) : faint;
    float x = px, y = py;
    if (foot == Foot::Pin) {
        x -= .1f * tall * icon->w / icon->h;
        y -= .45f * tall;
    }
    if (off) {
        x = within(x, tall / 2, w);
        y = within(y, tall / 2, h);
    }
    const int storey = g.storey(at[0], at[1], at[2], 0, 0);
    auto k = std::find_if(all.begin(), all.end(), [&](const Marker& o) {
        return !alone && !o.alone && o.icon == icon && o.storey == storey && std::hypot(o.first_x - x, o.first_y - y) < kHidden * tall;
    });
    if (k == all.end()) {
        k = all.emplace(k);
        k->icon = icon;
        k->tall = tall;
        k->first_x = x;
        k->first_y = y;
        k->storey = storey;
        k->faint = k->faint_before = true;
        k->alone = alone;
        k->n = 0;
    }
    if (there) {
        k->n++;
        k->x += (x - k->x) / k->n;
        k->y += (y - k->y) / k->n;
        k->faint &= faint;
        k->faint_before &= faint_before;
    }
    return &*k;
}

void Page::mark() {
    const Plan& p = *room;
    const float u = unit;
    const State& now = hud.state;
    const bool all = hud.source.all;
    markers.clear();
    bars.clear();
    for (const Mark& m : p.of->map->marks) {
        const bool there = now.holds(m.when), got = now.flag(m.flag), left = there && !got;
        const auto add = [&](const ImagePtr& b, float tall, Foot foot, bool is) { return put(markers, b, m.at, tall * u, foot, is); };
        if (uncoloured(m)) {
            const Left is = this->left(m);
            if (is == Left::None || !hud.shown[1]) continue;
            if (Marker* k = put(markers, icon(kSpot), m.at, kPin * u, Foot::Middle, true, true)) {
                k->spot = true;
                k->faint |= is == Left::Later;
                k->faint_before |= is == Left::Later;
            }
        } else if (m.kind == lm::Exit) {
            int end = 0;
            const Way* w = scene->way(*p.of, m, end);
            if (shut(*p.of, m)) bars.push_back(bar(p.px(m.at[0]), p.py(m.at[2]), m.angle, 4.5f * p.scale));
            if (!there) continue;
            const Room* to = w ? w->room[1 - end] : scene->room(m.to);
            if (!w && to) continue;
            if (w && open(*to) && !*w->join->sign && !numbered()) continue;
            const ImagePtr b = !w ? icon(kExit) : disc(open(*to) ? (*w->join->sign ? w->join->sign : std::to_string(scene->number(*to))) : "?", !open(*to));
            Marker* k = put(markers, b, m.at, (w ? kDisc + 4 : 26) * u, Foot::Middle, true, true);
            if (!k) continue;
            if (!w) k->turn = 135 - std::floor(m.angle / 45 + .5f) * 45;
            k->exit = true;
            signs(m.at, Marker(*k));
        } else if (m.kind == lm::Thing) add(icon(kUnknown), 54, Foot::Pin, left && hud.shown[2] && all);
        else if (m.kind == lm::Star) {
            if (Marker* k = add(star(m, got), 44, Foot::Middle, got ? there : all && this->left(m) != Left::None)) k->faint |= !there, k->faint_before |= !there;
        }
        else if (m.kind == lm::Save) {
            if (Marker* k = add(icon(kSave), 32, Foot::Middle, there)) k->rimmed = k->lit = true;
        } else if (m.kind == lm::Bonus) add(icon(kBonus), 54, Foot::Pin, left);
        else if (m.kind == lm::Hiding) add(icon(level_art::icon(m.colour)), 60, Foot::Pin, there && hud.shown[0] && all);
        else if (m.kind == lm::Site) add(icon(sign(m.colour)), kSignTall, Foot::Middle, there);
        else if (m.kind == lm::Find) add(icon(sign(m.colour)), kSignTall, Foot::Middle, left && all && hud.shown[2]);
    }
    for (size_t i = 0; i < scene->layout->letters.size(); i++) {
        const level_layout::Letter& l = scene->layout->letters[i];
        const auto same = [&](const level_layout::Letter& o) { return !strcmp(o.sign, l.sign) && !strcmp(scene->layout->pieces[o.piece].room, scene->layout->pieces[l.piece].room) && std::hypot(o.at[0] - l.at[0], o.at[2] - l.at[2]) < 4; };
        if (!scene->is(scene->layout->pieces[l.piece].room, *p.of) || std::any_of(scene->layout->letters.begin(), scene->layout->letters.begin() + (long)i, same)) continue;
        if (Marker* m = put(markers, disc(l.sign, false), {l.at[0], l.at[1], l.at[2]}, (kDisc + 4) * u, Foot::Middle, true, true)) m->exit = true;
    }
    const std::vector<bool> met = this->met();
    for (size_t i = 0; i < scene->layout->icons.size(); i++) {
        const level_layout::Icon& o = scene->layout->icons[i];
        if (o.kind == level_layout::kStarAtSea || !met[scene->layout->shapes.size() + i] || !scene->is(scene->layout->pieces[o.piece].room, *p.of)) continue;
        const bool save = o.kind == level_layout::kSaveBlock;
        if (Marker* m = put(markers, extra(o.kind), {o.x, kAbove, o.z}, (save ? 32 : kSignTall) * u, Foot::Middle)) m->rimmed = m->lit = save;
    }
    std::erase_if(markers, [](const Marker& k) { return !k.n; });
    spread(markers, [](const Marker& k) { return k.spot; });
    std::stable_sort(markers.begin(), markers.end());
    gates.clear();
    ends.clear();
    dots.clear();
    for (const lm::Pipe& k : p.of->map->bars)
        if (now.holds(k.when)) gates.push_back({p.px(k.from[0]), p.py(k.from[2]), p.px(k.to[0]), p.py(k.to[2])});
    for (const lm::Pipe& k : p.of->map->pipes) {
        if (!now.holds(k.when)) continue;
        const float x = p.px(k.from[0]), y = p.py(k.from[2]), dx = p.px(k.to[0]) - x, dy = p.py(k.to[2]) - y;
        ends.insert(ends.end(), {{x, y}, {x + dx, y + dy}});
        const int n = (int)(std::hypot(dx, dy) / (11 * u));
        for (int j = 1; j < n; j++) dots.push_back({x + dx * j / n, y + dy * j / n});
    }
}

void Page::signs(const float (&door)[3], const Marker& exit) {
    const float tall = kSignTall * unit, gap = kSignGap * unit, up = (exit.tall + tall) / 2 + gap;
    std::vector<Marker> row;
    float wide = -gap;
    for (const Mark& m : room->of->map->marks) {
        const ImagePtr b = m.kind == lm::Door && std::equal(m.at, m.at + 3, door) && hud.state.holds(m.when) ? icon(sign(m.colour)) : nullptr;
        if (!b) continue;
        Marker& k = row.emplace_back();
        k.icon = b;
        k.tall = tall;
        k.faint = exit.faint;
        k.faint_before = exit.faint_before;
        k.alone = true;
        k.y = exit.y + (exit.y < up + tall / 2 ? up : -up);
        wide += k.wide() + gap;
    }
    float x = std::max(0.0f, std::min(room->image->w - wide, exit.x - wide / 2));
    for (Marker& k : row) {
        k.x = x + k.wide() / 2;
        x += k.wide() + gap;
    }
    markers.insert(markers.end(), row.begin(), row.end());
}

void Page::crowd() {
    people.clear();
    healing = false;
    if (room->of != here) return;
    const State& now = hud.state;
    const double time = seconds();
    std::vector<Person> was;
    was.swap(stood);
    const auto stand = [&](const ImagePtr& b, float x, float y, float z, float tall, Foot foot) {
        Person who{b, x, z, was.empty() ? 0 : time};
        const auto same = std::find_if(was.begin(), was.end(), [&](const Person& o) { return o.icon == b && std::hypot(o.x - x, o.z - z) * room->scale < 2 * unit; });
        if (same != was.end()) {
            who = *same;
            same->icon = nullptr;
        }
        stood.push_back(who);
        return put(people, b, {who.x, y, who.z}, tall * unit, foot, true, time - who.since < kSettled);
    };
    const auto heal = [&](float x, float y, float z) {
        healing = true;
        if (Marker* k = stand(icon(kHeart), x, y, z, kHeartTall, Foot::Middle)) k->rimmed = true;
    };
    for (int i = 0; i < now.people(); i++) {
        const std::string who = now.person(i);
        float x = now.person_at(i, 0), y = now.person_at(i, 1), z = now.person_at(i, 2);
        if (here->map->side && y > kLost) {
            z = -y;
            y = 0;
        }
        if (hud.shown[0]) stand(icon(sign(*here, who)), x, y, z, 60, Foot::Pin);
        if (healer(who)) heal(x, y, z);
    }
    for (const Mark& m : here->map->marks)
        if (hud.shown[0] && m.kind == lm::Standing && now.holds(m.when)) stand(icon(sign(m.colour)), m.at[0], m.at[1], m.at[2], 60, Foot::Pin);
    for (const lm::Healing& h : here->map->healing)
        if (h.at[1] > kNowhere && now.holds(h.when)) heal(h.at[0], h.at[1], h.at[2]);
    std::stable_sort(people.begin(), people.end());
}

void Page::show(Canvas& c, const Marker& k, float ox, float oy) const {
    const float x = ox + k.x, y = oy + k.y, strength = lerp(k.faint_before ? kFaint : 1, k.faint ? kFaint : 1, fade);
    const auto put = [&](const ImagePtr& b, float px, float py, float tall, float strength) {
        const float wide = tall * b->w / b->h;
        if (k.turn != 0) c.turned(b, px, py, wide, tall, k.turn, false, faded(strength));
        else c.image(b, {px - wide / 2, py - tall / 2, wide, tall}, faded(strength));
    };
    if (k.spot || k.rimmed) put(looking(k.icon, Look::Dark), x, y, k.tall + kPin * .22f * unit, strength * strength);
    put(looking(k.icon, k.lit ? Look::Lit : Look::Plain), x, y, k.tall, strength);
    const int step = room->of == here && !scene->of(*here).cuts().empty() ? (k.storey > room->storey) - (k.storey < room->storey) : 0;
    if (step && k.spot) c.turned(arrow(), x + .55f * k.tall, y + .4f * k.tall, 18 * unit, 18 * unit, step > 0 ? 0 : 180, false, faded(1));
    if (k.n < 2) return;
    ImagePtr& number = numbers[k.n];
    if (!number) number = label(std::to_string(k.n), 34 * unit, 0xFFFFFF, 0).image;
    if (number) put(number, x + 20 * unit, y + 17 * unit, 34 * unit, strength);
}

void Page::draw_room(Canvas& c, float dt) {
    const Plan& p = *room;
    const float u = unit, w = (float)p.image->w, h = (float)p.image->h;
    const Rect panel = room_panel(large);
    if (hud.state.placed() && p.of == here) {
        const float x = within(p.px(hud.state.x()), 0, w), y = within(p.py(mario_z()), 0, h), k = mx == kLost ? 1 : std::min(1.0f, dt * 12);
        mx = mx == kLost ? x : lerp(mx, x, k);
        mz = k == 1 ? y : lerp(mz, y, k);
    }
    const float seen_x = mx == kLost ? w / 2 : mx, seen_y = mx == kLost ? h / 2 : mz;
    const float left = -slide(seen_x - panel.w / 2, w - panel.w), top = -slide(seen_y - panel.h * .55f, h - panel.h), ox = panel.x + left, oy = panel.y + top;
    c.push_clip(panel);
    if (before) c.image(before->image, {ox, oy, (float)before->image->w, (float)before->image->h});
    c.image(p.image, {ox, oy, w, h}, before ? faded(fade) : kWhite);
    c.pop_clip();
    draw_bars(c, gates, ox, oy, u);
    draw_bars(c, bars, ox, oy, u);
    crowd();
    c.push_clip(panel);
    const auto points = [&](const std::vector<std::array<float, 2>>& all, float wide, uint32_t colour) {
        for (const auto& a : all) c.image(point(colour), {ox + a[0] - wide / 2, oy + a[1] - wide / 2, wide, wide});
    };
    points(ends, 20 * u, 0xFFFFFF);
    points(ends, 14 * u, level_plan::kPath);
    points(dots, 9 * u, 0xFFFFFF);
    points(dots, 5.2f * u, level_plan::kPath);
    const auto over = std::find_if(markers.begin(), markers.end(), [](const Marker& k) { return k.spot || k.exit; });
    for (auto k = markers.begin(); k != over; ++k) show(c, *k, ox, oy);
    for (const Marker& k : people) show(c, k, ox, oy);
    for (auto k = over; k != markers.end(); ++k) show(c, *k, ox, oy);
    if (p.edges[0]) {
        const float pad = 15 * u;
        const auto edge = [&](const ImagePtr& b, float x, float y, float hidden) {
            if (hidden > 0) c.image(b, {panel.x + x, panel.y + y, (float)b->w, (float)b->h}, faded(std::min(1.0f, hidden / (40 * u))));
        };
        edge(p.edges[0], 0, 0, -left - pad);
        edge(p.edges[1], panel.w - p.edges[1]->w, 0, w + left - panel.w - pad);
        edge(p.edges[2], 0, 0, -top - pad);
        edge(p.edges[3], 0, panel.h - p.edges[3]->h, h + top - panel.h - pad);
    }
    for (size_t i = 0; i < scene->names.size(); i++) {
        const level_layout::Name& n = scene->layout->names[i];
        if (scene->names[i].empty() || !scene->is(scene->layout->pieces[n.piece].room, *p.of)) continue;
        const auto& at = board.of(n.at);
        if (const ImagePtr b = word(scene->names[i], n.rows)) c.image(b, {ox + p.px(at[0]) - b->w / 2.0f, oy + p.py(at[1]) - b->h / 2.0f, (float)b->w, (float)b->h});
    }
    c.pop_clip();
    if (mx == kLost) return;
    const ImagePtr b = icon(kMario);
    const float tall = kMarioTall * u, wide = tall * b->w / b->h;
    c.image(b, {ox + mx - wide / 2, oy + mz - tall * .9f, wide, tall});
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

Stamp* Page::stamp(const ImagePtr& b, float x, float y, float tall, float ax, Look look) {
    if (!b) return nullptr;
    const float wide = tall * b->w / b->h;
    stamps.push_back({looking(b, look), {0, 0, (float)b->w, (float)b->h}, {x - wide * ax, y - tall / 2, wide, tall}, look == Look::Grey ? 0x96FFFFFF : kWhite, 0});
    return &stamps.back();
}

void Page::stamp_rimmed(const ImagePtr& b, float x, float y, float tall, float strength) {
    if (Stamp* s = stamp(b, x, y, tall * 1.22f, .5f, Look::Dark)) s->tint = faded(strength * strength);
    if (Stamp* s = stamp(b, x, y, tall)) s->tint = faded(strength);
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

ImagePtr Page::point(uint32_t colour) const {
    ImagePtr& made = points[colour];
    if (!made) {
        Raster b(32, 32);
        b.fill(b.mask({{{16, 16, 16}, {16, 16, 16}}}, 15.5f), colour);
        made = b.take();
    }
    return made;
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

ImagePtr Page::word(const std::string& s, int rows) const {
    ImagePtr& made = words[s];
    if (made) return made;
    const auto one = [&](const std::string& part) { return label(part, 30 * unit, kBrown, kBrown, kTextLight).image; };
    size_t cut = std::string::npos;
    for (size_t i = s.find(' '); rows > 1 && i != std::string::npos; i = s.find(' ', i + 1))
        if (cut == std::string::npos || std::max(i, s.size() - i) < std::max(cut, s.size() - cut)) cut = i;
    if (cut == std::string::npos) return made = one(s);
    const ImagePtr a = one(s.substr(0, cut)), b = one(s.substr(cut + 1));
    if (!a || !b) return made = a ? a : b;
    const int wide = std::max(a->w, b->w), step = a->h * 4 / 5;
    Raster both(wide, step + b->h);
    both.image(*a, (wide - a->w) / 2.0f, 0, (float)a->w, (float)a->h);
    both.image(*b, (wide - b->w) / 2.0f, (float)step, (float)b->w, (float)b->h);
    return made = both.take();
}

bool Page::shut(const Room& r, const Mark& m) const {
    int end = 0;
    return !hud.state.holds(m.when) && scene->way(r, m, end) && std::none_of(r.map->marks.begin(), r.map->marks.end(), [&](const Mark& o) {
        return o.kind == lm::Exit && o.to == m.to && hud.state.holds(o.when);
    });
}

std::array<float, 4> Page::bar(float x, float y, float angle, float half) const {
    const float a = angle * 3.14159265f / 180, dx = half * std::cos(a), dy = -half * std::sin(a);
    return {x - dx, y - dy, x + dx, y + dy};
}

void Page::draw_bars(Canvas& c, const std::vector<std::array<float, 4>>& all, float ox, float oy, float thick) const {
    for (const auto& [wide, colour] : {std::pair{11 * thick, 0xFFFFFFu}, std::pair{6 * thick, level_plan::kPath}})
        for (const auto& g : all) {
            const float dx = g[2] - g[0], dy = g[3] - g[1], far = std::hypot(dx, dy);
            ImagePtr& plain = points[colour | 1u << 31];
            if (!plain) {
                Raster b(2, 2);
                b.fill(b.mask({{{0, 2, 2}, {0, 0, 2}}, {{0, 2, 0}, {0, 2, 2}}}), colour);
                plain = b.take();
            }
            c.turned(plain, ox + (g[0] + g[2]) / 2, oy + (g[1] + g[3]) / 2, far + wide, wide, std::atan2(dy, dx) * 180 / 3.14159265f, false);
        }
}

void Page::stamp_disc(const std::string& sign, bool grey, float x, float y, float strength) {
    if (Stamp* t = stamp(disc(sign, grey), x, y, kDisc * unit)) t->tint = faded(strength);
}

void Page::stamp_level() {
    const float u = unit;
    const State& now = hud.state;
    struct Dot {
        float x, y, tall, strength;
    };
    std::vector<Dot> dots;
    std::set<int> waiting;
    for (const level_layout::Number& n : scene->layout->order) {
        const Room& r = *scene->placed(n.room);
        if (n.at.empty() || !open(r)) continue;
        const auto at = on(scene->first(r), n.at);
        stamp_disc(std::to_string(scene->number(r)), false, at[0], at[1]);
    }
    if (carded() && here && numbered()) stamp_disc(std::to_string(scene->number(*here)), false, panel().x + board.card.x + 32 * u, panel().y + board.card.y + 32 * u);
    for (const Way& w : scene->ways) {
        const Join& j = *w.join;
        std::array<float, 2> at[2];
        bool seen[2], closed = false;
        for (int k = 0; k < 2; k++) {
            seen[k] = w.at[k] && open(*w.room[k]);
            if (!w.at[k]) continue;
            const Piece& p = scene->piece(*w.room[k], *w.at[k]);
            at[k] = on(p, w.at[k]->at, *scene);
            if (seen[k] && w.at[k]->kind == lm::Exit && shut(*w.room[k], *w.at[k])) {
                closed = true;
                bars.push_back(bar(at[k][0], at[k][1], w.at[k]->angle, 4.5f * place(p, *scene).scale));
            }
        }
        const float strength = closed ? .5f : 1;
        if (seen[0] && seen[1] && j.style != Join::Apart && std::hypot(at[1][0] - at[0][0], at[1][1] - at[0][1]) < 2.2f * kDisc * u) {
            const auto way = path(*scene, w);
            const size_t i = (way.size() - 1) / 2;
            if (*j.sign) stamp_disc(j.sign, false, way.size() % 2 ? way[i][0] : (way[i][0] + way[i + 1][0]) / 2, way.size() % 2 ? way[i][1] : (way[i][1] + way[i + 1][1]) / 2, strength);
            continue;
        }
        for (int k = 0; k < 2; k++) {
            const bool found = open(*w.room[1 - k]);
            if (seen[k] && (*j.sign || !found)) stamp_disc(found ? j.sign : "?", !found, at[k][0], at[k][1], strength);
        }
    }
    for (const level_layout::Letter& l : scene->layout->letters)
        if (const Piece* p = found(l.piece)) {
            const auto at = on(*p, l.at, *scene);
            stamp_disc(l.sign, false, at[0], at[1]);
        }
    const std::vector<bool> met = this->met();
    for (size_t k = 0; k < scene->layout->icons.size(); k++) {
        const level_layout::Icon& i = scene->layout->icons[k];
        const Piece* p = i.level && met[scene->layout->shapes.size() + k] ? found(i.piece) : nullptr;
        if (!p) continue;
        const auto at = on(*p, i.x, i.z);
        if (i.kind == level_layout::kStarAtSea) {
            for (const Mark& m : scene->placed(p->room)->map->marks)
                if (const bool got = hud.state.flag(m.flag); m.kind == lm::Star && (got || hud.source.all)) stamp(star(m, got), at[0], at[1], 34 * u);
        } else stamp(extra(i.kind), at[0], at[1], 32 * u, .5f, i.kind == level_layout::kSaveBlock ? Look::Lit : Look::Plain);
    }
    for (const Room& r : scene->rooms) {
        if (!open(r)) continue;
        for (const Mark& m : r.map->marks) {
            if (m.at[1] <= kNowhere) continue;
            const Piece& p = scene->piece(r, m);
            const auto [x, y] = on(p, m.at, *scene);
            const bool got = now.flag(m.flag), there = now.holds(m.when);
            if (const Left is = uncoloured(m) ? left(m) : Left::None; is != Left::None && hud.shown[1]) {
                waiting.insert(m.flag);
                if (!scene->counted(m.flag, p)) dots.push_back({x, y, board.sheets[p.sheet].dot, is == Left::Now ? 1 : kFaint});
            } else if (m.kind == lm::Star && (got ? there : hud.source.all && left(m) != Left::None)) {
                if (Stamp* t = stamp(star(m, got), x, y, 34 * u); t && !there) t->tint = faded(kFaint);
            } else if (m.kind == lm::Find && m.colour == kBigStar && there && !got && hud.source.all) stamp(icon(sign(m.colour)), x, y, 34 * u);
            else if (m.kind == lm::Save && there) stamp(icon(kSave), x, y, 26 * u, .5f, Look::Lit);
            else if (m.kind == lm::Site && there) stamp(icon(sign(m.colour)), x, y, 32 * u);
            else if (m.kind == lm::Standing && there && hud.shown[0]) stamp(icon(sign(m.colour)), x, y, 44 * u);
            else if (m.kind == lm::Exit && there && !scene->room(m.to)) {
                const float turn = 135 - std::floor(m.angle / 45 + .5f) * 45;
                if (Stamp* t = stamp(icon(kExit), x, y, 28 * u)) t->turn = turn;
            }
        }
    }
    for (const level_layout::Count& n : scene->layout->counts) {
        const Piece* p = found(n.piece);
        if (!p) continue;
        const auto at = on(*p, n.at);
        const auto left = std::count_if(n.spots.begin(), n.spots.end(), [&](int f) { return waiting.count(f); });
        if (!left) continue;
        stamp_rimmed(icon(kSpot), at[0], at[1], 38 * u);
        stamp(label(std::to_string(left), 28 * u, kBrown, kBrown, kTextLight).image, at[0], at[1], 28 * u);
    }
    for (const level_layout::Text& t : scene->layout->texts)
        if (const Piece* p = found(t.piece)) {
            const auto at = on(*p, t.at);
            stamp(label(t.text, 30 * u, 0xFFFFFF, 0).image, at[0], at[1], 30 * u);
        }
    for (size_t i = 0; i < scene->names.size(); i++) {
        const level_layout::Name& name = scene->layout->names[i];
        const Piece* p = name.level && !scene->names[i].empty() ? found(name.piece) : nullptr;
        if (!p) continue;
        const auto at = on(*p, name.at);
        if (const ImagePtr b = word(scene->names[i], name.rows)) stamp(b, panel().x + within(at[0] - panel().x, b->w / 2.0f, panel().w), at[1], (float)b->h);
    }
    spread(dots, [](const Dot&) { return true; });
    for (const Dot& d : dots) stamp_rimmed(icon(kSpot), d.x, d.y, d.tall / 1.22f, d.strength);
}

void Page::stamp_top() {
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
    const auto words = [&](int got, int all) { return label(std::to_string(got) + "/" + std::to_string(all), kText * u, 0xFFFFFF, 0).image; };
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
            if (m.kind == lm::Star) stars.icons.push_back({star(m, now.flag(m.flag)), .85f});
    if (map.bigStar >= 0) stars.icons.push_back({icon(now.flag(map.bigStar) ? "PaintStar.0" + std::to_string(area(course)) : "PaintStar.07"), 1.1f});
    if (!stars.icons.empty()) cells.push_back(stars);
    for (Cell& k : cells) {
        std::erase_if(k.icons, [](const auto& i) { return !i.first; });
        for (const auto& [b, size] : k.icons) k.wide += std::max(k.filter < 0 ? 0 : kTall, kTall * size * b->w / b->h) + 4;
        if (k.text) k.wide += kText * k.text->w / k.text->h;
    }
    const float from = kMargin + kTitleWide + 20, room = game.x / u - from - kHang;
    float best = 0;
    size_t rows = 1, line = std::max<size_t>(1, cells.size());
    for (size_t n = 1; n <= 2; n++) {
        const size_t each = std::max<size_t>(1, (cells.size() + n - 1) / n);
        float wide = 1;
        for (size_t i = 0; i < cells.size(); i += each) {
            float row = -kApart;
            for (size_t k = i; k < std::min(cells.size(), i + each); k++) row += cells[k].wide + kApart;
            wide = std::max(wide, row);
        }
        const float k = std::min({room / wide, 124 / (n * (kTall + 6)), 1.25f});
        if (k > best) best = k, rows = n, line = each;
    }
    std::fill(filters.begin(), filters.end(), Rect{});
    float end = from;
    for (size_t i = 0; i < cells.size(); i++) {
        const size_t row = i / line;
        static float x;
        if (i % line == 0) x = from;
        const Cell& k = cells[i];
        const float y = kMargin + 64 + ((float)row - ((float)rows - 1) / 2) * (kTall + 6) * best;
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
            if (k.filter == 1 && !button) stamp_rimmed(b, (x + own / 2) * u, y * u, high * u);
            else stamp(b, (x + own / 2) * u, y * u - (button ? u : 0), high * u, .5f, look);
            x += own + 4 * best;
        }
        if (k.text) stamp(k.text, x * u, y * u, kText * best * u, 0);
        x = left + wide + kApart * best;
        end = std::max(end, left + wide);
    }
    free = {(end + 8) * u, 0, game.x - (end + 16) * u, (kBoardY - 8) * u};
}

void Page::draw(Canvas& c, float dt) {
    c.image(back, {0, 0, (float)w, (float)h});
    for (const Stamp& n : name) c.image(n.image, n.at);
    climb(dt);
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
        bars.clear();
        layout();
        if (!large) stamp_level();
        level_bars = std::move(bars);
        stamp_top();
        if (room) mark();
    }
    const Rect to = panel();
    if (!large) {
        c.image(level, {to.x, to.y, (float)level->w, (float)level->h});
        draw_bars(c, level_bars, 0, 0, .8f * unit);
    }
    for (const Stamp& t : stamps) {
        if (t.turn != 0) c.turned(t.image, t.at.cx(), t.at.cy(), t.at.w, t.at.h, t.turn, false, t.tint);
        else c.image(t.image, t.from, t.at, t.tint);
    }
    if (room) draw_room(c, dt);
    if (!large) draw_mario(c, dt);
    if (!hud.source.buttons) return;
    draw_round(c, game, hud.pressed == 3, true);
    draw_round(c, settings, hud.pressed == 4, false);
}

void Page::draw_mario(Canvas& c, float dt) {
    if (!here || !hud.state.placed()) return;
    const float y = here->map->side ? 0 : scene->of(*here).height(hud.state.x(), mario_y(), mario_z());
    const Piece* now = &scene->piece(*here, hud.state.x(), y, mario_z());
    if (now->whole()) now = &scene->first(*here);
    stays = now == stands ? 0 : stays + dt;
    if (!stands || !scene->is(stands->room, *here) || stays >= kStoreyWait) {
        stands = now;
        stays = 0;
    }
    const auto at = on(*stands, std::array{hud.state.x(), mario_y(), mario_z()}, *scene);
    if (const Rect to = panel(); !to.contains(at[0], at[1])) return;
    const ImagePtr b = icon(kMario);
    const float tall = 50 * unit, wide = tall * b->w / b->h;
    c.image(b, {at[0] - wide / 2, at[1] - tall * .9f, wide, tall});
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
    if (i.away) return false;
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
    return i.usable = i.page && i.page->shows() && i.page->drawn();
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
    return Hit::Map;
}

LevelHud::Hit LevelHud::release(float x, float y) {
    const int was = std::exchange(impl_->shared.pressed, -1);
    impl_->shared.touched++;
    if (was < 0 || !impl_->usable) return Hit::None;
    const Page& p = *impl_->page;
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
