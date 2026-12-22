#include <cstring>
#include <mutex>
#include <string>
#include <unordered_map>
#include "../runtime.h"
#include "../savestate.h"
uint32_t mem_default_alloc(uint32_t size, int32_t align);
void mem_default_free(uint32_t p);
namespace {
constexpr uint32_t kResultSuccess = 0x00200080;
constexpr uint32_t kResultInvalidParam = 0xC0203780;
constexpr uint32_t kResultNotExist = 0xA021F900;
constexpr uint32_t kResultNotConnected = 0xA0223A00;
constexpr uint32_t kTurnDoneError = 17;
std::mutex g_mutex;
int g_init_counter = 0;
struct RegisteredTask { uint32_t turn_state = 0; };
std::unordered_map<std::string, RegisteredTask> g_tasks;
std::string task_key(uint32_t obj) {
    std::string key;
    const char* id = (const char*)mem::ptr(obj + 8);
    for (int i = 0; i < 8 && id[i]; i++) key.push_back(id[i]);
    return key;
}
uint32_t boss_new(uint32_t obj, uint32_t size) {
    if (obj) return obj;
    uint32_t base = mem_default_alloc(size + 8, 8);
    st32(base, 0xCAFE4321);
    st32(base + 4, size);
    return base + 8;
}
void boss_delete(uint32_t obj) {
    if (!obj) return;
    if (ld32(obj - 8) != 0xCAFE4321) LOG("[nn_boss] Detected memory corruption");
    mem_default_free(obj - 8);
}
uint32_t make_vtable(uint32_t size, PpcFunc dtor, const char* name) {
    uint32_t vtable = mem::runtime_alloc(size, 8);
    memset(mem::ptr(vtable), 0, size);
    st32(vtable + 12, dispatch::register_host(dtor, name));
    return vtable;
}
void keep_state_layout() {
    mem::runtime_alloc(0x28);
    mem::runtime_alloc(sizeof "erreula.rpl");
}
bool task_found(uint32_t obj, uint32_t& turn_state) {
    if (!obj) return false;
    std::string key = task_key(obj);
    std::lock_guard<std::mutex> lk(g_mutex);
    auto it = g_tasks.find(key);
    if (it == g_tasks.end()) return false;
    turn_state = it->second.turn_state;
    return true;
}
void task_registry(Cpu* c, bool erase) {
    uint32_t obj = arg(c, 0);
    if (!obj) { ret(c, kResultInvalidParam); return; }
    std::string key = task_key(obj);
    std::lock_guard<std::mutex> lk(g_mutex);
    if (erase) g_tasks.erase(key);
    else g_tasks.try_emplace(key);
    ret(c, kResultSuccess);
}
void task_get(Cpu* c, int kind) {
    uint32_t state = 0;
    bool found = task_found(arg(c, 0), state);
    uint32_t result = kind == 0 ? state : 0;
    if (kind == 4) result = !found || state == 0 ? kResultNotExist : kResultNotConnected;
    if (found && arg(c, 1)) st32(arg(c, 1), 1);
    if (kind == 2 || kind == 3) ret64(c, result);
    else ret(c, result);
}
}

HLE(nn_boss, Initialize__Q2_2nn4bossFv) {
    std::lock_guard<std::mutex> lk(g_mutex);
    g_init_counter++;
    ret(c, 0);
}
HLE(nn_boss, Finalize__Q2_2nn4bossFv) {
    std::lock_guard<std::mutex> lk(g_mutex);
    g_init_counter--;
}
HLE(nn_boss, IsInitialized__Q2_2nn4bossFv) { std::lock_guard<std::mutex> lk(g_mutex); ret(c, g_init_counter > 0); }

HLE(nn_boss, __dt__Q3_2nn4boss4TaskFv) { if (arg(c, 1) & 1) boss_delete(arg(c, 0)); ret(c, 0); }
static const dispatch::HostName kTaskDtor("nn_boss.Task dtor", imp_nn_boss___dt__Q3_2nn4boss4TaskFv);
HLE(nn_boss, __ct__Q3_2nn4boss4TaskFv) {
    static const uint32_t vtable = (keep_state_layout(), make_vtable(16, imp_nn_boss___dt__Q3_2nn4boss4TaskFv, kTaskDtor.name));
    uint32_t obj = boss_new(arg(c, 0), 0x20);
    st32(obj, 0);
    memset(mem::ptr(obj + 8), 0, 8);
    st32(obj + 0x18, vtable);
    st64(obj + 0x10, 0);
    ret(c, obj);
}
HLE(nn_boss, Initialize__Q3_2nn4boss4TaskFPCc) {
    uint32_t obj = arg(c, 0), task_id_ea = arg(c, 1);
    if (!obj || !task_id_ea) { ret(c, kResultInvalidParam); return; }
    std::string task_id = mem::read_cstr(task_id_ea);
    if (task_id.size() >= 8) { ret(c, kResultInvalidParam); return; }
    st32(obj, 0);
    memcpy(mem::ptr(obj + 8), task_id.data(), task_id.size());
    st8(obj + 8 + task_id.size(), 0);
    ret(c, kResultSuccess);
}

HLE(nn_boss, Register__Q3_2nn4boss4TaskFRQ3_2nn4boss11TaskSetting) {
    if (!arg(c, 1)) ret(c, 0);
    else task_registry(c, false);
}
HLE(nn_boss, Unregister__Q3_2nn4boss4TaskFv) { task_registry(c, true); }
HLE(nn_boss, IsRegistered__Q3_2nn4boss4TaskCFv) {
    uint32_t state = 0;
    ret(c, task_found(arg(c, 0), state) ? 1 : 0);
}

HLE(nn_boss, StartScheduling__Q3_2nn4boss4TaskFb) {
    uint32_t obj = arg(c, 0);
    if (!obj) { ret(c, kResultInvalidParam); return; }
    std::string key = task_key(obj);
    std::lock_guard<std::mutex> lk(g_mutex);
    auto it = g_tasks.find(key);
    if (it != g_tasks.end() && (arg(c, 1) & 0xFF) != 0) it->second.turn_state = kTurnDoneError;
    ret(c, kResultSuccess);
}
HLE(nn_boss, GetTurnState__Q3_2nn4boss4TaskCFPUi) { task_get(c, 0); }
HLE(nn_boss, GetHttpStatusCode__Q3_2nn4boss4TaskCFPUi) { task_get(c, 1); }
HLE(nn_boss, GetContentLength__Q3_2nn4boss4TaskCFPUi) { task_get(c, 2); }
HLE(nn_boss, GetProcessedLength__Q3_2nn4boss4TaskCFPUi) { task_get(c, 3); }
HLE(nn_boss, GetResult__Q3_2nn4boss4TaskCFPUi) { task_get(c, 4); }

HLE(nn_boss, __dt__Q3_2nn4boss17PlayReportSettingFv) { if (arg(c, 1) & 1) boss_delete(arg(c, 0)); ret(c, 0); }
static const dispatch::HostName kPlayReportSettingDtor("nn_boss.PlayReportSetting dtor", imp_nn_boss___dt__Q3_2nn4boss17PlayReportSettingFv);
HLE(nn_boss, __ct__Q3_2nn4boss17PlayReportSettingFv) {
    static const uint32_t vtable = make_vtable(40, imp_nn_boss___dt__Q3_2nn4boss17PlayReportSettingFv, kPlayReportSettingDtor.name);
    uint32_t obj = boss_new(arg(c, 0), 0x1220);
    memset(mem::ptr(obj), 0, 0x1000);
    st8(obj + 0x2A, 125);
    st32(obj + 0x30, 28800);
    st32(obj + 0x3C, 0x76A700);
    st32(obj + 0x18C, 120);
    st32(obj + 0x1000, vtable);
    memset(mem::ptr(obj + 0x1004), 0, 0x1220 - 0x1004);
    ret(c, obj);
}

HLE(nn_boss, Initialize__Q3_2nn4boss17PlayReportSettingFPvUi) {
    uint32_t obj = arg(c, 0), ptr = arg(c, 1), size = arg(c, 2);
    if (!obj || !ptr || size == 0 || size > 0x19000) { LOG("[nn_boss] PlayReportSetting::Initialize: invalid parameter"); return; }
    st8(ptr, 0);
    st16(obj + 0x28, 6);
    st8(obj + 0x2B, ld8(obj + 0x2B) | 3);
    st32(obj + 0x7C0, ld32(obj + 0x7C0) | 2);
    st8(obj + 0x2C, ld8(obj + 0x2C) | 0xA);
    st32(obj + 0x1210, ptr);
    st32(obj + 0x1214, size);
    st32(obj + 0x1218, 0);
    st32(obj + 0x121C, 0);
    for (int i = 0; i < 3; i++) if (!ld8(obj + 0x188 + i)) { st8(obj + 0x188 + i, 102); break; }
    st8(obj + 0x41, 1);
}
HLE(nn_boss, Set__Q3_2nn4boss17PlayReportSettingFPCcUi) { ret(c, 1); }

void boss_ss_save(ss::Writer& w) {
    std::lock_guard<std::mutex> lk(g_mutex);
    w.u32((uint32_t)g_init_counter);
    w.u32((uint32_t)g_tasks.size());
    for (auto& [key, task] : g_tasks) {
        w.str(key);
        w.u32(task.turn_state);
    }
}

void boss_ss_load(ss::Reader& r) {
    int32_t counter = (int32_t)r.u32();
    uint32_t n = r.u32();
    std::unordered_map<std::string, RegisteredTask> tasks;
    for (uint32_t i = 0; i < n && r.ok; i++) {
        std::string key = r.str();
        uint32_t turn_state = r.u32();
        if (r.ok) tasks.emplace(key, RegisteredTask{turn_state});
    }
    std::lock_guard<std::mutex> lk(g_mutex);
    if (r.ok) {
        g_init_counter = counter;
        g_tasks = std::move(tasks);
    } else {
        g_init_counter = 0;
        g_tasks.clear();
    }
}
