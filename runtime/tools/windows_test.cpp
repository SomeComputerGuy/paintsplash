#include <windows.h>

#include <fcntl.h>
#include <unistd.h>

#include <cerrno>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <map>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

#include "crash_info.h"
#include "gameid.h"
#include "platform.h"
#include "recomp/build_code.h"
#include "recomp/compile.h"
#include "recomp/loader.h"
#include "recomp_table.h"
#include "release.h"
#include "runtime.h"

namespace fs = std::filesystem;

namespace config {
std::string packs_dir;
}

void log_msg(const char* format, ...) {
    va_list a;
    va_start(a, format);
    vfprintf(stderr, format, a);
    fputc('\n', stderr);
    va_end(a);
}

namespace {

constexpr uint32_t kText = release::kCsUsaEntry, kData = 0x10001000, kSlots = 0xC0000000;
constexpr const char* kImports[] = {"TestTick", "TestThrow"};
int g_failed = 0;
unsigned g_ticks = 0, g_entries = 0;

void check(const char* what, bool ok) {
    printf("%s %s\n", ok ? "ok    " : "FAILED", what);
    fflush(stdout);
    g_failed += !ok;
}

class Code {
public:
    void label(const char* name) { labels_[name] = here(); }
    void put(uint32_t w) { words_.push_back(w); }
    void d(uint32_t op, uint32_t rt, uint32_t ra, int32_t v) { put(op << 26 | rt << 21 | ra << 16 | (v & 0xFFFF)); }
    void x(uint32_t rt, uint32_t ra, uint32_t rb, uint32_t op) { put(31u << 26 | rt << 21 | ra << 16 | rb << 11 | op << 1); }
    void load(uint32_t r, uint32_t v) { d(15, r, 0, (int32_t)(v >> 16)), d(24, r, r, (int32_t)(v & 0xFFFF)); }
    void pointer(uint32_t r, const char* name) { pointers_.push_back({here(), name}), load(r, 0); }
    void branch(const char* name, bool link) { jumps_.push_back({words_.size(), name}), put(18u << 26 | link); }
    void branch_if(uint32_t bo, uint32_t bit, const char* name) { jumps_.push_back({words_.size(), name}), put(16u << 26 | bo << 21 | bit << 16); }
    void import(uint32_t n) { calls_.push_back({here(), n}), put(18u << 26 | 1); }
    void enter() { d(37, 1, 1, -32), put(0x7C0802A6), d(36, 0, 1, 36), d(36, 31, 1, 28), d(36, 30, 1, 24); }
    void leave() { d(32, 31, 1, 28), d(32, 30, 1, 24), d(32, 0, 1, 36), put(0x7C0803A6), d(14, 1, 1, 32), put(0x4E800020); }
    std::string rpx();

private:
    uint32_t here() const { return kText + 4 * (uint32_t)words_.size(); }
    std::vector<uint32_t> words_;
    std::map<std::string, uint32_t> labels_;
    std::vector<std::pair<size_t, std::string>> jumps_;
    std::vector<std::pair<uint32_t, std::string>> pointers_;
    std::vector<std::pair<uint32_t, uint32_t>> calls_;
};

void add32(std::string& s, uint32_t v) {
    for (int i = 24; i >= 0; i -= 8) s += (char)(v >> i);
}
void add16(std::string& s, uint32_t v) { s += (char)(v >> 8), s += (char)v; }

std::string Code::rpx() {
    for (auto& [at, name] : jumps_) words_[at] |= (labels_.at(name) - (kText + 4 * (uint32_t)at)) & (words_[at] >> 26 == 18 ? 0x03FFFFFC : 0xFFFC);
    std::string code, symbols(16, '\0'), strings(1, '\0'), relocations;
    const auto symbol = [&](const std::string& name, uint32_t value, uint32_t section) {
        add32(symbols, (uint32_t)strings.size()), add32(symbols, value), add32(symbols, 0), add16(symbols, 0x1200), add16(symbols, section);
        strings += name + '\0';
        return (uint32_t)symbols.size() / 16 - 1;
    };
    const auto relocation = [&](uint32_t at, uint32_t of, uint32_t type) { add32(relocations, at), add32(relocations, of << 8 | type), add32(relocations, 0); };
    uint32_t imports[std::size(kImports)];
    for (size_t i = 0; i < std::size(kImports); i++) imports[i] = symbol(kImports[i], kSlots + 8 + 8 * (uint32_t)i, 2);
    for (auto& [at, n] : calls_) relocation(at, imports[n], 10);
    for (auto& [at, name] : pointers_) {
        const uint32_t to = labels_.at(name), of = symbol(name, to, 1), i = (at - kText) / 4;
        words_[i] |= to >> 16, words_[i + 1] |= to & 0xFFFF;
        relocation(at + 2, of, 5), relocation(at + 6, of, 4);
    }
    for (uint32_t w : words_) add32(code, w);
    struct Part {
        const char* name;
        uint32_t type, flags, address, link, info, size;
        std::string body;
    };
    std::vector<Part> parts = {{"", 0, 0, 0, 0, 0, 0, ""}, {".text", 1, 6, kText, 0, 0, 0, code}, {".fimport_coreinit", 0x80000002, 6, kSlots, 0, 0, 0, std::string(64, '\0')},
                               {".symtab", 2, 0, 0, 4, 1, 16, symbols}, {".strtab", 3, 0, 0, 0, 0, 0, strings}, {".rela.text", 4, 0, 0, 3, 1, 12, relocations},
                               {".shstrtab", 3, 0, 0, 0, 0, 0, ""}};
    std::vector<uint32_t> names;
    for (const Part& p : parts) names.push_back((uint32_t)parts.back().body.size()), parts.back().body += p.name + std::string(1, '\0');
    std::string head("\x7F" "ELF\1\2\1\xCA\xFE\0\0\0\0\0\0\0", 16), table, bodies;
    add16(head, 0xFE01), add16(head, 20), add32(head, 1), add32(head, kText), add32(head, 0), add32(head, 0x40), add32(head, 0);
    add16(head, 0x34), add16(head, 0), add16(head, 0), add16(head, 40), add16(head, (uint32_t)parts.size()), add16(head, (uint32_t)parts.size() - 1);
    head.resize(0x40);
    for (size_t i = 0; i < parts.size(); i++) {
        const Part& p = parts[i];
        for (uint32_t v : {names[i], p.type, p.flags, p.address, (uint32_t)(0x40 + 40 * parts.size() + bodies.size()), (uint32_t)p.body.size(), p.link, p.info, 4u, p.size}) add32(table, v);
        bodies += p.body;
    }
    return head + table + bodies;
}

std::string test_program() {
    Code c;
    c.enter();
    c.d(11, 0, 3, 1);
    c.branch_if(12, 2, "throws");
    c.d(11, 0, 3, 2);
    c.branch_if(12, 2, "faults");
    c.d(14, 3, 0, 20);
    c.branch("fib", true);
    c.load(9, kData);
    c.d(36, 3, 9, 0);
    c.d(48, 1, 9, 16);
    c.d(48, 2, 9, 20);
    c.d(48, 3, 9, 24);
    c.put(59u << 26 | 4 << 21 | 1 << 16 | 2 << 11 | 3 << 6 | 29 << 1);
    c.d(52, 4, 9, 4);
    c.put(56u << 26 | 5 << 21 | 9 << 16 | 1 << 12 | 32);
    c.put(60u << 26 | 5 << 21 | 9 << 16 | 1 << 12 | 40);
    c.pointer(12, "sum");
    c.put(0x7D8903A6);
    c.d(14, 3, 0, 1000);
    c.put(0x4E800421);
    c.load(9, kData);
    c.d(36, 3, 9, 8);
    c.d(14, 3, 0, 41);
    c.import(0);
    c.load(9, kData);
    c.d(36, 3, 9, 12);
    c.leave();
    c.label("throws");
    c.branch("thrower", true);
    c.leave();
    c.label("faults");
    c.branch("faulter", true);
    c.leave();

    c.label("fib");
    c.enter();
    c.d(11, 0, 3, 2);
    c.branch_if(12, 0, "fib_out");
    c.x(3, 31, 3, 444);
    c.d(14, 3, 3, -1);
    c.branch("fib", true);
    c.x(3, 30, 3, 444);
    c.d(14, 3, 31, -2);
    c.branch("fib", true);
    c.x(3, 3, 30, 266);
    c.label("fib_out");
    c.leave();

    c.label("sum");
    c.d(14, 4, 0, 0);
    c.put(0x7C6903A6);
    c.label("sum_more");
    c.x(4, 4, 3, 266);
    c.d(14, 3, 3, -1);
    c.branch_if(16, 0, "sum_more");
    c.x(4, 3, 4, 444);
    c.put(0x4E800020);

    c.label("thrower");
    c.enter();
    c.import(1);
    c.leave();

    c.label("faulter");
    c.enter();
    c.d(36, 3, 0, 0x100);
    c.branch("fib", true);
    c.leave();
    return c.rpx();
}

uint32_t read32(uint32_t at) {
    uint32_t v;
    memcpy(&v, PPC_MEM_BASE + at, 4);
    return __builtin_bswap32(v);
}
void write32(uint32_t at, uint32_t v) {
    v = __builtin_bswap32(v);
    memcpy(PPC_MEM_BASE + at, &v, 4);
}

void call(uint32_t mode, bool preempt) {
    static Cpu c;
    memset(&c, 0, sizeof c);
    c.r[1] = 0x20000000;
    c.r[3] = mode;
    c.gqr[1] = 0x00040004;
    c.preempt = preempt;
    for (unsigned i = 0; i < g_recomp_func_count; i++)
        if (g_recomp_funcs[i].addr == g_recomp_entry_point) return g_recomp_funcs[i].fn(&c);
    throw std::runtime_error("no entry");
}

bool start(const std::string& folder) {
    if (!platform::map_fixed(PPC_MEM_BASE, 0x100000000ull)) return false;
    platform::no_access(PPC_MEM_BASE, 0x10000);
    std::string error;
    if (!recomp::load_game_code(folder + "/game/code/main.rpx", folder + "/code", error)) {
        printf("%s\n", error.c_str());
        return false;
    }
    g_ppc_text_table = (PpcFunc*)calloc(0x400000, sizeof(PpcFunc));
    for (unsigned i = 0; i < g_recomp_func_count; i++) g_ppc_text_table[(g_recomp_funcs[i].addr - 0x02000000) / 4] = g_recomp_funcs[i].fn;
    crash_info::index_functions();
    return true;
}

void fault(int signal, void* address, uintptr_t) {
    fprintf(stderr, "fault %d at %llx\n", signal, (unsigned long long)((uintptr_t)address - (uintptr_t)PPC_MEM_BASE));
    platform::print_backtrace(-1);
}

std::string output_of(const std::string& command) {
    std::string out;
    if (FILE* p = _popen(command.c_str(), "r")) {
        char buf[512];
        while (fgets(buf, sizeof buf, p)) out += buf;
        _pclose(p);
    }
    return out;
}

struct Counted {
    int& n;
    ~Counted() { n++; }
};

std::string read_text(const std::string& file) {
    std::ifstream in(file, std::ios::binary);
    return {std::istreambuf_iterator<char>(in), {}};
}
void write_text(const std::string& file, const char* text) { std::ofstream(file, std::ios::binary) << text; }

template <class Work>
bool while_held(const std::string& file, DWORD share, Work work) {
    const HANDLE h = CreateFileA(file.c_str(), GENERIC_READ, share, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    std::thread end([h] {
        Sleep(400);
        CloseHandle(h);
    });
    const bool ok = work();
    end.join();
    return ok && h != INVALID_HANDLE_VALUE;
}

void file_tests(const std::string& folder) {
    const std::string saved = folder + "/data00.bin", part = saved + ".part1", in = folder + "/held", out = folder + "/moved";
    const auto put = [&] { return rename(part.c_str(), saved.c_str()) == 0; };
    write_text(saved, "old"), write_text(part, "new");
    check("a save replaces one another program holds for a moment", while_held(saved, FILE_SHARE_READ | FILE_SHARE_WRITE, put) && read_text(saved) == "new");
    write_text(part, "newer");
    check("a save another program holds for a moment gets its name", while_held(part, FILE_SHARE_READ | FILE_SHARE_WRITE, put) && read_text(saved) == "newer");
    check("a save another program holds alone for a moment is read", while_held(saved, 0, [&] { return read_text(saved) == "newer"; }));
    std::error_code e;
    write_text(part, "newest");
    check("settings replace a file another program holds for a moment", while_held(saved, FILE_SHARE_READ | FILE_SHARE_WRITE, [&] {
        fs::rename(part, saved, e);
        return !e;
    }) && read_text(saved) == "newest");
    write_text(part, "after read-only");
    fs::permissions(saved, fs::perms::owner_write, fs::perm_options::remove, e);
    check("a save replaces a read-only one", put() && read_text(saved) == "after read-only");
    write_text(part, "after open");
    const int held = open(saved.c_str(), O_RDONLY);
    check("a file replaces one the program itself holds open", put() && read_text(saved) == "after open");
    close(held);
    fs::create_directories(in);
    write_text(in + "/file", "x");
    check("a folder with a file another program holds for a moment gets its name", while_held(in + "/file", FILE_SHARE_READ | FILE_SHARE_WRITE, [&] {
        fs::rename(in, out, e);
        return !e;
    }) && read_text(out + "/file") == "x");
    const ULONGLONG start = GetTickCount64();
    fs::rename(in, out, e);
    check("a missing file is reported at once", e && rename(part.c_str(), saved.c_str()) != 0 && errno == ENOENT && GetTickCount64() - start < 1000);
    const int fd = open(saved.c_str(), O_RDONLY);
    check("a file open for reading is flushed", fsync(fd) == 0);
    close(fd);
}

void memory_tests() {
    constexpr size_t kChunk = 64 << 10, kSize = 640 << 20;
    uint8_t* const memory = PPC_MEM_BASE + 0x40000000;
    for (size_t at = 0; at < kSize; at += 1 << 20) memory[at] = 1;
    const auto count = [&] {
        size_t n = 0;
        for (size_t at = 0; at < kSize + (16 << 20); at += kChunk) n += platform::ever_touched(memory + at, kChunk);
        return n;
    };
    const ULONGLONG start = GetTickCount64();
    const size_t n = count();
    printf("       %zu parts of the memory looked at in %llu ms\n", n, GetTickCount64() - start);
    check("used memory is found", n == kSize / kChunk);
    platform::give_back(memory + 5 * kChunk, kChunk);
    check("memory given back is not used", count() == n - 1 && !platform::ever_touched(memory + 5 * kChunk, kChunk) && platform::ever_touched(memory + 6 * kChunk, kChunk));
    platform::touch(memory + 4 * kChunk, 4 * kChunk);
    check("and is there again when needed", count() == n && memory[5 * kChunk] == 0 && memory[0] == 1);
    platform::give_back(memory, kSize);
}

int tests(const char* self, const std::string& folder) {
    check("SHA-256", gameid::sha256_hex((const uint8_t*)"abc", 3) == "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");
    fs::create_directories(folder + "/game/code");
    file_tests(folder);
    std::ofstream(folder + "/game/code/main.rpx", std::ios::binary) << test_program();
    const std::string key = recomp::code_cache_key(folder + "/game/code/main.rpx");
    std::vector<std::string> objects;
    std::string error = recomp::compile_code(folder + "/game", folder + "/code", objects);
    if (error.empty()) recomp::finish_code_cache(folder + "/code", key, objects, error);
    check(("the code is made in processes of its own " + error).c_str(), error.empty());
    if (!error.empty()) return 1;
    fs::remove(folder + "/code/parts");
    const auto made = fs::last_write_time(folder + "/code/" + objects.at(0));
    std::vector<std::string> again;
    error = recomp::compile_code(folder + "/game", folder + "/code", again);
    check(("code that stays the same is kept " + error).c_str(), error.empty() && again == objects && fs::last_write_time(folder + "/code/" + objects[0]) == made);
    const bool ready = start(folder);
    check("the code is linked in memory", ready);
    if (!ready) return 1;
    for (const bool preempt : {false, true}) {
        memset(PPC_MEM_BASE + kData, 0, 64);
        write32(kData + 16, 0x3FC00000), write32(kData + 20, 0xC0100000), write32(kData + 24, 0x40400000), write32(kData + 32, 0x05070000);
        call(0, preempt);
        check("calls and recursion", read32(kData) == 6765);
        check("single precision", read32(kData + 4) == 0x40100000);
        check("indirect call and loop", read32(kData + 8) == 500500);
        check("call of the program", read32(kData + 12) == 42 && g_ticks);
        check("packed numbers", read32(kData + 40) >> 16 == 0x0507);
    }
    check("the way through the entry check", g_entries > 1000);
    memory_tests();
    int passed = 0;
    std::string caught;
    try {
        Counted counted{passed};
        call(1, false);
    } catch (const std::runtime_error& e) {
        caught = e.what();
    }
    check("exception through the code", caught == "thrown" && passed == 1);
    const std::string report = output_of("\"\"" + std::string(self) + "\" --fault \"" + folder + "\" 2>&1\"");
    printf("%s", report.c_str());
    char frame[64];
    snprintf(frame, sizeof frame, "game function %08X", kText);
    const size_t at = report.find(frame);
    check("access to a guard page is reported", report.find("fault 11 at 100\n") != std::string::npos);
    check("backtrace through the code", at != std::string::npos && report.find("windows_test.exe+", at) != std::string::npos);
    return g_failed ? 1 : 0;
}

}

extern "C" {
PpcFunc* g_ppc_text_table = nullptr;
void hle_unimplemented(Cpu*, const char* library, const char* name) { throw std::runtime_error(std::string(library) + " " + name); }
void ppc_dispatch(Cpu*) { throw std::runtime_error("ppc_dispatch"); }
void ppc_unimplemented(Cpu*, uint32_t, uint32_t) { throw std::runtime_error("ppc_unimplemented"); }
void ppc_undef_call(Cpu*, uint32_t) { throw std::runtime_error("ppc_undef_call"); }
void ppc_trap(Cpu*, uint32_t) { throw std::runtime_error("ppc_trap"); }
void ppc_resume_failed(Cpu*) { abort(); }
PPC_PRESERVE(preserve_most) uint32_t ppc_entry(Cpu*, uint32_t, uint32_t) {
    char text[32];
    snprintf(text, sizeof text, "%u", ++g_entries);
    return 0;
}
void imp_coreinit_TestTick(Cpu* c) { c->r[3]++, g_ticks++; }
void imp_coreinit_TestThrow(Cpu*) { throw std::runtime_error("thrown"); }
}

int main(int argc, char** argv) {
    if (argc == 7 && !strcmp(argv[1], "--prepare-part")) return recomp::compile_part(argv[3], argv[4], argv[5], (size_t)atoll(argv[6])) ? 0 : 1;
    if (argc == 3 && !strcmp(argv[1], "--fault")) {
        platform::on_fault(fault);
        if (start(argv[2])) call(2, false);
        return 0;
    }
    if (argc != 2) {
        fprintf(stderr, "usage: windows_test NEW_FOLDER\n");
        return 2;
    }
    return tests(argv[0], argv[1]);
}
