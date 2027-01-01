#include "level_hud.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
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
#include "level_plan.h"

namespace ui {
namespace {

using namespace level_art;
using level_map::Mark;
using level_plan::kNowhere;
using level_plan::lerp;
using level_plan::Plan;
using level_plan::Room;
using level_plan::State;
using level_plan::Storeys;
namespace lm = level_map;

constexpr float kLook = .25f, kSure = 2, kSettle = .3f, kLost = -1000, kPin = 34, kMarioTall = 76, kHeartTall = 54, kSignTall = 54, kSmallSign = 36, kSignGap = 4,
                kCounters = 158, kStoreyFade = .35f, kStoreyWait = .25f, kStoreyAgain = 5, kFaint = .35f, kFadeEdge = 60, kHidden = .35f, kSettled = .5f;
constexpr uint32_t kBrown = 0x46301C, kNight = 0x323C5A;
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

struct Scene {
    std::string course;
    lm::Map map;
    std::vector<Room> rooms;
    std::vector<Storeys> storeys;
    lm::AreaKind usual = lm::Floor;
    Art art;
    bool counts = false;

    const Room* room(const std::string& name) const {
        for (const char* end : {"", "_A_PM", "_PM", "_A"})
            for (const Room& r : rooms)
                if (name == r.map->id + end) return &r;
        return nullptr;
    }
    const Storeys& of(const Room& r) const { return storeys[r.index]; }
};

bool counted(const lm::Map& m, const State& now, bool all) {
    if (!m.toads.empty()) return true;
    for (const lm::Room& r : m.rooms)
        for (const Mark& k : r.marks)
            if ((k.kind == lm::Spot && k.colour != 'S') || (k.kind == lm::Thing && all)) return true;
    return all && std::any_of(m.cards.begin(), m.cards.end(), [&](int f) { return !now.flag(f); });
}

bool always(const State& now, const lm::When& when) { return now.holds(when); }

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

enum class Look { Plain, Grey, Dark };

float slide(float at, float room) { return room <= 0 ? room / 2 : std::clamp(at, 0.0f, room); }

float within(float v, float edge, float room) { return std::max(edge, std::min(room - edge, v)); }

struct Page;

struct Shared {
    LevelHud::Source source;
    State state;
    Work work;
    std::set<std::string> seen;
    std::string seen_of;
    bool shown[3] = {true, true, true};
    int pressed = -1;

    void run(const std::shared_ptr<Page>& page, std::function<std::function<void()>()> job, std::function<void()> failed);
};

struct Page : std::enable_shared_from_this<Page> {
    Page(Shared& hud, const std::string& course, int w, int h) : hud(hud), course(course), w(w), h(h), at(w, h), unit(at.unit) {}

    void begin();
    void enter(std::shared_ptr<Scene> s);
    void update();
    void draw(Canvas& c, float dt);
    bool drawn() const { return scene && room && level; }
    bool shows() { return known && room && !astray(); }
    bool changed() const {
        if (!scene) return false;
        for (const Room& r : scene->rooms)
            if (r.ground(hud.state) != r.standing) return true;
        return scene->counts != counted(scene->map, hud.state, hud.source.all);
    }

    Shared& hud;
    const std::string course;
    const int w, h;
    const Layout at;
    const float unit;
    std::shared_ptr<Scene> scene;
    std::atomic<bool> gone{false};
    bool failed = false;
    std::array<Rect, 3> filters{};
    Rect game, settings;

private:
    using PlanPtr = std::shared_ptr<const Plan>;

    void follow(const std::string& map);
    bool astray();
    bool open(const Room& r) const;
    bool finished() const;
    void layout();
    void plans();
    void picture(const Room& r, int storey, std::function<void(PlanPtr)> take, std::function<void()> refused);
    void stand(PlanPtr p);
    void climb(float dt);
    size_t now() const;
    std::string sign(char kind) const;
    std::string sign(const Room& r, const std::string& person) const;
    bool sought(const Room& r) const;
    bool healer(const std::string& person) const;
    bool heals(const Room& r) const;

    void mark();
    void signs(const float (&door)[3], const Marker& exit);
    void crowd();
    Marker* put(std::vector<Marker>& all, const ImagePtr& icon, const float (&at)[3], float tall, Foot foot, bool there = true, bool alone = false) const;
    void draw_room(Canvas& c, float dt);
    void draw_name(Canvas& c) const;
    void draw_round(Canvas& c, const Rect& to, bool down, bool cards) const;
    void show(Canvas& c, const Marker& k, float ox, float oy) const;

    Stamp* stamp(const ImagePtr& b, float x, float y, float tall, float ax = .5f, Look look = Look::Plain);
    void stamp_rimmed(const ImagePtr& b, float x, float y, float tall);
    void stamp_level();
    float stamp_sites(const Room& r, float x, float y);
    void stamp_top();
    void stamp_counters();

    ImagePtr icon(const std::string& name) const { return scene->art.get(name); }
    ImagePtr star(const Mark& m, bool got) const {
        const size_t i = kStars.find(m.colour);
        return icon("GoalStar.0" + std::to_string(got ? (i == kStars.npos ? 0 : i) : 6));
    }
    ImagePtr looking(const ImagePtr& b, Look look) const;
    Rect box(float x, float y, float width, float high) const { return {x * unit, y * unit, width * unit, high * unit}; }
    Rect room_panel() const { return box(kMargin + 22, kRoomY + 20, at.right() - kMargin - 44, kRoomTall - 64); }
    Rect level_panel() const { return box(kMargin + 22, kLevelY + 20, at.right() - kMargin - at.side(scene->counts) - 58, at.bottom() - kLevelY - 64); }
    level_plan::Overview overview() const {
        const Rect p = level_panel();
        return {scene->rooms, scene->map.links, area(course), scene->usual, p.w, p.h, unit};
    }
    float mario_y() const { return here->map->side ? 0 : hud.state.y(); }
    float mario_z() const { return here->map->side ? -hud.state.y() : hud.state.z(); }

    PlanPtr room, level, stamped_room, stamped_level, before, other;
    const Room *here = nullptr;
    bool known = false, off_map = false, healing = false;
    std::string map, room_key, level_key;
    int storey = 0, building = -1;
    size_t stamped = 0;
    double looked = 0, turned = 0;
    float mx = kLost, mz = 0, fade = 1, waited = 0;
    bool offered[3] = {};
    std::vector<Marker> markers, people;
    std::vector<Person> stood;
    std::vector<Stamp> stamps;
    std::vector<std::array<float, 4>> gates;
    std::vector<std::array<float, 2>> ends, dots;
    mutable std::unordered_map<uint64_t, ImagePtr> dark, grey, lit;
    mutable std::map<std::pair<bool, int>, ImagePtr> numbers;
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

void Page::begin() {
    const auto self = shared_from_this();
    hud.run(
        self,
        [self]() -> std::function<void()> {
            const LevelHud::Source& from = self->hud.source;
            auto s = std::make_shared<Scene>();
            s->course = self->course;
            if (!lm::load(from.game, messages(from.game, from.language), s->course, (self->at.wide - 440) / 238, s->map)) return nullptr;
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
            std::sort(kinds.begin(), kinds.end());
            kinds.erase(std::unique(kinds.begin(), kinds.end()), kinds.end());
            s->counts = counted(s->map, now, from.all);
            s->usual = level_plan::usual(size);
            if (!level_art::load(from.game, from.folder, from.language, s->course, kinds, s->art)) return nullptr;
            s->art.back = backdrop(s->art, from.folder, s->course, from.art.get(), self->at, self->w, self->h, s->counts);
            return [self, s] { self->enter(s); };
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
        const float x = (kMargin + at.title() / 2) * unit, y = (kMargin + kTitleTall / 2 - 9) * unit, space = (at.title() - 74) * unit;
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
    here = now;
    known = now && now->known();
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
    return hud.source.all || hud.seen.count(r.map->id) || std::any_of(r.map->signs.begin(), r.map->signs.end(), [&](int f) { return hud.state.flag(f); }) || finished();
}

void Page::layout() {
    const State& now = hud.state;
    const bool all = hud.source.all;
    std::fill(std::begin(offered), std::end(offered), false);
    for (const Room& r : scene->rooms) {
        offered[0] |= sought(r);
        for (const Mark& k : r.map->marks) {
            if (now.flag(k.flag)) continue;
            offered[0] |= ((k.kind == lm::Hiding && all) || (k.kind == lm::Standing && !sign(k.colour).empty())) && always(now, k.when);
            offered[1] |= k.kind == lm::Spot || (k.kind == lm::Find && k.colour == 'S' && all);
            offered[2] |= (k.kind == lm::Thing || (k.kind == lm::Find && k.colour != 'S' && always(now, k.when))) && all;
        }
    }
    const float size = at.narrow() ? 90 : 96, step = at.narrow() ? 96 : 112;
    float x = kMargin + at.title() + (at.narrow() ? 12 : 22);
    for (int i = 0; i < 3; i++) {
        filters[i] = {};
        if (!offered[i]) continue;
        filters[i] = box(x, kMargin + 66 - size / 2, size, size);
        x += step;
    }
    const float tall = at.round(), half = at.side(scene->counts) / 2, y = at.bottom() - tall, middle = (kLevelY + at.bottom()) / 2;
    if (scene->counts) {
        game = box(at.right() - 1.5f * half - tall / 2, y, tall, tall);
        settings = box(at.right() - .5f * half - tall / 2, y, tall, tall);
    } else {
        game = box(at.right() - tall, middle - tall - 6, tall, tall);
        settings = box(at.right() - tall, middle + 6, tall, tall);
    }
}

void Page::plans() {
    if (here && room_key != here->map->id) {
        room_key = here->map->id;
        building = -1;
        storey = scene->of(*here).storey(hud.state.x(), mario_y(), mario_z(), 0, 0);
        const std::string key = room_key;
        picture(
            *here, storey,
            [this, key](PlanPtr p) {
                if (key == room_key) stand(std::move(p));
            },
            [this] { failed = true; });
    }
    std::string k = here ? here->map->id : "";
    std::set<int> seen;
    for (const Room& r : scene->rooms) {
        const bool is = open(r);
        k += is ? '1' : '0';
        if (is) seen.insert(r.index);
    }
    if (k == level_key) return;
    level_key = k;
    const auto self = shared_from_this();
    hud.run(
        self,
        [self, s = scene, from = overview(), r = here, seen, all = hud.source.all, mark = label("?", 44 * unit, 0xFFFFFF, 0).image, k]() -> std::function<void()> {
            auto p = std::make_shared<const Plan>(level_plan::overview(from, r, seen, all, mark));
            return [self, p, k] {
                if (k == self->level_key) self->level = p;
            };
        },
        [self] { self->failed = true; });
}

void Page::picture(const Room& r, int which, std::function<void(PlanPtr)> take, std::function<void()> refused) {
    const auto self = shared_from_this();
    hud.run(
        self,
        [self, s = scene, &r, which, view = room_panel(), take = std::move(take)]() -> std::function<void()> {
            auto p = std::make_shared<Plan>(level_plan::room_plan(r, s->of(r), which, area(self->course), s->usual, view.w, view.h, self->unit));
            if (p->image->w > view.w + 1 || p->image->h > view.h + 1) p->edges = level_plan::edges(Raster(*s->art.back), view.x, view.y, view.w, view.h, kFadeEdge * self->unit);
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
            *here, storey,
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
        for (const Mark& o : r.map->marks) add(s.flag(o.flag) + 2 * always(s, o.when));
        for (const lm::Pipe& o : r.map->pipes) add(always(s, o.when));
        for (const lm::Pipe& o : r.map->bars) add(always(s, o.when));
        add(sought(r));
        add(heals(r));
    }
    for (const lm::Toad& t : scene->map.toads) add(always(s, t.when));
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
        if (p->name == person && always(hud.state, p->when)) return sign(p->kind);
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
           std::any_of(here->map->healing.begin(), here->map->healing.end(), [&](const lm::Healing& h) { return h.person == person && always(hud.state, h.when); });
}

bool Page::heals(const Room& r) const {
    if (&r == here) return healing;
    return std::any_of(r.map->healing.begin(), r.map->healing.end(), [&](const lm::Healing& h) { return always(hud.state, h.when); });
}

ImagePtr Page::looking(const ImagePtr& b, Look look) const {
    if (look == Look::Plain || !b) return b;
    static constexpr float kDark[12] = {0, 0, 0, 70, 0, 0, 0, 60, 0, 0, 0, 60}, kGrey[12] = {.213f, .715f, .072f, 0, .213f, .715f, .072f, 0, .213f, .715f, .072f, 0};
    ImagePtr& made = (look == Look::Dark ? dark : grey)[b->id];
    if (!made) made = shaded(b, look == Look::Dark ? kDark : kGrey);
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
    for (const Mark& m : p.of->map->marks) {
        const bool there = always(now, m.when), got = now.flag(m.flag), left = there && !got;
        const auto add = [&](const ImagePtr& b, float tall, Foot foot, bool is) { return put(markers, b, m.at, tall * u, foot, is); };
        if (m.kind == lm::Spot || (m.kind == lm::Find && m.colour == 'S')) {
            if (Marker* k = add(icon(kSpot), kPin, Foot::Middle, left && hud.shown[1] && (m.kind == lm::Spot || all))) k->spot = true;
        } else if (m.kind == lm::Exit && there) {
            Marker* k = put(markers, icon(kExit), m.at, 26 * u, Foot::Middle, true, true);
            if (!k) continue;
            k->turn = 135 - std::floor(m.angle / 45 + .5f) * 45;
            k->exit = true;
            signs(m.at, Marker(*k));
        } else if (m.kind == lm::Thing) add(icon(kUnknown), 54, Foot::Pin, left && hud.shown[2] && all);
        else if (m.kind == lm::Star) add(star(m, got), 44, Foot::Middle, there && (all || got));
        else if (m.kind == lm::Save) {
            if (Marker* k = add(icon(kSave), 32, Foot::Middle, there)) k->rimmed = k->lit = true;
        } else if (m.kind == lm::Bonus) add(icon(kBonus), 54, Foot::Pin, left);
        else if (m.kind == lm::Hiding) add(icon(level_art::icon(m.colour)), 60, Foot::Pin, there && hud.shown[0] && all);
        else if (m.kind == lm::Site) add(icon(sign(m.colour)), kSignTall, Foot::Middle, there);
        else if (m.kind == lm::Find) add(icon(sign(m.colour)), kSignTall, Foot::Middle, left && all && hud.shown[2]);
    }
    std::erase_if(markers, [](const Marker& k) { return !k.n; });
    std::stable_sort(markers.begin(), markers.end());
    gates.clear();
    ends.clear();
    dots.clear();
    for (const lm::Pipe& k : p.of->map->bars)
        if (always(now, k.when)) gates.push_back({p.px(k.from[0]), p.py(k.from[2]), p.px(k.to[0]), p.py(k.to[2])});
    for (const lm::Pipe& k : p.of->map->pipes) {
        if (!always(now, k.when)) continue;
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
        const ImagePtr b = m.kind == lm::Door && std::equal(m.at, m.at + 3, door) && always(hud.state, m.when) ? icon(sign(m.colour)) : nullptr;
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
        if (hud.shown[0] && m.kind == lm::Standing && always(now, m.when)) stand(icon(sign(m.colour)), m.at[0], m.at[1], m.at[2], 60, Foot::Pin);
    for (const lm::Healing& h : here->map->healing)
        if (h.at[1] > kNowhere && always(now, h.when)) heal(h.at[0], h.at[1], h.at[2]);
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
    ImagePtr b = k.icon;
    if (k.lit) {
        static constexpr float kLit[12] = {1.6f, 0, 0, 0, 0, 1.6f, 0, 0, 0, 0, 1.6f, 0};
        ImagePtr& made = lit[b->id];
        if (!made) made = shaded(b, kLit);
        b = made;
    }
    put(b, x, y, k.tall, strength);
    if (k.n < 2) return;
    const float tall = (k.spot ? .85f * kPin : 34) * unit;
    ImagePtr& number = numbers[{k.spot, k.n}];
    if (!number) number = k.spot ? label(std::to_string(k.n), tall, kNight, 0xFFFFFF).image : label(std::to_string(k.n), tall, 0xFFFFFF, 0).image;
    if (number) put(number, k.spot ? x : x + 20 * unit, k.spot ? y : y + 17 * unit, tall, strength);
}

void Page::draw_room(Canvas& c, float dt) {
    const Plan& p = *room;
    const float u = unit, w = (float)p.image->w, h = (float)p.image->h;
    const Rect panel = room_panel();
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
    for (const auto& [wide, colour] : {std::pair{11 * u, kWhite}, std::pair{6 * u, 0xFF000000 | level_plan::kPath}})
        for (const auto& g : gates) {
            const float dx = g[2] - g[0], dy = g[3] - g[1], far = std::max(.01f, std::hypot(dx, dy)), ax = dx / far * wide / 2, ay = dy / far * wide / 2;
            c.polygon({{ox + g[0] - ax - ay, oy + g[1] - ay + ax}, {ox + g[2] + ax - ay, oy + g[3] + ay + ax}, {ox + g[2] + ax + ay, oy + g[3] + ay - ax}, {ox + g[0] - ax + ay, oy + g[1] - ay - ax}}, colour);
        }
    crowd();
    c.push_clip(panel);
    const auto points = [&](const std::vector<std::array<float, 2>>& all, float wide, Color colour) {
        for (const auto& a : all) c.round({ox + a[0] - wide / 2, oy + a[1] - wide / 2, wide, wide}, wide / 2, colour);
    };
    points(ends, 20 * u, kWhite);
    points(ends, 14 * u, 0xFF000000 | level_plan::kPath);
    points(dots, 9 * u, kWhite);
    points(dots, 5.2f * u, 0xFF000000 | level_plan::kPath);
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

void Page::stamp_rimmed(const ImagePtr& b, float x, float y, float tall) {
    stamp(b, x, y, tall * 1.22f, .5f, Look::Dark);
    stamp(b, x, y, tall);
}

float Page::stamp_sites(const Room& r, float x, float y) {
    std::vector<ImagePtr> row;
    const float tall = kSmallSign * unit, gap = kSignGap * unit;
    float wide = -gap;
    for (const Mark& m : r.map->marks) {
        const std::string s = m.kind == lm::Site && always(hud.state, m.when) ? sign(m.colour) : "";
        if (s.empty() || std::find(row.begin(), row.end(), icon(s)) != row.end()) continue;
        row.push_back(icon(s));
        wide += tall * row.back()->w / row.back()->h + gap;
    }
    x -= wide / 2;
    for (const ImagePtr& b : row) {
        stamp(b, x, y, tall, 0);
        x += tall * b->w / b->h + gap;
    }
    return row.empty() ? 0 : wide;
}

void Page::stamp_level() {
    const float u = unit;
    const Rect panel = level_panel();
    const State& now = hud.state;
    const level_plan::Overview cells = overview();
    const auto spots_left = [&](const Room& r) {
        return std::any_of(r.map->marks.begin(), r.map->marks.end(), [&](const Mark& m) { return m.kind == lm::Spot && m.colour != 'S' && !now.flag(m.flag); });
    };
    for (const Room& r : scene->rooms) {
        const auto found = level->corners.find(&r);
        if (found == level->corners.end()) continue;
        const auto& corner = found->second;
        const Rect cell = cells.cell(r);
        const float x = panel.x + cell.x, y = panel.y + cell.y, apart = &r == here ? 32 * u : std::max(12 * u, stamp_sites(r, x, y) / 2 + 12 * u);
        const float spot_x = std::max(x + apart, panel.x + corner[0]), spot_y = std::max(panel.y + 14 * u, panel.y + corner[1]);
        if (&r == here) {
            const ImagePtr b = icon(kMario);
            if (Stamp* t = stamp(b, x, y + 2 * u, 38 * u)) {
                t->from.h = std::round(b->h * .52f);
                const float wide = 38 * u * b->w / t->from.h;
                t->at.x = x - wide / 2;
                t->at.w = wide;
            }
        }
        float left = std::min(x - apart, panel.x + corner[2]);
        const float star_y = std::max(panel.y + 14 * u, panel.y + corner[3]);
        for (const Mark& m : r.map->marks) {
            const bool got = now.flag(m.flag);
            if (m.kind != lm::Star || (!got && !hud.source.all)) continue;
            stamp(star(m, got), left, star_y, 28 * u);
            left -= 24 * u;
        }
        if (heals(r)) stamp_rimmed(icon(kHeart), left, star_y, 28 * u);
        if (hud.shown[1] && spots_left(r)) stamp_rimmed(icon(kSpot), spot_x, spot_y, 24 * u);
    }
    if (!level->beyond || !hud.shown[1]) return;
    const bool back = here && here->behind();
    if (std::any_of(scene->rooms.begin(), scene->rooms.end(), [&](const Room& r) { return r.behind() != back && open(r) && spots_left(r); }))
        stamp_rimmed(icon(kSpot), panel.x + (*level->beyond)[0], std::max(panel.y + 14 * u, panel.y + (*level->beyond)[1]), 20 * u);
}

void Page::stamp_top() {
    const float u = unit;
    const char* const icons[] = {"Bln.0", kSpot, kUnknown};
    for (int i = 0; i < 3; i++) {
        if (!offered[i]) continue;
        const Look look = hud.shown[i] ? Look::Plain : Look::Grey;
        const float size = filters[i].h * (hud.pressed == i ? .92f : 1);
        stamp(icon(kFrame), filters[i].cx(), filters[i].cy(), size, .5f, look);
        stamp(icon(icons[i]), filters[i].cx(), filters[i].cy() - u, size * (i == 1 ? .36f : .56f), .5f, look);
    }
    float x = at.right() - 40;
    const float y = kMargin + 66;
    const lm::Map& m = scene->map;
    if (m.bigStar >= 0) {
        stamp(icon(hud.state.flag(m.bigStar) ? "PaintStar.0" + std::to_string(area(course)) : "PaintStar.07"), (x - 10) * u, y * u, 88 * u);
        x -= 94;
    }
    for (auto r = m.rooms.rbegin(); r != m.rooms.rend(); ++r)
        for (const Mark& k : r->marks)
            if (k.kind == lm::Star) {
                stamp(star(k, hud.state.flag(k.flag)), x * u, y * u, 64 * u);
                x -= 72;
            }
}

void Page::stamp_counters() {
    struct Count {
        std::string icon;
        int got = 0, all = 0;
    };
    const State& now = hud.state;
    const bool all = hud.source.all;
    const float u = unit, side = at.side(scene->counts);
    Count spots{kSpot}, things{kUnknown};
    for (const lm::Room& r : scene->map.rooms)
        for (const Mark& m : r.marks) {
            Count* n = m.kind == lm::Spot && m.colour != 'S' ? &spots : m.kind == lm::Thing && all ? &things : nullptr;
            if (!n) continue;
            n->all++;
            n->got += now.flag(m.flag);
        }
    std::vector<Count> rows{spots};
    for (const lm::Toad& t : scene->map.toads) {
        const std::string name = level_art::icon(t.kind);
        auto n = std::find_if(rows.begin(), rows.end(), [&](const Count& c) { return c.icon == name; });
        if (n == rows.end()) n = rows.insert(rows.end(), {name});
        n->all += t.many;
        if (always(now, t.when)) n->got += t.many;
    }
    rows.push_back(things);
    std::erase_if(rows, [](const Count& c) { return !c.all; });
    const bool card = all && std::any_of(scene->map.cards.begin(), scene->map.cards.end(), [&](int f) { return !now.flag(f); });
    const float left = at.right() - side, space = at.bottom() - kLevelY - at.round() - 52, small = std::min(1.0f, space / kCounters), gap = std::min(kCounters / 3, space / std::max<size_t>(rows.size(), 1)),
                middle = kLevelY + 14 + space / 2, wide = (card ? side - 140 : side - 24) - 82;
    float y = middle - gap * ((float)rows.size() - 1) / 2;
    for (const Count& n : rows) {
        if (n.icon == kSpot) stamp_rimmed(icon(kSpot), (left + 48) * u, y * u, gap * .62f * u);
        else stamp(icon(n.icon), (left + 48) * u, y * u, gap * .95f * u);
        const auto words = [&](float high) { return label(std::to_string(n.got) + "/" + std::to_string(n.all), high, 0xFFFFFF, 0).image; };
        const float most = std::min(50.0f, .95f * gap) * u;
        if (const ImagePtr b = words(most)) {
            const float high = std::min(most, wide * u * b->h / b->w);
            stamp(words(high), (left + 82) * u, y * u, high, 0);
        }
        y += gap;
    }
    if (!card) return;
    if (Stamp* t = stamp(icon(kCard), (at.right() - 76) * u, (middle - 9 * small) * u, 112 * small * u)) t->turn = -6;
    if (const ImagePtr b = icon(kNew)) stamp(b, (at.right() - 80) * u, (middle + 43 * small) * u, std::min(40 * small * u, 100 * small * u * b->h / b->w));
}

void Page::draw(Canvas& c, float dt) {
    c.image(scene->art.back, {0, 0, (float)w, (float)h});
    for (const Stamp& n : name) c.image(n.image, n.at);
    climb(dt);
    const size_t is = now();
    if (is != stamped) plans();
    if (is != stamped || room != stamped_room || level != stamped_level) {
        stamped = is;
        stamped_room = room;
        stamped_level = level;
        stamps.clear();
        layout();
        mark();
        stamp_level();
        stamp_top();
        stamp_counters();
    }
    draw_room(c, dt);
    const Rect panel = level_panel();
    c.push_clip(panel);
    c.image(level->image, {panel.x, panel.y, (float)level->image->w, (float)level->image->h});
    c.pop_clip();
    for (const Stamp& t : stamps) {
        if (t.turn != 0) c.turned(t.image, t.at.cx(), t.at.cy(), t.at.w, t.at.h, t.turn, false, t.tint);
        else c.image(t.image, t.from, t.at, t.tint);
    }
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
        drop(p);
        p = std::make_shared<Page>(shared, course, w, h);
        p->begin();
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

bool LevelHud::loading() const { return !impl_->usable && !impl_->away && level::course() && impl_->page && !impl_->page->failed; }

void LevelHud::draw(Canvas& canvas, float dt) {
    canvas.begin((float)impl_->page->w, (float)impl_->page->h);
    impl_->page->draw(canvas, dt);
}

LevelHud::Hit LevelHud::press(float x, float y) {
    int& pressed = impl_->shared.pressed;
    pressed = -1;
    if (!impl_->usable) return Hit::None;
    const Page& p = *impl_->page;
    x *= p.w;
    y *= p.h;
    for (int k = 0; k < 3; k++)
        if (p.filters[k].contains(x, y)) pressed = k;
    if (p.game.contains(x, y)) pressed = 3;
    if (p.settings.contains(x, y)) pressed = 4;
    return Hit::Map;
}

LevelHud::Hit LevelHud::release(float x, float y) {
    const int was = std::exchange(impl_->shared.pressed, -1);
    if (was < 0 || !impl_->usable) return Hit::None;
    const Page& p = *impl_->page;
    if (!(was < 3 ? p.filters[was] : was == 3 ? p.game : p.settings).contains(x * p.w, y * p.h)) return Hit::None;
    if (was >= 3) return was == 3 ? Hit::Game : Hit::Settings;
    impl_->shared.shown[was] = !impl_->shared.shown[was];
    return Hit::Map;
}

void LevelHud::drop() { impl_->shared.pressed = -1; }

}  // namespace ui
