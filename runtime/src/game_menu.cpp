#include "game_menu.h"

#include <algorithm>
#include <atomic>
#include <cstring>
#include <mutex>
#include <string_view>
#include <utility>

#include "game_state.h"
#include "input.h"
#include "map_hold.h"
#include "native_rate.h"
#include "release.h"
#include "runtime.h"
#include "savestate.h"

namespace game_menu {
const char* const kPatch = R"ASM([ColorSplashUSv0]
moduleMatches = 0x7467d6cf
0x02323690 = bla import.paintsplash.GameMenuInLevel
0x0265D858 = bla import.paintsplash.GameMenuOnMap
0x024389BC = bla import.paintsplash.GameMessage
[ColorSplashEUv0]
moduleMatches = 0xca6b9a52
0x0232376C = bla import.paintsplash.GameMenuInLevel
0x0265D934 = bla import.paintsplash.GameMenuOnMap
0x02438A98 = bla import.paintsplash.GameMessage
)ASM";

namespace {
constexpr int kFrames = 30;
constexpr uint16_t kPlusSign = 0xE045, kMinusSign = 0xE046, kDownSign = 0xE07A;
constexpr uint32_t kLoaded = 16, kButton = 32, kInShop = 0x1F5, kLongest = 120;
constexpr float kTextWidth = 419;
constexpr char kButtonText[] = "hudStatus_Help";
constexpr std::u16string_view kTouchWords = u"Toca para a";
const release::Code kTouchTest{0x024178C4}, kMessageText{0x0267C540}, kSetText{0x02633A30}, kSetCoverText{0x02416558};
const release::Data kPages{0x100B5F6C}, kAlign{0x10092A74};
std::atomic<uint64_t> g_until{0};
std::atomic<bool> g_easy{true};
std::atomic<Input> g_input{Input::Touch};
std::mutex g_mutex;
std::u16string g_key, g_shown;
bool g_written = false;

bool pulse() { return game_state::frames() / native_rate::pictures(2) & 1; }

bool wanted(bool shown) {
    using namespace game_state;
    if (!g_until.load(std::memory_order_relaxed)) return false;
    if (frames() < g_until && !(now() & (kMenu | kBattle | kCutout))) return shown && pulse();
    g_until = 0;
    return false;
}

template <typename Set>
void write_fitting(Cpu* c, Set set) {
    set();
    if (g_shown.size() < 2 || c->f[1].ps0 <= kTextWidth) return;
    const std::u16string sign = std::exchange(g_shown, u"");
    set();
    g_shown = sign;
}

void write(Cpu* c, uint32_t button) {
    static const uint32_t names = mem::host_alloc(32);
    mem::write_cstr(names, "pTxt", 16);
    mem::write_cstr(names + 16, kButtonText, 16);
    write_fitting(c, [&] {
        c->f[1].ps0 = c->f[1].ps1 = 0;
        guest_call(c, kSetText, {button, 0, names, names + 16, ld32(kAlign), 0, 0, ~0u});
    });
    write_fitting(c, [&] { guest_call(c, kSetCoverText, {button, ld8(button + kInShop), 1}); });
}

uint32_t with_sign(uint32_t text) {
    static const uint32_t own = mem::host_alloc(2 * kLongest + 2);
    std::u16string words;
    for (uint32_t p = text; words.size() < kLongest && ld16(p); p += 2) words += (char16_t)ld16(p);
    if (words.starts_with(kTouchWords)) words.replace(0, kTouchWords.size(), u"A");
    words = (g_shown + u' ' + words).substr(0, kLongest);
    for (size_t i = 0; i <= words.size(); i++) st16(own + 2 * i, words.c_str()[i]);
    return own;
}
}

bool toggle() {
    using namespace game_state;
    if (now() & kMenuOpen) return true;
    map_hold::forget();
    const bool map = map_hold::is_open();  // it closes first
    if (map) map_hold::close();
    g_until = frames() + native_rate::pictures(map ? 3 * kFrames : kFrames);
    return false;
}

uint32_t select() {
    using namespace game_state;
    if (!(now() & (kWorldMap | kMenuOpen))) return input::kPlus;
    return toggle() ? input::kB : 0;
}

void set_easy(bool on) { g_easy = on; }

void used(Input input, const std::string& key) {
    {
        std::lock_guard<std::mutex> lk(g_mutex);
        const bool plain = std::all_of(key.begin(), key.end(), [](char k) { return k >= ' ' && k <= '~'; });
        g_key = plain ? std::u16string(key.begin(), key.end()) : u"";
    }
    g_input = input;
}

std::u16string sign() {
    const Input input = g_input;
    if (input == Input::Pad) return {(char16_t)(g_easy && !(game_state::now() & game_state::kWorldMap) ? kDownSign : kMinusSign)};
    std::lock_guard<std::mutex> lk(g_mutex);
    return input == Input::Keys && !g_key.empty() ? g_key + u':' : u"";
}

void update(Cpu* c) {
    static unsigned loads = 0;
    static std::u16string last;
    const std::u16string now = sign();
    if (const unsigned n = ss::load_count(); n != loads || now != last) loads = n, last = g_shown = now, g_written = false;
    const uint32_t pages = ld32(kPages);
    if (!pages || !ld8(pages + kLoaded)) g_written = false;
    else if (!std::exchange(g_written, true)) write(c, ld32(pages + kButton));
}

HLE(paintsplash, GameMessage) {
    const uint32_t label = c->r[31], text = guest_call(c, kMessageText, {arg(c, 0), arg(c, 1)});
    if (text && !strcmp((const char*)ppc_ptr(label), "Guide_SelectButton"))
        for (uint32_t p = text; const uint16_t sign = ld16(p); p += sign == 0xE ? 8 + ld16(p + 6) : sign == 0xF ? 6 : 2)
            if (sign == kPlusSign || sign == kMinusSign) st16(p, g_easy && g_input == Input::Pad ? kMinusSign : kPlusSign);
    ret(c, text && !strcmp((const char*)ppc_ptr(label), kButtonText) && !g_shown.empty() ? with_sign(text) : text);
}

HLE(paintsplash, GameMenuInLevel) {
    const bool ready = game_state::now() & game_state::kReady;
    if (c->r[3]) map_hold::forget();
    if (wanted(ready) || (ready && map_hold::asks() && pulse())) c->r[3] = 1;
    c->r[10] = ld32(c->r[31] + 0x58);
}

HLE(paintsplash, GameMenuOnMap) {
    const uint32_t touched = guest_call(c, kTouchTest, {arg(c, 0), arg(c, 1), arg(c, 2)});
    const uint32_t button = ld32(c->r[29] + 0x34);
    ret(c, wanted(button && ld8(button + 0x95)) ? 1 : touched);
}
}
