// LLVM compile pipeline for the recompiled game (see compile.h).
#include "compile.h"

#include <llvm/ADT/StringMap.h>
#include <llvm/Support/FileSystem.h>
#include <llvm/TargetParser/Host.h>

#if defined(__aarch64__) && defined(__linux__)
#include <sys/auxv.h>
#endif
#include <dirent.h>
#include <fcntl.h>
#include <signal.h>
#ifdef _WIN32
#include <windows.h>
#else
#include <sys/mman.h>
#include <sys/statvfs.h>
#endif
#include <sys/wait.h>
#include <unistd.h>
#if defined(__linux__)
#include <sys/prctl.h>
#endif

#include <algorithm>
#include <cerrno>
#include <new>
#include <functional>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <fstream>
#include <map>
#include <set>
#include <sstream>
#include <thread>
#include <vector>

#include "../disc/crypto.h"
#include "../gameid.h"
#include "../platform.h"
#include "../release.h"
#include "codegen.h"
#include "emit.h"
#include "locals.h"
#include "program.h"
#include "target.h"

namespace recomp {


std::string host_features() {
    std::string f;
#if defined(__aarch64__) && defined(__linux__)
    unsigned long hw = getauxval(AT_HWCAP);
    if (hw & (1UL << 8)) f += "+lse,";        // HWCAP_ATOMICS
    if (hw & (1UL << 9)) f += "+fullfp16,";   // HWCAP_FPHP
    if (hw & (1UL << 20)) f += "+dotprod,";   // HWCAP_ASIMDDP
    if (hw & (1UL << 15)) f += "+rcpc,";      // HWCAP_LRCPC
    if (hw & (1UL << 12)) f += "+rdm,";       // HWCAP_ASIMDRDM (bit 7 is CRC32)
    unsigned long hw2 = getauxval(AT_HWCAP2);
    const bool sve = hw & (1UL << 22);  // HWCAP_SVE
    const bool sve2 = sve && (hw2 & (1UL << 1));  // HWCAP2_SVE2
    f += sve ? "+sve," : "-sve,";
    f += sve2 ? "+sve2," : "-sve2,";
    f += "-sme";
#elif defined(__aarch64__) && defined(__APPLE__)
    f += "+lse,+fullfp16,+dotprod,+rcpc,+rdm,-sve,-sve2,-sme";
#elif defined(PAINTSPLASH_TARGET_X86_64)
    const auto have = llvm::sys::getHostCPUFeatures();
    for (const char* name : {"avx", "avx2", "bmi", "bmi2", "f16c", "fma", "lzcnt", "movbe"}) {
        if (!f.empty()) f += ",";
        f += (have.lookup(name) ? "+" : "-") + std::string(name);
    }
#elif defined(__aarch64__) && defined(_WIN32)
    if (IsProcessorFeaturePresent(PF_ARM_V81_ATOMIC_INSTRUCTIONS_AVAILABLE)) f += "+lse,";
    if (IsProcessorFeaturePresent(PF_ARM_V82_DP_INSTRUCTIONS_AVAILABLE)) f += "+dotprod,";
    if (IsProcessorFeaturePresent(PF_ARM_V83_LRCPC_INSTRUCTIONS_AVAILABLE)) f += "+rcpc,";
    f += "-sve,-sve2,-sme";
#else
    f += "-sve,-sve2,-sme";
#endif
    return f;
}

std::string host_processor() { return llvm::sys::getHostCPUName().str() + " " + host_features(); }

#if !defined(_WIN32) && !defined(__APPLE__)
static unsigned long long meminfo_bytes(const char* field) {
#if defined(__linux__)
    std::ifstream f("/proc/meminfo");
    std::string line;
    size_t n = strlen(field);
    while (std::getline(f, line))
        if (line.compare(0, n, field) == 0 && line.size() > n && line[n] == ':') return strtoull(line.c_str() + n + 1, nullptr, 10) << 10;
#endif
    (void)field;
    return 0;
}
#endif

#if defined(_WIN32) || defined(__APPLE__)
unsigned long long available_memory_bytes() { return platform::available_memory(); }
unsigned long long total_memory_bytes() { return platform::total_memory(); }
#else
unsigned long long available_memory_bytes() { return meminfo_bytes("MemAvailable"); }

unsigned long long total_memory_bytes() { return meminfo_bytes("MemTotal"); }
#endif

namespace {
size_t work_of(const Program& prog, uint32_t f) {
    size_t n = 0;
    for (uint32_t a = f, end = prog.funcEnd(f); a < end; a += 4) {
        const uint32_t op = prog.word(a) >> 26;
        n += op == 4 || op == 56 || op == 57 || op == 60 || op == 61 ? 16 : 1;
    }
    return n;
}

#if defined(_WIN32) || defined(__APPLE__)
long proc_kb(pid_t pid, const char*) { return (long)(platform::child_memory(pid) >> 10); }
double cpu_seconds(pid_t pid) { return platform::child_seconds(pid); }
#ifdef __APPLE__
double memory_stall_percent() { return platform::memory_short() ? 100 : 0; }
#else
double memory_stall_percent() { return 0; }
#endif
long private_kb(pid_t pid) { return proc_kb(pid, "VmRSS"); }
#else
long proc_kb(pid_t pid, const char* field) {
    std::ifstream f("/proc/" + std::to_string(pid) + "/status");
    std::string line, want = std::string(field) + ":";
    while (std::getline(f, line))
        if (line.rfind(want, 0) == 0) return strtol(line.c_str() + want.size(), nullptr, 10);
    return 0;
}

long private_kb(pid_t pid) {
    std::ifstream f("/proc/" + std::to_string(pid) + "/smaps_rollup");
    if (!f) f.open("/proc/" + std::to_string(pid) + "/smaps");
    std::string line;
    long sum = 0, v = 0;
    while (std::getline(f, line))
        if (sscanf(line.c_str(), "Private_Clean: %ld", &v) == 1 || sscanf(line.c_str(), "Private_Dirty: %ld", &v) == 1) sum += v;
    return sum;
}

double cpu_seconds(pid_t pid) {
    clockid_t clock;
    timespec t;
    return clock_getcpuclockid(pid, &clock) == 0 && clock_gettime(clock, &t) == 0 ? t.tv_sec + t.tv_nsec / 1e9 : 0;
}

double memory_stall_percent() {
    std::ifstream f("/proc/pressure/memory");
    std::string line;
    double v = 0;
    return std::getline(f, line) && sscanf(line.c_str(), "some avg10=%lf", &v) == 1 ? v : 0;
}
#endif

#ifdef _WIN32
bool storage_full(const std::string& dir) { return platform::free_space(dir) < kFullBytes; }
#else
bool storage_full(const std::string& dir) {
    struct statvfs v;
    return statvfs(dir.c_str(), &v) == 0 && (unsigned long long)v.f_bavail * v.f_frsize < kFullBytes;
}
#endif

std::string sha1_hex(const std::string& s) {
    uint8_t h[20];
    disc::sha1((const uint8_t*)s.data(), s.size(), h);
    char hex[41];
    for (int k = 0; k < 20; k++) snprintf(hex + 2 * k, 3, "%02x", h[k]);
    return hex;
}

std::string read_file(const std::string& path) {
    std::ifstream f(path, std::ios::binary);
    return std::string(std::istreambuf_iterator<char>(f), {});
}

std::string object_name(const std::string& from, const std::string& content) {
    return "m_" + from + "_" + sha1_hex(content).substr(0, 16) + ".o";
}

constexpr size_t kFromLength = 42, kNameLength = 61;

bool object_whole(const std::string& dir, const std::string& name) {
    if (name.size() != kNameLength || name.rfind("m_", 0) != 0) return false;
    const std::string content = read_file(dir + "/" + name);
    return !content.empty() && object_name(name.substr(2, 40), content) == name;
}

std::string find_object(const std::string& dir, const std::string& from) {
    std::string found;
    if (DIR* d = opendir(dir.c_str())) {
        while (dirent* e = readdir(d)) {
            const std::string n = e->d_name;
            if (n.compare(0, kFromLength, "m_" + from) == 0 && object_whole(dir, n) && (found.empty() || n < found)) found = n;
        }
        closedir(d);
    }
    return found;
}

std::map<std::string, std::string> read_parts(const std::string& dir) {
    std::map<std::string, std::string> parts;
    std::istringstream in(read_file(dir + "/parts"));
    for (std::string line; std::getline(in, line);)
        if (line.size() == 41 + kNameLength && line[40] == ' ') parts[line.substr(0, 40)] = line.substr(41);
    return parts;
}

struct ModuleSlot {
    char object[64] = {};
    bool kept = false;
    EmitStats st;
    LocalsStats ls;
    ModuleProgress progress;
    char err[1024] = {};
};

struct Plan {
    Program prog;
    Hooks hooks;
    std::string cpu, features, tune;
    std::vector<std::vector<uint32_t>> modules;
    std::vector<std::string> names;
    bool make(const CompileOptions& opt, std::string& err);
    bool compile(const CompileOptions& opt, size_t i, ModuleSlot& s) const;
};
}

bool Plan::make(const CompileOptions& opt, std::string& err) {
    Program base;
    if (!prog.load(opt.rpxPath, err, code_patch() ? &base : nullptr)) return false;
    if (!gameid::select(prog.sha256, prog.entry)) {
        err = "this game version is not supported (RPX sha256 " + prog.sha256 + ")";
        return false;
    }
    if (!hooks.parse(opt.hooksText, err)) return false;

    cpu = opt.cpu.empty() ? kTargetCpu : opt.cpu;
    features = opt.cpu.empty() ? host_features() : "";
    tune = opt.cpu.empty() ? llvm::sys::getHostCPUName().str() : "";

    // Modules are cut in the unpatched executable, so mod pack patches (CodePatch) change only the
    // modules that hold patched code; code caves get modules of their own.
    const size_t moduleSize = opt.moduleSize ? opt.moduleSize : kModuleSize;
    std::vector<uint32_t> cuts;
    {
        const Program* b = code_patch() ? &base : &prog;
        size_t size = 0;
        for (uint32_t f : b->entries) {
            const size_t n = work_of(*b, f);
            if (cuts.empty() || size + n > moduleSize) cuts.push_back(f), size = 0;
            size += n;
        }
    }
    modules.resize(cuts.size());
    size_t caveSize = 0;
    for (uint32_t a : prog.entries) {
        if (a >= prog.caveLo && a < prog.caveHi) {
            const size_t n = work_of(prog, a);
            if (!caveSize || caveSize + n > moduleSize) modules.emplace_back(), caveSize = 0;
            modules.back().push_back(a);
            caveSize += n;
            continue;
        }
        auto it = std::upper_bound(cuts.begin(), cuts.end(), a);
        modules[(it == cuts.begin() ? 0 : it - cuts.begin() - 1)].push_back(a);
    }
    modules.erase(std::remove_if(modules.begin(), modules.end(), [](auto& m) { return m.empty(); }), modules.end());
    names.resize(modules.size());
    for (size_t i = 0; i < modules.size(); i++) {
        std::string d = opt.baseKey + "\ncpu " + cpu + " " + features + " " + tune + " -O" + std::to_string(opt.optLevel) + "\n";
        auto put = [&](uint32_t v) { d.append((const char*)&v, 4); };
        auto isEntry = [&](uint32_t a) { return std::binary_search(prog.entries.begin(), prog.entries.end(), a); };
        if (getenv("PAINTSPLASH_PACK_TRACE") && atoi(getenv("PAINTSPLASH_PACK_TRACE")) && modules[i][0] >= prog.caveLo && modules[i][0] < prog.caveHi)
            d += "pack trace\n";  // emit.cpp, trace()
        std::vector<uint32_t> code = modules[i], copies = inline_copies(prog, hooks, modules[i]);
        code.insert(code.end(), copies.begin(), copies.end());
        for (uint32_t f : code) {
            uint32_t end = prog.funcEnd(f);
            put(f), put(end), put(prog.inText(end) && isEntry(end));
            for (uint32_t a = f; a < end; a += 4) {
                uint32_t w = prog.word(a), op = w >> 26;
                put(w);
                // targets outside the function: a call / tail call when they are entries, else a dispatch
                uint32_t t = 0xFFFFFFFFu;
                if (op == 18) t = (uint32_t)(((int32_t)((w & 0x03FFFFFC) << 6) >> 6) + (w & 2 ? 0 : (int32_t)a));
                else if (op == 16) t = (uint32_t)((int32_t)(int16_t)(w & 0xFFFC) + (w & 2 ? 0 : (int32_t)a));
                if (t != 0xFFFFFFFFu && (t < f || t >= end)) put(t), put(isEntry(t));
            }
        }
        names[i] = sha1_hex(d);
    }
    return true;
}

bool Plan::compile(const CompileOptions& opt, size_t i, ModuleSlot& s) const {
    s.progress.share = 0;
    s.progress.generateFrom = 0;
    s.object[0] = 0;
    s.kept = false;
    std::string tmp = opt.outDir + "/" + names[i] + ".part", from, object, e;
    char name[16];
    snprintf(name, sizeof name, "part_%08X", modules[i][0]);
    auto known = [&](const std::string& ir) {
        from = sha1_hex(opt.partKey + "\ncpu " + cpu + " " + features + " " + tune + " -O" + std::to_string(opt.optLevel) + "\n" + ir);
        if (!opt.partKey.empty()) object = find_object(opt.outDir, from);
        return !object.empty();
    };
    bool ok = compile_module(prog, hooks, modules[i], opt.opsBitcode, name, cpu, features, tune, opt.optLevel, tmp, known, s.st, s.ls, s.progress, e);
    if (ok && !object.empty()) {
        snprintf(s.object, sizeof s.object, "%s", object.c_str());
        s.kept = true;
        return true;
    }
    const int fd = ok ? open(tmp.c_str(), O_RDWR | O_CLOEXEC) : -1;
    ok = ok && fd >= 0 && fsync(fd) == 0;
    if (fd >= 0) close(fd);
    if (ok) object = object_name(from, read_file(tmp));
    if (e.empty() && (!ok || llvm::sys::fs::rename(tmp, opt.outDir + "/" + object))) ok = false, e = "cannot write " + tmp;
    snprintf(s.object, sizeof s.object, "%s", object.c_str());
    snprintf(s.err, sizeof s.err, "%s", e.c_str());
    return ok;
}

#ifdef _WIN32
bool compile_part(const CompileOptions& opt, size_t index, const std::string& memory) {
    auto* slots = (ModuleSlot*)platform::shared_memory(memory);
    if (!slots) return false;
    Plan plan;
    std::string err;
    if (plan.make(opt, err) && index < plan.modules.size()) return plan.compile(opt, index, slots[index]);
    snprintf(slots[index].err, sizeof slots[index].err, "%s", err.c_str());
    return false;
}
#endif

bool compile_game(const CompileOptions& opt, CompileResult& res, std::string& err) {
    auto t0 = std::chrono::steady_clock::now();
    unsigned jobs = opt.jobs ? opt.jobs : choose_jobs(std::thread::hardware_concurrency(), opt.tv);
    res.jobs = jobs;
    Plan plan;
    if (!plan.make(opt, err)) return false;
    const Program& prog = plan.prog;
    const auto& modules = plan.modules;
    const auto& names = plan.names;
    llvm::sys::fs::create_directories(opt.outDir);
    std::vector<size_t> todo;
    std::vector<std::string> objects(modules.size());
    const auto parts = read_parts(opt.outDir);
    for (size_t i = 0; i < modules.size(); i++) {
        auto part = parts.find(names[i]);
        if (part != parts.end() && object_whole(opt.outDir, part->second)) objects[i] = part->second;
        else todo.push_back(i);
    }
    std::ofstream list(opt.outDir + "/parts", std::ios::binary | std::ios::app);
    list << "\n";
    if (opt.modulesTotal) *opt.modulesTotal = todo.size();
    JobRules rules;
    rules.tv = opt.tv;
    rules.total = (long long)total_memory_bytes();
#ifdef __ANDROID__
    rules.quarter = !opt.tv;
#endif
    std::vector<long long> est(modules.size());
    std::vector<size_t> works(modules.size());
    size_t allWork = 0, doneWork = 0;
    for (size_t i = 0; i < modules.size(); i++) {
        size_t work = 0;
        for (uint32_t f : modules[i]) work += work_of(prog, f);
        est[i] = rules.needs(work);
        works[i] = work;
        allWork += work;
    }
    doneWork = allWork;
    for (size_t i : todo) doneWork -= works[i];
    std::stable_sort(todo.begin(), todo.end(), [&](size_t x, size_t y) { return est[x] > est[y]; });
    ModuleSlot* slots = nullptr;
#ifdef _WIN32
    std::string memory;
#endif
    if (!todo.empty()) {
#ifdef _WIN32
        void* m = platform::share_memory(sizeof(ModuleSlot) * modules.size(), memory);
        if (!m) {
#else
        void* m = mmap(nullptr, sizeof(ModuleSlot) * modules.size(), PROT_READ | PROT_WRITE, MAP_SHARED | MAP_ANONYMOUS, -1, 0);
        if (m == MAP_FAILED) {
#endif
            err = "cannot start the compile processes";
            return false;
        }
        slots = (ModuleSlot*)m;
        for (size_t i = 0; i < modules.size(); i++) new (slots + i) ModuleSlot();
    }
    struct Worker {
        pid_t pid;
        size_t module;
        bool stopped;
    };
    std::vector<Worker> running;
    std::deque<size_t> queue(todo.begin(), todo.end());
    std::set<size_t> alone;
    size_t written = 0, kept = 0, instructions = 0, unhandled = 0, localized = 0, localFallback = 0;
    bool failed = false;
    unsigned cap = std::max(1u, jobs), most = 0, calm = 0, pause = 0;
#ifdef _WIN32
    const pid_t self = 0;
#else
    const pid_t self = getpid();
#endif
#ifdef __APPLE__
    const pid_t parent = getppid();
#endif
    auto start = [&](size_t i) {
#ifdef _WIN32
        std::vector<std::string> arguments = opt.worker;
        arguments.insert(arguments.end(), {memory, std::to_string(i)});
        pid_t pid = platform::start_child(arguments, memory);
#else
        pid_t pid = fork();
        if (pid == 0) {
#if defined(__linux__)
            prctl(PR_SET_PDEATHSIG, SIGKILL);
#endif
            if (getppid() != self) _exit(2);
            _exit(plan.compile(opt, i, slots[i]) ? 0 : 1);
        }
#endif
        if (pid < 0) return false;
        running.push_back({pid, i, false});
        most = std::max(most, (unsigned)running.size());
        return true;
    };
    auto fits = [&](long long more) {
        std::vector<PartMemory> parts;
        for (auto& w : running) parts.push_back({est[w.module], (long long)(opt.tv ? private_kb(w.pid) : proc_kb(w.pid, "VmRSS")) << 10});
        return rules.fits((long long)available_memory_bytes(), parts, more);
    };
    while (!failed && (!queue.empty() || !running.empty())) {
#ifdef __APPLE__
        if (getppid() != parent) kill(0, SIGKILL);
#endif
        for (size_t k = 0; k < running.size();) {
            int status = 0;
            pid_t w = waitpid(running[k].pid, &status, WNOHANG);
            if (w == 0 || (w < 0 && errno == EINTR)) {
                k++;
                continue;
            }
            const Worker done = running[k];
            const size_t before = running.size();
            pause = 0;
            running.erase(running.begin() + k);
            const ModuleSlot& s = slots[done.module];
            if (w == done.pid && WIFEXITED(status) && WEXITSTATUS(status) == 0) {
                localized += s.ls.functions;
                localFallback += s.ls.fallback;
                instructions += s.st.instructions;
                unhandled += s.st.unhandled;
                ++(s.kept ? kept : written);
                objects[done.module] = s.object;
                list << names[done.module] << " " << s.object << "\n" << std::flush;
                doneWork += works[done.module];
                if (opt.modulesDone) ++*opt.modulesDone;
                if (opt.tv && !s.kept && cap < jobs && ++calm >= cap) cap++, calm = 0;
            } else if (w == done.pid && WIFEXITED(status)) {
                failed = true;
                err = s.err[0] ? s.err : "failed";
            } else if (w == done.pid && done.stopped) {
                queue.push_front(done.module);
            } else if (w == done.pid && before > 1) {
                alone.insert(done.module);
                queue.push_front(done.module);
                cap = std::max(1u, (unsigned)before - 1);
                calm = 0;
            } else {
                failed = true;
                char at[16];
                snprintf(at, sizeof at, "%08X", modules[done.module].front());
                err = "the compile process ended (signal " + std::to_string(w == done.pid && WIFSIGNALED(status) ? WTERMSIG(status) : 0) + ", game code from " + at + ")";
            }
        }
#ifdef _WIN32
        if (opt.cancel && *opt.cancel) failed = true, err = "cancelled";
#endif
        if (!running.empty() && storage_full(opt.outDir)) {
            failed = true;
            err = kStorageFull;
        }
        const bool stopping = std::any_of(running.begin(), running.end(), [](const Worker& w) { return w.stopped; });
        if (!failed && !stopping && running.size() > 1 && ((long long)available_memory_bytes() < rules.stop_below() || memory_stall_percent() > 10)) {
            kill(running.back().pid, SIGKILL);
            running.back().stopped = true;
            cap = std::max(1u, (unsigned)running.size() - 1);
            calm = 0;
        }
        if (pause) pause--;
        while (!failed && !stopping && !pause && !queue.empty() && running.size() < cap) {
            const size_t i = queue.front();
            if (!running.empty() && (alone.count(i) || alone.count(running[0].module))) break;
            if (!running.empty() && !fits(est[i])) {
                if (opt.tv) pause = 10;
                break;
            }
            if (!start(i)) {
                if (running.empty()) failed = true, err = "cannot start the compile processes";
                break;
            }
            queue.pop_front();
        }
        if (opt.progress) {
            double work = doneWork;
            for (auto& w : running) work += works[w.module] * module_share(slots[w.module].progress, cpu_seconds(w.pid));
            *opt.progress = std::max(opt.progress->load(), (unsigned)std::min(9999.0, 10000 * work / allWork));
        }
        if (opt.peakKB) {
            long sum = proc_kb(self, "VmRSS");
            for (auto& w : running) sum += proc_kb(w.pid, "VmRSS");
            *opt.peakKB = std::max(opt.peakKB->load(), sum);
        }
        if (!running.empty()) usleep(50000);
    }
    for (auto& w : running) kill(w.pid, SIGKILL);
    for (auto& w : running) waitpid(w.pid, nullptr, 0);
#ifdef _WIN32
    if (slots) platform::end_shared_memory(slots, memory);
#else
    if (slots) munmap(slots, sizeof(ModuleSlot) * modules.size());
#endif
    res.jobs = most;
    res.functions = prog.entries.size();
    res.modules = modules.size();
    res.compiled = written;
    res.kept = kept;
    res.objects = objects;
    list.close();
    if (!failed) {
        const std::string path = opt.outDir + "/parts", tmp = path + ".part";
        std::ofstream all(tmp, std::ios::binary | std::ios::trunc);
        for (size_t i = 0; i < modules.size(); i++) all << names[i] << " " << objects[i] << "\n";
        all.close();
        if (all) (void)llvm::sys::fs::rename(tmp, path);
    }
    res.instructions = instructions;
    res.unhandled = unhandled;
    res.localized = localized;
    res.localFallback = localFallback;
    res.seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
    return !failed;
}

namespace {
#ifndef _WIN32
struct ChildResult {
    std::atomic<size_t> done{0}, total{0};
    std::atomic<unsigned> progress{0};
    std::atomic<long> peak{0};
    size_t functions = 0, modules = 0, instructions = 0, unhandled = 0, localized = 0, localFallback = 0, compiled = 0, kept = 0;
    unsigned jobs = 0;
    double seconds = 0;
    char err[2048] = {};
    char objects[65536] = {};
};
#endif

void remove_partial_files(const std::string& dir) {
    if (DIR* d = opendir(dir.c_str())) {
        while (dirent* e = readdir(d)) {
            std::string n = e->d_name;
            if (n.size() > 5 && n.compare(n.size() - 5, 5, ".part") == 0) unlink((dir + "/" + n).c_str());
        }
        closedir(d);
    }
}
}

#ifdef _WIN32
bool compile_game_killable(const CompileOptions& opt, CompileResult& res, std::string& err) {
    const bool ok = compile_game(opt, res, err);
    remove_partial_files(opt.outDir);
    return ok;
}
#else
bool compile_game_killable(const CompileOptions& opt, CompileResult& res, std::string& err) {
    void* mem = mmap(nullptr, sizeof(ChildResult), PROT_READ | PROT_WRITE, MAP_SHARED | MAP_ANONYMOUS, -1, 0);
    if (mem == MAP_FAILED) {
        err = "cannot start the compile process";
        return false;
    }
    ChildResult* sh = new (mem) ChildResult();
    auto t0 = std::chrono::steady_clock::now();
    pid_t parent = getpid();
    static thread_local volatile bool t_tls_allocated;
    t_tls_allocated = true;
    pid_t pid = fork();
    if (pid == 0) {
#if defined(__linux__)
        prctl(PR_SET_PDEATHSIG, SIGKILL);
#endif
        if (getppid() != parent) _exit(2);
        setpgid(0, 0);
        CompileOptions o = opt;
        o.modulesDone = &sh->done;
        o.modulesTotal = &sh->total;
        o.progress = &sh->progress;
        o.peakKB = &sh->peak;
        CompileResult r;
        std::string e;
        bool ok = compile_game(o, r, e);
        sh->functions = r.functions, sh->modules = r.modules, sh->instructions = r.instructions, sh->unhandled = r.unhandled;
        sh->localized = r.localized, sh->localFallback = r.localFallback, sh->compiled = r.compiled, sh->kept = r.kept, sh->jobs = r.jobs, sh->seconds = r.seconds;
        snprintf(sh->err, sizeof sh->err, "%s", e.c_str());
        std::string names;
        for (auto& n : r.objects) names += n + "\n";
        if (names.size() >= sizeof sh->objects) {
            snprintf(sh->err, sizeof sh->err, "too many object files");
            ok = false;
        } else {
            memcpy(sh->objects, names.c_str(), names.size() + 1);
        }
        _exit(ok ? 0 : 1);
    }
    if (pid < 0) {
        munmap(mem, sizeof(ChildResult));
        err = "cannot start the compile process";
        return false;
    }
    setpgid(pid, pid);
    bool killed = false;
    int status = 0;
    for (;;) {
        pid_t w = waitpid(pid, &status, WNOHANG);
        if (opt.modulesDone) *opt.modulesDone = sh->done.load();
        if (opt.modulesTotal) *opt.modulesTotal = sh->total.load();
        if (opt.progress) *opt.progress = sh->progress.load();
        if (opt.peakKB) *opt.peakKB = std::max(opt.peakKB->load(), sh->peak.load());
        if (w == pid || (w < 0 && errno != EINTR)) break;
        if (!killed && opt.cancel && *opt.cancel) {
            kill(pid, SIGKILL);
            killed = true;
        }
        usleep(20000);
    }
    kill(-pid, SIGKILL);
    for (int i = 0; i < 100 && kill(-pid, 0) == 0; i++) usleep(20000);
    remove_partial_files(opt.outDir);
    res.functions = sh->functions, res.modules = sh->modules, res.instructions = sh->instructions, res.unhandled = sh->unhandled;
    res.localized = sh->localized, res.localFallback = sh->localFallback, res.jobs = sh->jobs ? sh->jobs : opt.jobs;
    res.compiled = killed || !WIFEXITED(status) ? sh->done.load() : sh->compiled;
    res.kept = sh->kept;
    res.seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
    bool ok = false;
    if (killed) {
        err = "cancelled";
    } else if (!WIFEXITED(status)) {
        err = "the compile process ended (signal " + std::to_string(WIFSIGNALED(status) ? WTERMSIG(status) : 0) + ")";
    } else {
        ok = WEXITSTATUS(status) == 0;
        if (!ok) err = sh->err[0] ? sh->err : "failed";
        std::istringstream names(sh->objects);
        for (std::string n; std::getline(names, n);)
            if (!n.empty()) res.objects.push_back(n);
    }
    sh->~ChildResult();
    munmap(mem, sizeof(ChildResult));
    return ok;
}
#endif

}  // namespace recomp
