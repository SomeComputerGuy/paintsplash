// Save states: snapshot the whole running game (guest memory, guest threads, HLE state) into one
// of 5 slots and restore it later, also in a fresh process. See savestate.cpp for the design.
#pragma once
#include <cstdint>
#include <cstring>
#include <functional>
#include <memory>
#include <string>
#include <type_traits>
#include <vector>

#include "ppc.h"

namespace ss {

// little serializer for host-side state (each module writes its own section)
struct Writer {
    std::vector<uint8_t> b;
    void bytes(const void* p, size_t n) { b.insert(b.end(), (const uint8_t*)p, (const uint8_t*)p + n); }
    template <class T> void pod(const T& v) {
        static_assert(std::is_trivially_copyable<T>::value, "pod");
        bytes(&v, sizeof v);
    }
    void u8(uint8_t v) { pod(v); }
    void u32(uint32_t v) { pod(v); }
    void u64(uint64_t v) { pod(v); }
    void str(const std::string& s) { u32((uint32_t)s.size()); bytes(s.data(), s.size()); }
};

struct Reader {
    const uint8_t* p = nullptr;
    const uint8_t* e = nullptr;
    bool ok = true;
    Reader() = default;
    Reader(const void* d, size_t n) : p((const uint8_t*)d), e((const uint8_t*)d + n) {}
    bool bytes(void* out, size_t n) {
        if (!ok || (size_t)(e - p) < n) { ok = false; if (out) memset(out, 0, n); return false; }
        if (out) memcpy(out, p, n);
        p += n;
        return true;
    }
    template <class T> T pod() {
        T v{};
        bytes(&v, sizeof v);
        return v;
    }
    uint8_t u8() { return pod<uint8_t>(); }
    uint32_t u32() { return pod<uint32_t>(); }
    uint64_t u64() { return pod<uint64_t>(); }
    std::string str() {
        uint32_t n = u32();
        if (!ok || (size_t)(e - p) < n) { ok = false; return {}; }
        std::string s((const char*)p, n);
        p += n;
        return s;
    }
    bool at_end() const { return p == e; }
};

struct FileReader {
    std::function<bool(uint64_t at, void* out, size_t n)> read;
    uint64_t at = 0, end = 0;
    bool ok = true;
    size_t left() const { return (size_t)(end - at); }
    bool bytes(void* out, size_t n) {
        ok = ok && n <= left() && (!out || read(at, out, n));
        if (ok) at += n;
        else if (out) memset(out, 0, n);
        return ok;
    }
    uint32_t u32() {
        uint32_t v = 0;
        bytes(&v, sizeof v);
        return v;
    }
};

// ---- UI / test API (any thread) ----
constexpr int kSlots = 5;
constexpr int kAutoSlots = 2;  // slots kSlots+1.. : written by the auto save only, taking turns
constexpr int kLastSlot = kSlots + kAutoSlots + 1;  // written when the app goes to the background
constexpr int kQuickSlot = kLastSlot + 1;  // written by the player's shortcut
constexpr int kBeforeSlot = kQuickSlot + 1;  // the moment before the shortcut loaded
constexpr int kAllSlots = kBeforeSlot;
struct SlotInfo {
    bool used = false;
    bool compatible = true;
    bool other_packs = false;
    std::string when;  // local time of the save
    int64_t created = 0;  // ... as seconds since 1970 (the app shows it in the device's language)
    std::string area;  // stage name, if known
    std::string path;
    uint64_t bytes = 0;
    uint64_t save_key = 0, order = 0;
};
enum class Fit { Fits, OlderApp, NewerApp, OtherGame, Damaged };
Fit fit(const std::string& file);
SlotInfo slot_info(int slot);           // 1..kAllSlots
bool delete_state(int slot);              // false: it is being written, or the file cannot be deleted
void request_save(int slot, std::function<void(bool ok, const std::string& why)> done = nullptr);
// keep: first saves the moment before into kBeforeSlot; not loaded if that fails, last_result() then says why (Unkept...)
void request_load(int slot, std::function<void(bool ok, const std::string& why)> done = nullptr, bool keep = false);
// the app goes to the background (UI thread): saves into kLastSlot; returns once the game has been
// stopped and its state taken (the rest is written in the background), at most ~1 s
void save_on_leave();
int writes_pending();                   // saves taken but not yet on disk (quitting waits for them)
void set_auto_interval(int minutes);    // 0: no auto saves
// the memory Android has above its low-memory line (MainActivity, every 2 s); below min_headroom_mb (savestate.cpp, 96 MB)
// a save isn't started: the capture's copies could get the game killed
void set_memory_headroom(int mb);
int auto_interval();
enum class Result { None, Saved, Loaded, NoMemory, NotSaved, NotWritten, NotLoaded, UnkeptNoMemory, UnkeptNotSaved, UnkeptNotWritten };
Result leave_outcome();                 // of the last save_on_leave: None while it goes on, then Saved, NoMemory, NotSaved (the game was busy) or NotWritten
struct LastResult {
    Result result = Result::None;
    int slot = 0, serial = 0;
};
LastResult last_result();
// the app's save state picker at start: armed before the game starts, the game thread then waits at
// the first frame boundary after the shader cache replay (before the intro) until a state loaded
// (or failed to) or the hold is released; start_hold_state: 0 off, 1 armed, 2 the game is waiting
void set_start_hold(bool on);
int start_hold_state();
constexpr int kPauseMenu = 1, kPauseBackground = 2;
void set_pause(int reason, bool on);
void look_again();
bool paused();
void wait_left(int ms);
bool wait_while_paused();
// how many states have been loaded (game thread; mods that keep host-side copies read theirs again)
unsigned load_count();

void service(Cpu* c);

// guest memory reader used while validating a snapshot (reads the snapshot's memory, not the live one)
uint32_t snap_ld32(uint32_t ea);

}  // namespace ss
