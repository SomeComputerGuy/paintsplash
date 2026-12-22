#include "level_map.h"

#include <sys/stat.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>
#include <fstream>
#include <map>
#include <random>
#include <set>
#include <stdexcept>
#include <unordered_map>

#include "level_room.h"
#include "ui_icons.h"

namespace level_map {
namespace {
using Bytes = std::vector<uint8_t>;
struct Bad : std::runtime_error {
    using std::runtime_error::runtime_error;
};

uint32_t u32(const Bytes& b, uint64_t at) {
    if (at + 4 > b.size()) throw Bad("end of file");
    return (uint32_t)b[at] << 24 | b[at + 1] << 16 | b[at + 2] << 8 | b[at + 3];
}
uint32_t u16(const Bytes& b, uint64_t at) {
    if (at + 2 > b.size()) throw Bad("end of file");
    return b[at] << 8 | b[at + 1];
}
float f32(const Bytes& b, uint64_t at) {
    uint32_t v = u32(b, at);
    float f;
    memcpy(&f, &v, 4);
    return std::isfinite(f) ? f : 0;
}
std::string text(const Bytes& b, uint64_t at) {
    size_t end = at;
    while (end < b.size() && b[end]) end++;
    if (at > b.size() || end == b.size()) throw Bad("text without end");
    return std::string(b.begin() + at, b.begin() + end);
}
constexpr float kNowhere = -1000, kBeside = 20;

bool starts(const std::string& s, const char* with) { return s.compare(0, strlen(with), with) == 0; }
std::string lower(std::string s) {
    for (char& c : s)
        if (c >= 'A' && c <= 'Z') c += 32;
    return s;
}

struct Elf {
    struct At {
        uint32_t section = 0, offset = 0;
        At operator+(uint32_t n) const { return {section, offset + n}; }
    };
    struct Symbol {
        At at;
        uint32_t size;
    };
    Bytes b;
    std::vector<uint32_t> start;
    std::map<std::string, Symbol> symbols;
    std::unordered_map<uint64_t, At> pointers;

    explicit Elf(Bytes file) : b(std::move(file)) {
        uint32_t table = u32(b, 0x20), count = u16(b, 0x30);
        auto field = [&](uint32_t section, int i) { return u32(b, (uint64_t)table + 40 * section + 4 * i); };
        for (uint32_t i = 0; i < count; i++) start.push_back(field(i, 4));
        for (uint32_t i = 0; i < count; i++) {
            if (field(i, 1) != 4) continue;
            uint32_t into = field(i, 7), symtab = start.at(field(i, 6)), n = field(i, 5) / 12;
            for (uint32_t k = 0; k < n; k++) {
                uint64_t r = (uint64_t)start[i] + 12 * k, s = (uint64_t)symtab + 16 * (u32(b, r + 4) >> 8);
                pointers[(uint64_t)into << 32 | u32(b, r)] = {u16(b, s + 14), u32(b, s + 4) + u32(b, r + 8)};
            }
        }
        for (uint32_t i = 0; i < count; i++) {
            if (field(i, 1) != 2) continue;
            uint32_t names = start.at(field(i, 6));
            for (uint32_t k = 0; k < field(i, 5) / 16; k++) {
                uint64_t s = (uint64_t)start[i] + 16 * k;
                if (uint32_t size = u32(b, s + 8)) symbols[text(b, (uint64_t)names + u32(b, s))] = {{u16(b, s + 14), u32(b, s + 4)}, size};
            }
        }
    }
    uint64_t file(At a) const { return (uint64_t)start.at(a.section) + a.offset; }
    uint32_t word(At a) const { return u32(b, file(a)); }
    float number(At a) const { return f32(b, file(a)); }
    bool follow(At a, At& to) const {
        auto p = pointers.find((uint64_t)a.section << 32 | a.offset);
        return p != pointers.end() && (to = p->second, true);
    }
    std::string string(At a) const {
        At to;
        return follow(a, to) ? text(b, file(to)) : std::string();
    }
    Symbol symbol(const std::string& name) const {
        auto s = symbols.find(name);
        if (s == symbols.end()) throw Bad("no " + name);
        return s->second;
    }
};

Bytes unpacked(const std::string& path) {
    Bytes b;
    if (!ui_icons::read_lz(path, b)) throw Bad("cannot read " + path);
    return b;
}

template <class F>
void each_room(const Elf& e, const char* table, const std::string& course, uint32_t list, uint32_t stride, F f) {
    Elf::Symbol s = e.symbol(table);
    Elf::At c, l, r, items;
    for (uint32_t i = 0; i + 4 <= s.size && e.follow(s.at + i, c); i += 4) {
        if (e.string(c) != course || !e.follow(c + list, l)) continue;
        for (uint32_t k = 0; e.follow(l + 4 * k, r); k++) {
            if (!e.follow(r + 4, items)) continue;
            std::string room = e.string(r);
            for (uint32_t n = e.word(r + 8), j = 0; j < n; j++) f(room, items + j * stride);
        }
    }
}

Point point(const Elf& e, Elf::At a) { return {e.number(a), e.number(a + 4), e.number(a + 8)}; }

Mesh collision(const Bytes& b) {
    Mesh out;
    uint64_t balls = u32(b, 0), boxCount = 4 + 32 * balls;
    if (boxCount + 4 > b.size()) throw Bad("collision");
    uint64_t boxes = u32(b, boxCount), boxAt = boxCount + 4, boxEnd = boxAt + 88 * boxes;
    static const char kMark[] = "DEADBEEF";
    auto found = std::search(b.begin(), b.end(), kMark, kMark + 8);
    if (found == b.end() || boxEnd > b.size()) throw Bad("collision");
    uint64_t mark = found - b.begin(), vertices = u32(b, mark + 68), triangles = u32(b, mark + 72);
    uint64_t vertexAt = mark + 136, triangleAt = vertexAt + 12 * vertices;
    if (triangleAt + 24 * triangles > b.size()) throw Bad("collision size");
    uint64_t table = 0, nodes = 0;
    for (uint64_t q = boxEnd; q + 8 < mark && !table; q++) {
        uint64_t n = u32(b, q);
        if (!n || n >= 6000 || q + 4 + 16 * n >= mark || u32(b, q + 4)) continue;
        bool ok = true;
        for (uint64_t i = 1; ok && i < n; i++) {
            uint32_t name = u32(b, q + 4 + 4 * i), before = u32(b, q + 4 * i);
            ok = name > before && name < before + 90 && u32(b, q + 4 + 4 * (n + i)) >= u32(b, q + 4 * (n + i)) &&
                 u32(b, q + 4 + 4 * (2 * n + i)) >= u32(b, q + 4 * (2 * n + i));
        }
        if (ok && u32(b, q + 4 * (2 * n)) <= triangles && u32(b, q + 4 * (3 * n)) <= vertices) table = q, nodes = n;
    }
    if (!table) throw Bad("collision nodes");
    uint64_t names = table + 4 + 16 * nodes;
    auto lined = [&](uint64_t s) {
        for (uint64_t i = 1; i < nodes; i++) {
            uint64_t from = s + u32(b, table + 4 * i), to = s + u32(b, table + 4 + 4 * i);
            if (to > mark || b[to - 1] || memchr(&b[from], 0, to - 1 - from)) return false;
        }
        return true;
    };
    while (names < mark && !lined(names)) names++;
    if (names == mark) throw Bad("collision names");

    std::vector<std::string> placeNames;
    for (uint64_t i = boxEnd; i < table + 4;) {
        uint64_t end = i;
        while (end < table + 4 && (isalnum(b[end]) || b[end] == '_')) end++;
        if (end < table + 4 && !b[end]) {
            if (end > i && !b[i - 1] && !b[i - 2] && !b[i - 3]) i++;
            if (end >= i + 3) placeNames.emplace_back(b.begin() + i, b.begin() + end);
        }
        i = end + 1;
    }
    if (placeNames.size() >= balls + boxes)
        for (uint64_t i = 0; i < balls + boxes; i++) {
            uint64_t at = i < balls ? 8 + 32 * i : boxAt + 4 + 88 * (i - balls);
            out.boxes[placeNames[placeNames.size() - balls - boxes + i]] = {f32(b, at), f32(b, at + 4), f32(b, at + 8)};
        }

    for (uint64_t n = 0; n < nodes; n++) {
        out.nodes.push_back({text(b, names + u32(b, table + 4 + 4 * n)), u32(b, table + 4 + 4 * (3 * nodes + n)), u32(b, table + 4 + 4 * (4 * nodes + n))});
        uint64_t from = u32(b, table + 4 + 4 * (nodes + n)), to = n + 1 < nodes ? u32(b, table + 8 + 4 * (nodes + n)) : triangles;
        for (uint64_t t = from; t < std::min(to, triangles); t++) {
            uint64_t at = triangleAt + 24 * t;
            Face face;
            face.node = (uint32_t)n;
            face.normal = {f32(b, at + 12), f32(b, at + 16), f32(b, at + 20)};
            bool ok = true;
            for (int k = 0; k < 3; k++) {
                uint64_t v = u32(b, at + 4 * k);
                if (!(ok = ok && v < vertices)) break;
                face.p[k] = {f32(b, vertexAt + 12 * v), f32(b, vertexAt + 12 * v + 4), f32(b, vertexAt + 12 * v + 8)};
            }
            if (ok) out.faces.push_back(face);
        }
    }
    return out;
}

bool event(const std::string& way) {
    for (const char* s : {"Elev", "Time", "Clean", "Ev"})
        if (starts(way, s)) return true;
    return way.find("PenkiStar") != std::string::npos;
}

float outward(const std::string& way, float angle) {
    if (!starts(way, "Door_")) return angle;
    switch (way.size() > 5 ? way[5] : 0) {
        case 'N': return 180;
        case 'E': return 90;
        case 'S': return 0;
        case 'W': return 270;
        default: return angle;
    }
}

bool doorway(const Mesh& mesh, const std::string& way, Point& at) {
    std::string wanted = starts(way, "Dokan") ? "Dokan_Up" + way.substr(5) : way;
    Point lo{1e9f, 1e9f, 1e9f}, hi{-1e9f, -1e9f, -1e9f};
    std::vector<bool> named;
    for (const Node& n : mesh.nodes) named.push_back(n.name == wanted || starts(n.name, (wanted + "_").c_str()));
    for (const Face& f : mesh.faces) {
        if (!named[f.node]) continue;
        for (const Point& p : f.p) {
            lo = {std::min(lo.x, p.x), std::min(lo.y, p.y), std::min(lo.z, p.z)};
            hi = {std::max(hi.x, p.x), std::max(hi.y, p.y), std::max(hi.z, p.z)};
        }
    }
    at = {(lo.x + hi.x) / 2, lo.y, (lo.z + hi.z) / 2};
    return lo.x <= hi.x;
}

void plan(Room& room, const Mesh& mesh, std::vector<Point> marks) {
    for (const Mark& m : room.marks)
        if (m.at[1] > kNowhere) marks.push_back({m.at[0], m.at[1], m.at[2]});
    std::vector<Area> areas = walkable(mesh, marks);
    ground(mesh, areas);
    for (int k = 0; k < 3; k++) room.lo[k] = 1e9f, room.hi[k] = -1e9f;
    auto grow = [&](const float* p, float by) {
        for (int k = 0; k < 3; k++) room.lo[k] = std::min(room.lo[k], p[k] - by), room.hi[k] = std::max(room.hi[k], p[k] + by);
    };
    for (const Area& t : areas) {
        room.kinds.push_back(t.kind);
        for (const Point& p : t.p) {
            float at[3] = {p.x, p.y, p.z};
            room.floor.insert(room.floor.end(), at, at + 3), grow(at, 0);
        }
    }
    for (const Mark& m : room.marks) {
        if (m.at[1] <= kNowhere) continue;
        bool beside = areas.empty();
        for (const Area& t : areas) {
            auto [x0, x1] = std::minmax({t.p[0].x, t.p[1].x, t.p[2].x});
            auto [z0, z1] = std::minmax({t.p[0].z, t.p[1].z, t.p[2].z});
            beside = beside || std::hypot(std::max({x0 - m.at[0], m.at[0] - x1, 0.f}), std::max({z0 - m.at[2], m.at[2] - z1, 0.f})) < kBeside;
        }
        if (beside) grow(m.at, 2);
    }
}

struct Link {
    int a, b;
    float x, y;
};

float side(std::pair<int, int> a, std::pair<int, int> b, std::pair<int, int> c) {
    return (float)((b.first - a.first) * (c.second - a.second) - (b.second - a.second) * (c.first - a.first));
}

float tangle(const std::vector<Link>& links, const std::vector<std::pair<int, int>>& at) {
    float cost = 0;
    for (size_t i = 0; i < links.size(); i++) {
        auto a = at[links[i].a], b = at[links[i].b];
        float dx = (float)(b.first - a.first), dy = (float)(b.second - a.second), d2 = dx * dx + dy * dy;
        cost += d2 * .6f + .8f * (1 - (dx * links[i].x + dy * links[i].y) / std::sqrt(d2));
        for (auto c : at) {
            float t = ((c.first - a.first) * dx + (c.second - a.second) * dy) / d2;
            if (t > 0 && t < 1 && c != a && c != b && std::hypot(a.first + t * dx - c.first, a.second + t * dy - c.second) < .45f) cost += 9;
        }
        for (size_t j = 0; j < i; j++) {
            auto p = at[links[j].a], q = at[links[j].b];
            if (a != p && a != q && b != p && b != q && side(a, b, p) * side(a, b, q) < 0 && side(p, q, a) * side(p, q, b) < 0) cost += 3;
        }
    }
    return cost;
}

void arrange(std::vector<Room>& rooms, const std::vector<Link>& links, float aspect) {
    int n = (int)rooms.size();
    float best = std::numeric_limits<float>::max();
    std::vector<std::pair<int, int>> chosen;
    std::mt19937 random(7);
    for (int columns = 1; columns <= n; columns++)
        for (int more = 0; more < 2; more++) {
            int lines = (n + columns - 1) / columns + more, cells = columns * lines;
            if (cells > 2 * n + 2) continue;
            float size = std::min(aspect / columns / 1.5f, 1.f / lines);
            for (int attempt = 0; attempt < 3; attempt++) {
                std::vector<int> slot(cells, -1);
                for (int i = 0; i < n; i++) slot[i] = i;
                for (int i = cells - 1; i > 0; i--) std::swap(slot[i], slot[random() % (i + 1)]);
                std::vector<std::pair<int, int>> at(n);
                auto place = [&](int c) {
                    if (slot[c] >= 0) at[slot[c]] = {c % columns, c / columns};
                };
                for (int c = 0; c < cells; c++) place(c);
                float cost = tangle(links, at);
                constexpr int kSteps = 800;
                for (int step = 0; step < kSteps && cells > 1; step++) {
                    int a = random() % cells, b = random() % cells;
                    if (a == b || (slot[a] < 0 && slot[b] < 0)) continue;
                    std::swap(slot[a], slot[b]);
                    place(a), place(b);
                    float now = tangle(links, at), heat = std::max(.02f, 1.5f * (1 - step / (kSteps * .8f)));
                    if (now <= cost || (random() % 65536) / 65536.f < std::exp((cost - now) / heat)) {
                        cost = now;
                    } else {
                        std::swap(slot[a], slot[b]);
                        place(a), place(b);
                    }
                }
                float score = cost / std::max<size_t>(1, links.size()) + .9f / size / std::sqrt((float)n);
                if (score < best) best = score, chosen = at;
            }
        }
    int x = std::numeric_limits<int>::max(), y = x;
    for (auto p : chosen) x = std::min(x, p.first), y = std::min(y, p.second);
    for (int i = 0; i < n; i++) rooms[i].column = chosen[i].first - x, rooms[i].row = chosen[i].second - y;
}

std::string level_name(const std::string& path, const std::string& label) {
    Bytes b;
    if (!ui_icons::read_lz(path, b)) return "";
    uint64_t labels = 0, texts = 0;
    for (uint64_t at = 0x20; at + 16 <= b.size();) {
        uint32_t tag = u32(b, at);
        if (tag == 0x4C424C31) labels = at + 16;
        if (tag == 0x54585432) texts = at + 16;
        at = (at + 16 + u32(b, at + 4) + 15) & ~15ull;
    }
    if (!labels || !texts) return "";
    for (uint32_t i = 0, n = u32(b, labels); i < n; i++) {
        uint64_t p = labels + u32(b, labels + 8 + 8 * i);
        for (uint32_t k = u32(b, labels + 4 + 8 * i); k > 0 && p < b.size(); k--) {
            uint32_t length = b[p];
            uint32_t index = u32(b, p + 1 + length);
            if (std::string(b.begin() + p + 1, b.begin() + p + 1 + length) != label) {
                p += 5 + length;
                continue;
            }
            std::string out;
            for (uint64_t c = texts + u32(b, texts + 4 + 4 * (uint64_t)index);; c += 2) {
                uint32_t ch = u16(b, c);
                if (!ch) return out;
                if (ch == 0xE) {
                    c += 6 + u16(b, c + 6);
                } else if (ch == 0xF) {
                    c += 4;
                } else if (ch < 0x80) {
                    out += (char)ch;
                } else if (ch < 0x800) {
                    out += {(char)(0xC0 | ch >> 6), (char)(0x80 | (ch & 63))};
                } else {
                    out += {(char)(0xE0 | ch >> 12), (char)(0x80 | (ch >> 6 & 63)), (char)(0x80 | (ch & 63))};
                }
            }
        }
    }
    return "";
}

char person(const std::string& id) {
    if (starts(id, "LUG")) return 'L';
    for (const char* skip : {"CROWD", "AUDI", "LEGION", "HIDE", "TRAINING", "DEAD"})
        if (id.find(skip) != std::string::npos) return 0;
    if (id.find("RCK") == std::string::npos && id.find("KNP") == std::string::npos) return 0;
    size_t colour = id.find_last_of('_');
    return colour + 2 == id.size() && strchr("RBYGVP", id.back()) ? (id.back() == 'P' ? 'V' : id.back()) : 'N';
}

bool staged(const std::string& name) {
    for (const char* part : {"EVT_", "EV_", "_EV", "_TGT", "Invisible", "_Proxy", "KNP_LAST"})
        if (name.find(part) != std::string::npos) return true;
    return false;
}

constexpr int32_t kKeptFlags = 20000;
constexpr std::pair<const char*, const char*> kBeenThere[] = {
    {"Fld_TN_GalleryHall", "gf_gallery_art_open1"},
    {"Fld_R1_KinopioRoom", "gf_r1_knpdrawer_flg"},
    {"Fld_O1_GoalMap", "gf_o1_goalmap_visitfirst_flg"},
    {"Fld_O4_Hall", "gf_o4_init_hall_flg"},
    {"Fld_B4_QuizStage", "gf_b4_lookquizstage_flg"},
    {"Fld_G2_MiniPipeOut", "gf_g2_visit_minipipeout"},
    {"Fld_G3_LabOutside", "gf_ext_visit_g3"},
    {"Fld_G3_BasementPipe", "gf_g3_2dworldredpipe_flg"},
    {"Fld_YB_ReceptionDesk", "gf_ext_visit_yb"},
    {"Fld_YB_WaitingRoom1", "gf_yb_room1_flg"},
    {"Fld_YB_WaitingRoom2", "gf_yb_room2_flg"},
    {"Fld_YB_WaitingRoom3", "gf_yb_room3_flg"},
};

std::vector<std::string> card_names(const std::string& id) {
    static const std::pair<const char*, const char*> kOther[] = {{"thei", "toge_hei"}, {"tmuc", "toge_muc"}};
    std::string name = lower(id);
    for (auto [from, to] : kOther)
        if (starts(name, from)) name = to + name.substr(strlen(from));
    std::vector<std::string> out;
    for (;;) {
        out.push_back("gf_gallery_" + name);
        size_t cut = name.find_last_of('_');
        if (cut == std::string::npos || cut == 0) return out;
        name.resize(cut);
    }
}
}

bool load(const std::string& gameDir, const std::string& language, const std::string& course, float aspect, Map& out) try {
    out = {};
    if (course.size() != 2) return false;
    const std::string content = gameDir + "/content", data = content + "/data/", level = "Fld_" + course;
    std::map<std::string, int32_t> flags;
    {
        Elf e(unpacked(data + "data_switch_data.elf.lz"));
        Elf::Symbol s = e.symbol("gfSwitchTable__4data");
        for (uint32_t i = 0; i + 8 <= s.size; i += 8) flags.emplace(lower(e.string(s.at + i)), (int32_t)e.word(s.at + i + 4));
    }
    auto flag = [&](const std::string& name) {
        auto f = flags.find(name);
        return f == flags.end() ? -1 : f->second;
    };

    struct Way {
        std::string name, to;
        float angle;
    };
    std::map<std::string, std::vector<Way>> ways;
    {
        Elf e(unpacked(data + "fld/data_fld_maplink.elf.lz"));
        Elf::Symbol s = e.symbol("datas__Q3_4data3fld7maplink");
        Elf::At list;
        for (uint32_t i = 0; i + 12 <= s.size; i += 12) {
            std::string room = e.string(s.at + i);
            struct stat st;
            if (!starts(room, (level + "_").c_str()) || stat((content + "/arc/" + room + "_map.lzarc").c_str(), &st)) continue;
            auto& w = ways[room];
            if (!e.follow(s.at + i + 4, list)) continue;
            for (uint32_t k = 0, n = e.word(s.at + i + 8); k < n; k++) w.push_back({e.string(list + 60 * k), e.string(list + 60 * k + 4), e.number(list + 60 * k + 16)});
        }
    }
    auto base = [&](std::string room) {
        room = room.substr(0, room.find(':'));
        for (const char* end : {"_A_PM", "_PM", "_A", "R"}) {
            size_t n = strlen(end);
            if (room.size() > n && !room.compare(room.size() - n, n, end) && ways.count(room.substr(0, room.size() - n))) return room.substr(0, room.size() - n);
        }
        return room;
    };

    std::set<std::string> counted, colourless;
    {
        std::ifstream f(data + "fld/WhiteCheckPoints.txt");
        std::string room, name;
        for (int points; f >> name >> points;)
            if (starts(name, "Fld_")) room = name;
            else if (points > 0) counted.insert(room + ' ' + name);
    }
    std::map<std::string, std::vector<int32_t>> signs;
    auto sign = [&](const std::string& room, int32_t flag) {
        if (flag >= 0 && flag < kKeptFlags) signs[room].push_back(flag);
    };
    for (auto [room, name] : kBeenThere) sign(room, flag(name));
    std::map<std::string, std::map<std::string, int32_t>> spots, things, objects;
    {
        Elf e(unpacked(data + "fld/data_dispos.elf.lz"));
        const char* table = "all_commonDataTbl__Q2_4data10DisposData";
        each_room(e, table, level, 4, 0x18, [&](const std::string& r, Elf::At a) { sign(r, objects[r][e.string(a)] = (int32_t)e.word(a + 4)); });
        each_room(e, table, level, 0xC, 8, [&](const std::string& r, Elf::At a) { sign(r, things[r][e.string(a)] = (int32_t)e.word(a + 4)); });
        each_room(e, table, level, 0x14, 0x34, [&](const std::string& r, Elf::At a) {
            const std::string name = e.string(a);
            sign(r, (int32_t)e.word(a + 0x30));
            colourless.insert(r);
            if (int32_t share = (int32_t)e.word(a + 0x1c); share > 0 || (share < 0 && (counted.empty() || counted.count(r + ' ' + name)))) spots[r][name] = (int32_t)e.word(a + 0x30);
        });
    }
    struct Placed {
        std::string name, id;
        Point at;
    };
    std::map<std::string, std::vector<Placed>> people, solids, items;
    {
        Elf e(unpacked(data + "fld/data_dispos_" + (strchr("RYBGOV", course[0]) ? course[0] : 'X') + ".elf.lz"));
        const char* table = "all_disposDataTbl__Q2_4data10DisposData";
        each_room(e, table, level, 4, 312, [&](const std::string& r, Elf::At a) { people[r].push_back({e.string(a), e.string(a + 4), point(e, a + 12)}); });
        each_room(e, table, level, 0xC, 108, [&](const std::string& r, Elf::At a) { solids[r].push_back({e.string(a), "", point(e, a + 8)}); });
        each_room(e, table, level, 0x14, 64, [&](const std::string& r, Elf::At a) { items[r].push_back({e.string(a), e.string(a + 4), point(e, a + 8)}); });
    }

    std::set<int32_t> cards;
    auto card = [&](const std::string& id) {
        for (const std::string& name : card_names(id))
            if (int32_t f = flag(name); f >= 0) {
                cards.insert(f);
                return;
            }
    };
    std::map<std::string, int> index;
    for (const auto& [id, exits] : ways) {
        for (const Placed& p : people[id])
            if (!person(p.id)) card(p.id);
        for (const Placed& p : items[id])
            if (starts(p.id, "PNL_")) card(p.id.substr(4));
        if (base(id) != id) continue;
        Bytes b;
        const std::string arc = content + "/arc/" + id + "_map.lzarc", file = "Graphics/Map/Fld/" + id;
        if (!ui_icons::lzarc_file(arc, "*.csb", b)) continue;
        Mesh c = collision(b);
        for (const auto* list : {&people[id], &solids[id], &items[id]})
            for (const Placed& p : *list)
                if (p.name.find("Flower") == std::string::npos && p.name.find("Weed") == std::string::npos && p.name.find("Tree") == std::string::npos) c.placed.push_back(p.at);
        Room room;
        room.id = id;
        for (const char* end : {"", "_A", "_PM", "_A_PM", "R"})
            if (auto f = signs.find(id + end); f != signs.end()) room.signs.insert(room.signs.end(), f->second.begin(), f->second.end());
        auto mark = [&](Kind kind, Point p, int32_t flag, float angle = 0, char colour = 0) {
            if (p.y > -500 || kind == Spot) room.marks.push_back({kind, colour, flag, {p.x, p.y, p.z}, angle});
        };
        for (const std::string& side : {id, id + 'R'}) {
            if (spots[side].empty() || !ui_icons::lzarc_file(content + "/arc/" + side + "_map.lzarc", "Graphics/Map/Fld/" + side + ".wht", b)) continue;
            Elf e(std::move(b));
            Elf::Symbol s = e.symbol("dataList__Q3_4data3fld5white");
            for (uint32_t i = 0; i + 48 <= s.size; i += 48)
                if (auto f = spots[side].find(e.string(s.at + i)); f != spots[side].end())
                    if (Point p = point(e, s.at + i + 4); p.y > -500) mark(Spot, p.x || p.y || p.z ? p : Point{0, kNowhere, 0}, f->second);
        }
        auto star = [&](const std::string& name, Point p, float angle) {
            size_t c = name.find_first_not_of('_', 8);
            auto f = objects[id].find(name);
            mark(Star, p, f == objects[id].end() ? -1 : f->second, angle, c != std::string::npos && strchr("RBYGOV", name[c]) ? name[c] : course[0]);
        };
        std::map<std::string, Point> at;
        for (const Placed& p : solids[id]) at.emplace(p.name, p.at);
        for (const auto& [name, p] : c.boxes) at[name] = p;
        for (const char* end : {"_A", "_PM", "_A_PM", "R"})
            for (const Placed& p : solids[id + end])
                if (starts(p.name, "GoalStar")) at.emplace(p.name, p.at);
        for (const Way& w : exits)
            if (Point p; !at.count(w.name) && doorway(c, w.name, p)) at[w.name] = p;
        std::vector<Point> doors;
        std::vector<std::pair<std::string, Point>> left;
        std::set<std::string> stars;
        for (const Way& w : exits) {
            auto p = at.find(w.name);
            if (p == at.end() || p->second.y < -500 || event(w.name)) continue;
            if (starts(w.name, "GoalStar")) {
                if (stars.insert(w.name).second) star(w.name, p->second, w.angle);
            } else {
                doors.push_back(p->second);
                std::string to = base(w.to);
                if (to == id || to == "none" || std::any_of(left.begin(), left.end(), [&](const auto& l) { return l.first == to && std::hypot(l.second.x - p->second.x, l.second.z - p->second.z) < 20; })) continue;
                left.emplace_back(to, p->second);
                mark(Exit, p->second, -1, outward(w.name, w.angle));
            }
        }
        for (const Placed& p : solids[id])
            if (starts(p.name, "GoalStar") && stars.insert(p.name).second) star(p.name, p.at, 0);
        for (const Placed& p : items[id])
            if (starts(p.id, "REAL_") && p.id.find("DEMO") == std::string::npos) mark(Thing, p.at, things[id].count(p.name) ? things[id][p.name] : -1);
        for (const Placed& p : people[id])
            if (char kind = person(p.id); kind && !staged(p.name)) room.people.push_back({p.name, kind});
        if (room.marks.empty() && !colourless.count(id) && std::none_of(exits.begin(), exits.end(), [&](const Way& w) { return !event(w.name) && ways.count(base(w.to)); })) continue;
        plan(room, c, doors);
        if (room.marks.empty() && room.floor.empty() && !colourless.count(id)) continue;
        index[id] = (int)out.rooms.size();
        out.rooms.push_back(std::move(room));
    }
    if (out.rooms.empty()) return false;

    std::vector<Link> links;
    std::set<std::pair<int, int>> joined;
    for (const auto& [id, exits] : ways) {
        auto a = index.find(id);
        if (a == index.end()) continue;
        for (const Way& w : exits) {
            auto b = index.find(base(w.to));
            if (b == index.end() || b == a || (event(w.name) && !starts(w.name, "Evt"))) continue;
            if (!joined.insert(std::minmax(a->second, b->second)).second) continue;
            float turn = w.angle * 3.14159265f / 180;
            links.push_back({a->second, b->second, std::sin(turn), std::cos(turn)});
        }
    }
    arrange(out.rooms, links, aspect);
    out.links.assign(joined.begin(), joined.end());

    const std::string small = lower(course);
    out.name = level_name(content + "/messages/" + language + "/WorldMap.msbt.lz", "Wld_Fld_" + course);
    out.visited = flag("gf_ext_visit_" + small);
    if (course[1] == 'B') out.bigStar = flag(std::string("gf_ext_get") + small[0] + "_penkistar");
    if (course == "R1") {
        for (const char* n : {"02", "03", "04"}) out.toads.push_back(flag(std::string("gf_r1_collectknp") + n + "_flg"));
        out.toadsDone = flag("gf_ext_r1_finished_violetrescue");
    }
    if (course == "B1") {
        for (const char* n : {"01", "02", "03", "04", "05", "06"}) out.toads.push_back(flag(std::string("gf_b1_rescue") + n));
        out.toadsDone = flag("gf_ext_b1_finished_greenrescue");
    }
    out.cards.assign(cards.begin(), cards.end());
    return true;
} catch (const std::exception&) {
    out = {};
    return false;
}

std::vector<uint8_t> pack(const Map& map) {
    std::vector<uint8_t> out;
    auto number = [&](uint32_t v) { out.insert(out.end(), {(uint8_t)(v >> 24), (uint8_t)(v >> 16), (uint8_t)(v >> 8), (uint8_t)v}); };
    auto real = [&](float f) {
        uint32_t v;
        memcpy(&v, &f, 4);
        number(v);
    };
    auto string = [&](const std::string& s) {
        number((uint32_t)s.size());
        out.insert(out.end(), s.begin(), s.end());
    };
    auto list = [&](const std::vector<int32_t>& v) {
        number((uint32_t)v.size());
        for (int32_t i : v) number((uint32_t)i);
    };
    string(map.name);
    number((uint32_t)map.visited), number((uint32_t)map.bigStar), number((uint32_t)map.toadsDone);
    list(map.toads), list(map.cards);
    number((uint32_t)map.links.size());
    for (auto [a, b] : map.links) number((uint32_t)a), number((uint32_t)b);
    number((uint32_t)map.rooms.size());
    for (const Room& r : map.rooms) {
        string(r.id);
        number((uint32_t)r.column), number((uint32_t)r.row);
        for (float f : r.lo) real(f);
        for (float f : r.hi) real(f);
        number((uint32_t)r.marks.size());
        for (const Mark& m : r.marks) {
            number(m.kind), number((uint32_t)(uint8_t)m.colour), number((uint32_t)m.flag);
            for (float f : m.at) real(f);
            real(m.angle);
        }
        number((uint32_t)r.people.size());
        for (const Person& p : r.people) string(p.name), number((uint32_t)(uint8_t)p.kind);
        list(r.signs);
        number((uint32_t)r.floor.size());
        for (float f : r.floor) real(f);
        for (AreaKind k : r.kinds) number(k);
    }
    return out;
}
}
