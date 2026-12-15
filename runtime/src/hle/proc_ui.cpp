#include "../runtime.h"

#include <algorithm>
#include <mutex>
#include <thread>
#include <vector>

namespace {

constexpr uint32_t kStatusForeground = 0, kStatusBackground = 1, kStatusReleasing = 2, kStatusExit = 3;
constexpr uint32_t kCbAcquireForeground = 0, kCbReleaseForeground = 1, kCbExit = 2, kCbNetIoStart = 3, kCbNetIoStop = 4, kCbHomeButtonDenied = 5, kCbCount = 6;
constexpr uint32_t kMsgAcquireForeground = 0xFACEF000, kMsgReleaseForeground = 0xFACEBACC, kMsgExit = 0xD1E0D1E0, kMsgHomeButtonDenied = 0xCCC0FFEE, kMsgNetIoStartOrStop = 0xAAC0FFEE;
constexpr uint32_t kQueueOffMsgArray = 0x2C, kQueueOffMsgCount = 0x30, kQueueOffFirstIndex = 0x34, kQueueOffUsedCount = 0x38, kQueueMsgCount = 16;

struct ProcUiCallback {
    uint32_t type = 0, fn = 0, param = 0;
    int32_t priority = 0;
};

struct ProcUiState {
    std::mutex mu;
    bool initialized = false, draw_done_release = false, warned = false, in_foreground = true;
    uint32_t status = kStatusForeground;
    uint32_t save_cb = 0, save_cb_ex = 0, save_cb_ex_param = 0, sys_queue = 0;
    std::vector<ProcUiCallback> callbacks;
};

ProcUiState g_procui;

uint32_t sys_queue_locked() {
    if (!g_procui.sys_queue) {
        uint32_t ea = mem::runtime_alloc(0x3C + kQueueMsgCount * 16); if (!ea) return 0;
        st32(ea, 0x6D536751); st32(ea + kQueueOffMsgArray, ea + 0x3C); st32(ea + kQueueOffMsgCount, kQueueMsgCount);
        g_procui.sys_queue = ea;
    }
    return g_procui.sys_queue;
}

bool receive_sys_message(uint32_t& data0, uint32_t& data1) {
    std::lock_guard<std::mutex> lk(g_procui.mu);
    uint32_t q = sys_queue_locked();
    if (!q || !ld32(q + kQueueOffUsedCount)) return false;
    uint32_t first = ld32(q + kQueueOffFirstIndex), cnt = ld32(q + kQueueOffMsgCount);
    uint32_t at = ld32(q + kQueueOffMsgArray) + 16 * first;
    data0 = ld32(at + 4); data1 = ld32(at + 8);
    st32(q + kQueueOffFirstIndex, cnt ? (first + 1) % cnt : 0); st32(q + kQueueOffUsedCount, ld32(q + kQueueOffUsedCount) - 1);
    return true;
}

void procui_init_internal() {
    std::lock_guard<std::mutex> lk(g_procui.mu);
    if (g_procui.initialized) return;
    g_procui.initialized = true;
    g_procui.draw_done_release = false;
    g_procui.status = kStatusForeground; g_procui.in_foreground = true;
    g_procui.callbacks.clear();
}

void fire_callbacks(Cpu* c, uint32_t type) {
    std::vector<ProcUiCallback> snapshot; { std::lock_guard<std::mutex> lk(g_procui.mu); snapshot = g_procui.callbacks; }
    for (const auto& cb : snapshot) {
        if (cb.type != type || !cb.fn) continue;
        uint32_t r = guest_call(c, cb.fn, {cb.param});
        if (r) LOG("[proc_ui] callback type %u returned error %u", type, r);
    }
}

void procui_init(Cpu* c, bool ex) {
    {
        std::lock_guard<std::mutex> lk(g_procui.mu);
        g_procui.save_cb = ex ? 0 : arg(c, 0);
        g_procui.save_cb_ex = ex ? arg(c, 0) : 0;
        g_procui.save_cb_ex_param = ex ? arg(c, 1) : 0;
    }
    procui_init_internal();
}

}

HLE(coreinit, OSGetSystemMessageQueue) { std::lock_guard<std::mutex> lk(g_procui.mu); ret(c, sys_queue_locked()); }
HLE(proc_ui, ProcUIInit) { procui_init(c, false); }
HLE(proc_ui, ProcUIInitEx) { procui_init(c, true); }

HLE(proc_ui, ProcUIShutdown) {
    {
        std::lock_guard<std::mutex> lk(g_procui.mu);
        if (!g_procui.initialized) return;
        g_procui.initialized = false;
    }
    fire_callbacks(c, kCbExit);
    std::lock_guard<std::mutex> lk(g_procui.mu);
    g_procui.callbacks.clear();
    g_procui.save_cb = g_procui.save_cb_ex = g_procui.save_cb_ex_param = 0;
    g_procui.draw_done_release = false;
}

HLE(proc_ui, ProcUIRegisterCallback) {
    uint32_t type = arg(c, 0);
    if (type >= kCbCount) {
        LOG("[proc_ui] ProcUIRegisterCallback: invalid callback type %u", type);
        return;
    }
    ProcUiCallback cb;
    cb.type = type;
    cb.fn = arg(c, 1);
    cb.param = arg(c, 2);
    int32_t priority = (int32_t)arg(c, 3);
    cb.priority = type == kCbAcquireForeground ? priority : -priority;
    std::lock_guard<std::mutex> lk(g_procui.mu);
    auto& v = g_procui.callbacks;
    size_t pos = v.size(), prev_same = v.size();
    for (size_t i = 0; i < v.size(); i++) {
        if (v[i].type != type) continue;
        if (prev_same == v.size() && v[i].priority > cb.priority) { pos = i; break; }
        if (prev_same != v.size() && v[i].priority >= cb.priority) { pos = prev_same + 1; break; }
        prev_same = i;
        pos = i + 1;
    }
    v.insert(v.begin() + (ptrdiff_t)pos, cb);
}

HLE(proc_ui, ProcUIDrawDoneRelease) { std::lock_guard<std::mutex> lk(g_procui.mu); g_procui.draw_done_release = true; }

HLE(proc_ui, ProcUIProcessMessages) {
    bool blocking = arg(c, 0) != 0;
    uint32_t save_cb, save_cb_ex, save_cb_ex_param;
    bool do_release;
    {
        std::lock_guard<std::mutex> lk(g_procui.mu);
        if (!g_procui.initialized) {
            if (!g_procui.warned) { g_procui.warned = true; LOG("[proc_ui] ProcUIProcessMessages: ProcUI not initialized"); }
            ret(c, kStatusForeground);
            return;
        }
        g_procui.status = g_procui.in_foreground ? kStatusForeground : kStatusBackground;
        do_release = g_procui.draw_done_release;
        if (do_release) { g_procui.in_foreground = false; g_procui.status = kStatusBackground; }
        save_cb = g_procui.save_cb; save_cb_ex = g_procui.save_cb_ex; save_cb_ex_param = g_procui.save_cb_ex_param;
    }
    if (do_release) {
        fire_callbacks(c, kCbReleaseForeground);
        if (save_cb) guest_call(c, save_cb, {});
        if (save_cb_ex) guest_call(c, save_cb_ex, {save_cb_ex_param});
        std::lock_guard<std::mutex> lk(g_procui.mu);
        g_procui.draw_done_release = false;
    }
    uint32_t data0, data1;
    for (;;) {
        bool got = receive_sys_message(data0, data1), exited = false;
        if (got) {
        uint32_t fire = kCbCount;
        {
            std::lock_guard<std::mutex> lk(g_procui.mu);
            if (data0 == kMsgAcquireForeground) { g_procui.status = kStatusForeground; g_procui.in_foreground = true; fire = kCbAcquireForeground; }
            else if (data0 == kMsgExit) { g_procui.status = kStatusExit; fire = kCbExit; }
            else if (data0 == kMsgReleaseForeground) g_procui.status = kStatusReleasing;
            else if (data0 == kMsgHomeButtonDenied) fire = kCbHomeButtonDenied;
            else if (data0 == kMsgNetIoStartOrStop) fire = data1 ? kCbNetIoStart : kCbNetIoStop;
            else LOG("[proc_ui] ProcUIProcessMessages: unknown system message %08X", data0);
        }
        if (fire != kCbCount) fire_callbacks(c, fire);
        if (data0 == kMsgExit) {
            std::lock_guard<std::mutex> lk(g_procui.mu);
            auto& v = g_procui.callbacks;
            v.erase(std::remove_if(v.begin(), v.end(), [](const ProcUiCallback& cb) { return cb.type == kCbExit; }), v.end()); exited = true;
        }
        }
        bool in_fg;
        { std::lock_guard<std::mutex> lk(g_procui.mu); in_fg = g_procui.in_foreground; }
        if (!blocking || in_fg || exited) break;
        if (!got) {
            BlockingScope park;
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
    }
    std::lock_guard<std::mutex> lk(g_procui.mu);
    ret(c, g_procui.status);
}
