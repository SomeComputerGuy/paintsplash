#include "controls.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <utility>

#include "../input.h"
#include "../ui/texts.h"
#include "level_page.h"
#include "options.h"

namespace desktop::controls {
namespace {

using ui::text;

constexpr int kLentBase = -2;  // stored in the place of a lent code: this minus the code
constexpr const char *kAnyPad = "pad_map", *kKeyMap = "key_map", *kSticks = "pad_sticks";
constexpr int kFace[] = {SDL_GAMEPAD_BUTTON_SOUTH, SDL_GAMEPAD_BUTTON_EAST, SDL_GAMEPAD_BUTTON_WEST, SDL_GAMEPAD_BUTTON_NORTH};
constexpr int kNintendo = 0x057e, kWiiRemote = 0x0306, kWiiUPro = 0x0330;
constexpr SDL_GamepadButtonLabel kProLetters[] = {SDL_GAMEPAD_BUTTON_LABEL_B, SDL_GAMEPAD_BUTTON_LABEL_A, SDL_GAMEPAD_BUTTON_LABEL_Y, SDL_GAMEPAD_BUTTON_LABEL_X};
constexpr SDL_GamepadButtonLabel kRightJoyCon[] = {SDL_GAMEPAD_BUTTON_LABEL_A, SDL_GAMEPAD_BUTTON_LABEL_X, SDL_GAMEPAD_BUTTON_LABEL_B, SDL_GAMEPAD_BUTTON_LABEL_Y};

template <int N>
Map<N> read(const std::string& name, const Map<N>& otherwise, const Map<N>& usual) {
    const std::string s = options::word(name);
    Map<N> m = usual;
    const char* at = s.c_str();
    int n = 0;
    for (; n < N && *at; n++) {
        char* end = nullptr;
        m.code[n] = (int)strtol(at, &end, 10);
        if (end == at) return otherwise;
        if (m.code[n] < kNone) m.lent[n] = kLentBase - std::exchange(m.code[n], kNone);
        at = *end == ',' ? end + 1 : end;
    }
    return !*at && (n == N || n == kButtons || n == kSaveState) ? m : otherwise;  // a shorter one was stored before the others could be chosen
}

template <int N>
void write(const std::string& name, const Map<N>& m) {
    std::string s;
    for (int i = 0; i < N; i++) s += (i ? "," : "") + std::to_string(m.lent[i] == kNone ? m.code[i] : kLentBase - m.lent[i]);
    options::set(name, s);
}

const char* letter(SDL_GamepadButtonLabel l) {
    switch (l) {
    case SDL_GAMEPAD_BUTTON_LABEL_A: return "A";
    case SDL_GAMEPAD_BUTTON_LABEL_B: return "B";
    case SDL_GAMEPAD_BUTTON_LABEL_X: return "X";
    case SDL_GAMEPAD_BUTTON_LABEL_Y: return "Y";
    default: return nullptr;
    }
}

int bit_of(int code) { return code < kLeftTrigger ? code : SDL_GAMEPAD_BUTTON_COUNT + code - kLeftTrigger; }

}  // namespace

const uint32_t kBits[kButtons] = {input::kA,      input::kB,    input::kX,      input::kY,      input::kL,  input::kR,    input::kZL,   input::kZR,
                                  input::kMinus, input::kPlus, input::kStickL, input::kStickR, input::kUp, input::kDown, input::kLeft, input::kRight};

template <int N>
int Map<N>::slot_of(int wanted) const {
    const auto at = wanted == kNone ? code.end() : std::find(code.begin(), code.end(), wanted);
    return at == code.end() ? kNone : (int)(at - code.begin());
}

template <int N>
void Map<N>::give_back(int slot) {
    const int back = std::exchange(code[slot], kNone);
    if (const auto at = back == kNone ? lent.end() : std::find(lent.begin(), lent.end(), back); at != lent.end()) {
        *at = kNone;
        code[at - lent.begin()] = back;
    }
}

template <int N>
void Map<N>::assign(int slot, int to, const Map& usual) {
    const auto borrows = [&](int i) { return i != kNone && usual.code[i] == kNone; };
    const int had = slot_of(to);
    if (borrows(slot)) give_back(slot);
    if (borrows(had)) give_back(had);
    if (had == slot) return;
    if (const int owner = slot_of(to); owner != kNone) {
        code[owner] = code[slot];
        lent[owner] = borrows(slot) ? to : lent[slot];
    }
    code[slot] = to;
    lent[slot] = kNone;
}

template <int N>
int Map<N>::loses(int slot, int to, const Map& usual) const {
    Map after = *this;
    after.assign(slot, to, usual);
    for (int i = 0; i < N; i++)
        if (i != slot && code[i] != kNone && after.code[i] == kNone) return i;
    return kNone;
}

template <int N>
void Map<N>::borrow_as(const Map& other, const Map& usual) {
    for (int i = 0; i < N; i++)
        if (usual.code[i] == kNone && other.code[i] != kNone && slot_of(other.code[i]) != kPlus) assign(i, other.code[i], usual);
}

template struct Map<kSlots>;

Pad describe(SDL_Gamepad* p) {
    Pad d;
    if (!p) return d;
    char guid[33];
    SDL_GUIDToString(SDL_GetJoystickGUID(SDL_GetGamepadJoystick(p)), guid, sizeof guid);
    const char* name = SDL_GetGamepadName(p);
    d.id = SDL_GetGamepadID(p);
    d.key = guid;
    d.name = name ? name : "?";
    d.type = SDL_GetGamepadType(p);
    for (int i = 0; i < 4; i++) d.face[i] = SDL_GetGamepadButtonLabel(p, (SDL_GamepadButton)kFace[i]);
    d.has = 0;
    for (int b = 0; b < SDL_GAMEPAD_BUTTON_COUNT; b++) d.has |= (uint32_t)SDL_GamepadHasButton(p, (SDL_GamepadButton)b) << b;
    d.has |= (uint32_t)SDL_GamepadHasAxis(p, SDL_GAMEPAD_AXIS_LEFT_TRIGGER) << bit_of(kLeftTrigger) | (uint32_t)SDL_GamepadHasAxis(p, SDL_GAMEPAD_AXIS_RIGHT_TRIGGER) << bit_of(kRightTrigger);
    // held sideways: SDL gives a single Joy-Con the letters of a whole controller
    if (d.type == SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_JOYCON_LEFT) std::fill(std::begin(d.face), std::end(d.face), SDL_GAMEPAD_BUTTON_LABEL_UNKNOWN);
    // SDL calls the Wii's and the Wii U's controllers standard ones, with an A at the bottom, where they have the B
    if (const int product = SDL_GetGamepadProduct(p); SDL_GetGamepadVendor(p) == kNintendo && (product == kWiiRemote || product == kWiiUPro)) {
        d.type = SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_PRO;
        std::copy(std::begin(kProLetters), std::end(kProLetters), d.face);
        // newer Wii Remotes have the Wii U Pro Controller's number, and Linux gives each controller at the plug a name of its own
        const char* own = SDL_GetJoystickName(SDL_GetGamepadJoystick(p));
        const std::string called = own ? own : "";
        const auto says = [&](const char* s) { return called.find(s) != called.npos; };
        d.wii_remote = says("Wii Remote") && !says("Classic") && !says("Pro Controller");
        if (d.wii_remote) d.face[2] = d.face[3] = SDL_GAMEPAD_BUTTON_LABEL_UNKNOWN;
    }
    if (d.type == SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_JOYCON_RIGHT) std::copy(std::begin(kRightJoyCon), std::end(kRightJoyCon), d.face);
    return d;
}

static ButtonMap only(std::initializer_list<int> codes) {
    ButtonMap m;
    m.code.fill(kNone);
    std::copy(codes.begin(), codes.end(), m.code.begin());
    return m;
}

ButtonMap by_position() {
    return only({SDL_GAMEPAD_BUTTON_EAST, SDL_GAMEPAD_BUTTON_SOUTH, SDL_GAMEPAD_BUTTON_NORTH, SDL_GAMEPAD_BUTTON_WEST, SDL_GAMEPAD_BUTTON_LEFT_SHOULDER,
                 SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER, kLeftTrigger, kRightTrigger, SDL_GAMEPAD_BUTTON_BACK, SDL_GAMEPAD_BUTTON_START, SDL_GAMEPAD_BUTTON_LEFT_STICK,
                 SDL_GAMEPAD_BUTTON_RIGHT_STICK, SDL_GAMEPAD_BUTTON_DPAD_UP, SDL_GAMEPAD_BUTTON_DPAD_DOWN, SDL_GAMEPAD_BUTTON_DPAD_LEFT, SDL_GAMEPAD_BUTTON_DPAD_RIGHT});
}

ButtonMap usual_buttons(const Pad& pad) {
    ButtonMap m = by_position();
    if (pad.type == SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_JOYCON_LEFT) return m;  // arrows, and on a Switch the right one is A
    constexpr SDL_GamepadButtonLabel wanted[] = {SDL_GAMEPAD_BUTTON_LABEL_A, SDL_GAMEPAD_BUTTON_LABEL_B, SDL_GAMEPAD_BUTTON_LABEL_X, SDL_GAMEPAD_BUTTON_LABEL_Y};
    const bool letters = std::find(std::begin(pad.face), std::end(pad.face), wanted[0]) != std::end(pad.face);
    for (int i = 0; i < 4; i++)
        for (int f = 0; f < 4; f++)
            if (letters ? pad.face[f] == wanted[i] : f == i) m.code[i] = kFace[f];
    return m;
}

bool letters_differ(const Pad& pad) { return !is_sony(pad) && usual_buttons(pad) != by_position(); }

ButtonMap with_face(const Pad& pad, bool letters) {
    ButtonMap m = letters ? usual_buttons(pad) : by_position();
    m.borrow_as(buttons(pad), by_position());
    return m;
}

bool set_by_letters(const Pad& pad) { return buttons(pad) == with_face(pad, true); }

bool is_sony(const Pad& pad) { return pad.face[0] == SDL_GAMEPAD_BUTTON_LABEL_CROSS; }

static std::string stored_at(const Pad& pad) { return pad.key.empty() ? kAnyPad : kAnyPad + ("@" + pad.key); }

ButtonMap buttons(const Pad& pad) {
    const ButtonMap usual = usual_buttons(pad), any = read(kAnyPad, usual, usual);
    return pad.key.empty() ? any : read(stored_at(pad), any, usual);
}

void keep(const Pad& pad, const ButtonMap& map) { write(stored_at(pad), map); }

void reset_buttons(const Pad& pad) {
    options::set(stored_at(pad), "");
    if (const ButtonMap usual = usual_buttons(pad); buttons(pad) != usual) keep(pad, usual);
}

bool asked(const Pad& pad) { return options::number("pad_asked@" + pad.key, 0) != 0; }
void set_asked(const Pad& pad) { options::set("pad_asked@" + pad.key, 1); }

Push scaled(float x, float y, const Zone& zone) {
    const float length = std::hypot(x, y), dead = (float)zone.dead / 100;
    if (length <= dead) return {};
    const float s = std::min(1.0f, (length - dead) / ((float)zone.full / 100 - dead)) / length;
    return {x * s, y * s};
}

Sticks sticks(const Pad& pad) {
    const Map<4> usual{{15, 100, 15, 100}}, any = read(kSticks, usual, usual), m = pad.key.empty() ? any : read(kSticks + ("@" + pad.key), any, usual);
    for (int i = 0; i < 4; i++)
        if (i % 2 ? m.code[i] < kFullLeast || m.code[i] > 100 : m.code[i] < 0 || m.code[i] > kDeadMost) return {};
    return {{m.code[0], m.code[1]}, {m.code[2], m.code[3]}};
}

void keep(const Pad& pad, const Sticks& s) { write(pad.key.empty() ? kSticks : kSticks + ("@" + pad.key), Map<4>{{s.left.dead, s.left.full, s.right.dead, s.right.full}}); }

static int selecting(const ButtonMap& map) { return map.code[0] == SDL_GAMEPAD_BUTTON_SOUTH ? SDL_GAMEPAD_BUTTON_SOUTH : SDL_GAMEPAD_BUTTON_EAST; }
bool selects(const ButtonMap& map, int code) { return code == selecting(map); }

// The face button with the game's B; none has it, or it selects: the other one of the bottom and the right button
bool goes_back(const ButtonMap& map, int code) {
    const int select = selecting(map), b = map.code[1];
    const bool face = std::find(std::begin(kFace), std::end(kFace), b) != std::end(kFace);
    return code == (face && b != select ? b : select == SDL_GAMEPAD_BUTTON_SOUTH ? SDL_GAMEPAD_BUTTON_EAST : SDL_GAMEPAD_BUTTON_SOUTH);
}

std::string list_hint(const Pad& pad) {
    if (pad.key.empty()) return "";
    const ButtonMap map = buttons(pad);
    const auto back = std::find_if(std::begin(kFace), std::end(kFace), [&](int code) { return goes_back(map, code); });
    return text("pick_buttons", {mark(pad, selecting(map)), mark(pad, *back)});
}

KeyMap usual_keys() {
    return only({SDL_SCANCODE_K, SDL_SCANCODE_J, SDL_SCANCODE_L, SDL_SCANCODE_I, SDL_SCANCODE_Q, SDL_SCANCODE_E, SDL_SCANCODE_LSHIFT, SDL_SCANCODE_C,
                 SDL_SCANCODE_TAB, SDL_SCANCODE_RETURN, SDL_SCANCODE_X, SDL_SCANCODE_V, SDL_SCANCODE_1, SDL_SCANCODE_2, SDL_SCANCODE_3, SDL_SCANCODE_4,
                 SDL_SCANCODE_W, SDL_SCANCODE_S, SDL_SCANCODE_A, SDL_SCANCODE_D, SDL_SCANCODE_UP, SDL_SCANCODE_DOWN, SDL_SCANCODE_LEFT, SDL_SCANCODE_RIGHT});
}

static bool of_mouse(int code) { return (code > kMouse + SDL_BUTTON_LEFT && code < kMouse + 32) || code == kWheelUp || code == kWheelDown; }

KeyMap keys() {
    const KeyMap m = read(kKeyMap, usual_keys(), usual_keys());
    return std::all_of(m.code.begin(), m.code.end(), [](int c) { return c < SDL_SCANCODE_COUNT || of_mouse(c); }) ? m : usual_keys();
}

void keep(const KeyMap& map) { write(kKeyMap, map); }

bool key_assignable(int code) {
    if (code >= SDL_SCANCODE_COUNT) return of_mouse(code);
    return code != SDL_SCANCODE_UNKNOWN && code != SDL_SCANCODE_ESCAPE && code != SDL_SCANCODE_F10 && code != SDL_SCANCODE_F11 && code != SDL_SCANCODE_LALT &&
           code != SDL_SCANCODE_LGUI && code != SDL_SCANCODE_RGUI;
}

int second_key(const KeyMap& map, int slot) { return slot == 0 && map.slot_of(SDL_SCANCODE_SPACE) == kNone ? SDL_SCANCODE_SPACE : kNone; }

bool easy() { return options::number("easy_buttons", 1) != 0; }

std::vector<std::string> names(bool easy) {
    std::vector<std::string> n = ui::text_list("wiiu_buttons");
    n.resize(kButtons);
    if (easy) {
        n[kGameMenu] = n[kPlus];
        n[kPlus] = text("menu_button_settings");
        n[13] += " (" + text("drc_open_menu") + ")";
    } else n[kGameMenu] = text("drc_open_menu");
    if (level_page::wanted()) n[4] += " (" + text("opt_level_map") + ")";
    for (const char* stick : {"left_stick_way", "right_stick_way"})
        for (const char* way : {"\u2191", "\u2193", "\u2190", "\u2192"}) n.push_back(text(stick, {way}));
    for (const char* action : {"act_save_state", "act_load_state", "act_mute", "act_fast", "opt_perf", "pc_fullscreen", "pc_two_windows"}) n.push_back(text(action));
    return n;
}

// The game's text fonts have neither PlayStation's signs nor the minus sign: one of them would bring the whole sentence in another font
std::string word(const std::string& mark) {
    static constexpr const char* kWords[][2] = {{"\u2715", "btn_cross"}, {"\u25CB", "btn_circle"}, {"\u25A1", "btn_square"}, {"\u25B3", "btn_triangle"}};
    for (const auto& w : kWords)
        if (mark == w[0]) return text(w[1]);
    return mark == "\u2212" ? "\u2013" : mark;
}

std::string mark(const Pad& pad, int code) {
    static constexpr struct {
        const char *text, *shape;
    } kOther[] = {{"A", "btn_cross"}, {"B", "btn_circle"}, {"X", "btn_square"}, {"Y", "btn_triangle"}};
    const std::string name = short_mark(pad, code);
    if (!pad.key.empty()) return name.empty() ? "\u2014" : word(name);
    for (int i = 0; i < 4; i++)
        if (code == kFace[i]) return std::string(kOther[i].text) + " / " + text(kOther[i].shape);
    switch (code) {
    case SDL_GAMEPAD_BUTTON_LEFT_SHOULDER: return "L1 / LB";
    case SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER: return "R1 / RB";
    case kLeftTrigger: return "L2 / LT";
    case kRightTrigger: return "R2 / RT";
    case SDL_GAMEPAD_BUTTON_BACK: return "Select / View";
    case SDL_GAMEPAD_BUTTON_START: return "Start / Menu";
    case SDL_GAMEPAD_BUTTON_DPAD_UP:
    case SDL_GAMEPAD_BUTTON_DPAD_DOWN:
    case SDL_GAMEPAD_BUTTON_DPAD_LEFT:
    case SDL_GAMEPAD_BUTTON_DPAD_RIGHT: return ui::text_list("wiiu_buttons").at(12 + code - SDL_GAMEPAD_BUTTON_DPAD_UP);
    default: return name.empty() ? "\u2014" : name;
    }
}

std::string place(const Pad& pad, int code) {
    static constexpr const char* kPlaces[] = {"btn_bottom", "btn_right", "btn_left", "btn_top"};
    for (int i = 0; i < 4; i++)
        if (code == kFace[i]) return text(kPlaces[i], {mark(pad, code)});
    return mark(pad, code);
}

// The usual names of the maker's buttons: no controller tells what is printed on it
std::string short_mark(const Pad& pad, int code) {
    enum Maker { Other, Sony, Nintendo, JoyCons, LeftJoyCon, RightJoyCon, GameCube, Steam, WiiRemote, Makers };
    static constexpr const char *kShapes[] = {"\u2715", "\u25CB", "\u25A1", "\u25B3"}, *kLetters[] = {"A", "B", "X", "Y"}, *kRemote[] = {"B", "A", "1", "2"}, *kSideways[] = {"\u2193", "\u2192", "\u2190", "\u2191"},
                                 *kArrows[] = {"\u2191", "\u2193", "\u2190", "\u2192"};
    static constexpr int kCodes[] = {SDL_GAMEPAD_BUTTON_LEFT_SHOULDER, SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER, kLeftTrigger, kRightTrigger, SDL_GAMEPAD_BUTTON_BACK, SDL_GAMEPAD_BUTTON_START, SDL_GAMEPAD_BUTTON_LEFT_STICK,
                                     SDL_GAMEPAD_BUTTON_RIGHT_STICK, SDL_GAMEPAD_BUTTON_MISC1, SDL_GAMEPAD_BUTTON_RIGHT_PADDLE1, SDL_GAMEPAD_BUTTON_LEFT_PADDLE1, SDL_GAMEPAD_BUTTON_RIGHT_PADDLE2, SDL_GAMEPAD_BUTTON_LEFT_PADDLE2,
                                     SDL_GAMEPAD_BUTTON_MISC2, SDL_GAMEPAD_BUTTON_MISC3, SDL_GAMEPAD_BUTTON_MISC4, SDL_GAMEPAD_BUTTON_MISC5, SDL_GAMEPAD_BUTTON_MISC6, SDL_GAMEPAD_BUTTON_TOUCHPAD};
    static constexpr const char* kNames[Makers][std::size(kCodes)] = {
        {"LB", "RB", "LT", "RT", "Select", "Start", "L3", "R3", "Share", "P1", "P3", "P2", "P4", "M2", "M3", "M4", "M5", "M6", "Touchpad"},
        {"L1", "R1", "L2", "R2", "Create", "Options", "L3", "R3", "Mic", "RB", "LB", "R Fn", "L Fn", "M2", "M3", "M4", "M5", "M6", "Touchpad"},
        {"L", "R", "ZL", "ZR", "\u2212", "+", "L3", "R3", "Capture", "GR", "GL", "P2", "P4", "C", "M3", "M4", "M5", "M6", "Touchpad"},
        {"L", "R", "ZL", "ZR", "\u2212", "+", "L3", "R3", "Capture", "R SR", "L SL", "R SL", "L SR", "C", "M3", "M4", "M5", "M6", "Touchpad"},
        {"SL", "SR", "ZL", "", "", "\u2212", "L3", "", "Capture", "", "L", "", "ZL", "", "", "", "", "", ""},
        {"SL", "SR", "", "ZR", "", "+", "R3", "", "", "R", "", "ZR", "", "C", "", "", "", "", ""},
        {"ZL", "Z", "L", "R", "\u2212", "Start", "L3", "R3", "Capture", "P1", "P3", "P2", "P4", "C", "L", "R", "M5", "M6", "Touchpad"},
        {"L1", "R1", "L2", "R2", "Select", "Start", "L3", "R3", "QAM", "R4", "L4", "R5", "L5", "M2", "M3", "M4", "M5", "M6", "Touchpad"},
        {"C", "", "Z", "", "\u2212", "+"}};
    if (code == kNone || !(pad.has >> bit_of(code) & 1)) return "";
    const Maker maker = pad.wii_remote                                               ? WiiRemote
                        : pad.type == SDL_GAMEPAD_TYPE_GAMECUBE                      ? GameCube
                        : pad.type == SDL_GAMEPAD_TYPE_STEAM                         ? Steam
                        : pad.type == SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_JOYCON_LEFT   ? LeftJoyCon
                        : pad.type == SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_JOYCON_RIGHT  ? RightJoyCon
                        : pad.type == SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_JOYCON_PAIR   ? JoyCons
                        : is_sony(pad)                                               ? Sony
                        : pad.face[0] == SDL_GAMEPAD_BUTTON_LABEL_B                  ? Nintendo
                                                                                     : Other;
    for (int f = 0; f < 4; f++)
        if (code == kFace[f]) return maker == Sony ? kShapes[f] : maker == LeftJoyCon ? kSideways[f] : maker == WiiRemote ? kRemote[f] : letter(pad.face[f]) ? letter(pad.face[f]) : kLetters[f];
    if (code >= SDL_GAMEPAD_BUTTON_DPAD_UP && code <= SDL_GAMEPAD_BUTTON_DPAD_RIGHT) return kArrows[code - SDL_GAMEPAD_BUTTON_DPAD_UP];
    static constexpr struct {
        SDL_GamepadType type;
        const char *back, *start;
    } kSmall[] = {{SDL_GAMEPAD_TYPE_XBOXONE, "View", "Menu"}, {SDL_GAMEPAD_TYPE_XBOX360, "Back", "Start"}, {SDL_GAMEPAD_TYPE_PS4, "Share", "Options"}, {SDL_GAMEPAD_TYPE_PS3, "Select", "Start"}};
    for (const auto& s : kSmall)
        if (pad.type == s.type && (code == SDL_GAMEPAD_BUTTON_BACK || code == SDL_GAMEPAD_BUTTON_START)) return code == SDL_GAMEPAD_BUTTON_BACK ? s.back : s.start;
    const auto* at = std::find(std::begin(kCodes), std::end(kCodes), code);
    const char* name = at == std::end(kCodes) ? nullptr : kNames[maker][at - kCodes];
    return name ? name : "";
}

std::string short_marks(const Pad& pad, const ButtonMap& map, bool easy) {
    if (pad.key.empty()) return "";
    std::string all;
    for (int i = 0; i < kButtons; i++) all += (i ? "," : "") + short_mark(pad, map.code[i != kPlus || !easy ? i : kGameMenu]);
    return all;
}

static std::string mouse_mark(int code) {
    switch (code) {
    case kWheelUp: return "WUP";
    case kWheelDown: return "WDN";
    case kMouse + SDL_BUTTON_RIGHT: return "MR";
    case kMouse + SDL_BUTTON_MIDDLE: return "MM";
    default: return "M" + std::to_string(code - kMouse);
    }
}

std::string key_marks(const KeyMap& map) {
    std::string all;
    for (int i = 0; i < kButtons; i++) all += (i ? "," : "") + (of_mouse(map.code[i]) ? mouse_mark(map.code[i]) : button_art::key_label(key_name(map.code[i])));
    return all;
}

button_art::Style style(const Pad& pad) {
    using button_art::Style;
    switch (pad.type) {
    case SDL_GAMEPAD_TYPE_XBOX360:
    case SDL_GAMEPAD_TYPE_XBOXONE: return Style::Xbox;
    case SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_PRO:
    case SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_JOYCON_LEFT:
    case SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_JOYCON_RIGHT:
    case SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_JOYCON_PAIR: return Style::Nintendo;
    default: return is_sony(pad) ? Style::PlayStation : pad.key.empty() ? Style::WiiU : Style::Letters;
    }
}

Pad pad_like(button_art::Style style) {
    Pad p;
    p.key = "-";
    if (style == button_art::Style::PlayStation) p.face[0] = SDL_GAMEPAD_BUTTON_LABEL_CROSS;
    else if (style == button_art::Style::Xbox) p.type = SDL_GAMEPAD_TYPE_XBOXONE, p.face[0] = SDL_GAMEPAD_BUTTON_LABEL_A, p.face[1] = SDL_GAMEPAD_BUTTON_LABEL_B, p.face[2] = SDL_GAMEPAD_BUTTON_LABEL_X, p.face[3] = SDL_GAMEPAD_BUTTON_LABEL_Y;
    else p.face[0] = SDL_GAMEPAD_BUTTON_LABEL_B, p.face[1] = SDL_GAMEPAD_BUTTON_LABEL_A, p.face[2] = SDL_GAMEPAD_BUTTON_LABEL_Y, p.face[3] = SDL_GAMEPAD_BUTTON_LABEL_X;
    return p;
}

static std::string layout_name(int code) {
    switch (code) {
    case kNone: return "\u2014";
    case SDL_SCANCODE_UP: return "\u2191";
    case SDL_SCANCODE_DOWN: return "\u2193";
    case SDL_SCANCODE_LEFT: return "\u2190";
    case SDL_SCANCODE_RIGHT: return "\u2192";
    default: return SDL_GetKeyName(SDL_GetKeyFromScancode((SDL_Scancode)code, SDL_KMOD_NONE, false));
    }
}

// as the player's layout names the key; one the game cannot draw by its place, unless that names another key
std::string key_name(int code) {
    if (of_mouse(code))
        return code == kWheelUp                     ? text("wheel_up")
               : code == kWheelDown                 ? text("wheel_down")
               : code == kMouse + SDL_BUTTON_RIGHT  ? text("mouse_right")
               : code == kMouse + SDL_BUTTON_MIDDLE ? text("mouse_middle")
                                                    : text("mouse_other", {std::to_string(code - kMouse)});
    const std::string name = layout_name(code);
    if (code == kNone || !button_art::key_label(name).empty()) return name;
    const std::string other = SDL_GetScancodeName((SDL_Scancode)code), label = button_art::key_label(other);
    if (label.empty()) return name;
    for (int c = SDL_SCANCODE_A; c < SDL_SCANCODE_COUNT; c++)
        if (c != code && button_art::key_label(layout_name(c)) == label) return name;
    return other;
}

}  // namespace desktop::controls
