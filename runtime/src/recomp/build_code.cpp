#include "build_code.h"

#include <chrono>
#include <climits>
#include <cstdlib>
#include <thread>

#include "../gameid.h"
#include "../runtime.h"
#include "compile.h"
#include "loader.h"
#include "locals.h"

extern "C" const char paintsplash_ops_bc[], paintsplash_ops_bc_end[];

namespace recomp {

std::atomic<size_t> g_compile_done{0}, g_compile_total{0};
std::atomic<unsigned> g_compile_progress{0};
std::atomic<bool> g_compile_cancel{false};

static CompileOptions options_for(const std::string& gameDir, const std::string& outDir, const std::string& features, const std::string& tune) {
    CompileOptions opt;
    opt.rpxPath = gameid::game_rpx_path(gameDir);
    opt.opsBitcode.assign(paintsplash_ops_bc, paintsplash_ops_bc_end);
    opt.outDir = outDir;
    opt.baseKey = code_base_key(opt.rpxPath, features);
    opt.features = features;
    opt.tune = tune;
    if (const char* o = getenv("PAINTSPLASH_RECOMPILE_OPT")) opt.optLevel = atoi(o);
    return opt;
}

#ifdef _WIN32
bool compile_part(const std::string& gameDir, const std::string& outDir, const std::string& memory, size_t index) {
    return compile_part(options_for(gameDir, outDir, "", ""), index, memory);
}
#endif

std::string compile_code(const std::string& gameDir, const std::string& outDir, std::vector<std::string>& objects,
                         const std::string& features, const std::string& tune) {
    CompileOptions opt = options_for(gameDir, outDir, features, tune);
#ifdef _WIN32
    opt.worker = {"--prepare-part", config::packs_dir, gameDir, outDir};
#endif
    opt.jobs = choose_jobs(std::thread::hardware_concurrency());
    if (const char* j = getenv("PAINTSPLASH_RECOMPILE_JOBS")) {
        long jn = strtol(j, nullptr, 10);
        if (jn > 0) opt.jobs = (unsigned)(jn > INT_MAX ? INT_MAX : jn);
    }
    g_compile_done = 0;
    g_compile_total = 0;
    g_compile_progress = 0;
    opt.progress = &g_compile_progress;
    opt.modulesDone = &g_compile_done;
    opt.modulesTotal = &g_compile_total;
    opt.cancel = &g_compile_cancel;
    std::atomic<long> peak{0};
    opt.peakKB = &peak;
    std::atomic<bool> finished{false};
    std::thread progress([&] {
        for (int t = 0; !finished; t++) {
            std::this_thread::sleep_for(std::chrono::milliseconds(100));
            if (t % 100 != 99) continue;
            LOG("[recomp] %zu of %zu modules done, peak memory %ld MB", g_compile_done.load(), g_compile_total.load(), peak.load() / 1024);
        }
    });
    LOG("[recomp] compiling at -O%d with up to %u jobs", opt.optLevel, opt.jobs);
    CompileResult res;
    std::string err;
    bool ok = compile_game_killable(opt, res, err);
    finished = true;
    progress.join();
    objects = res.objects;
    if (err == "cancelled") {
        LOG("[recomp] cancelled: %zu of %zu modules compiled now in %.1f s with %u jobs, peak memory %ld MB", res.compiled, (size_t)g_compile_total.load(),
            res.seconds, res.jobs, peak.load() / 1024);
        return err;
    }
    LOG("[recomp] %s: %zu functions, %zu modules (%zu compiled now), %zu instructions in %.1f s with %u jobs, peak memory %ld MB; registers in locals: %zu "
        "functions, %zu kept in the struct (%s)%s%s", ok ? "done" : "FAILED", res.functions, res.modules, res.compiled, res.instructions, res.seconds,
        res.jobs, peak.load() / 1024, res.localized, res.localFallback, code_switches().c_str(), ok ? "" : ": ", ok ? "" : err.c_str());
    return ok ? "" : err.empty() ? "failed" : err;
}

}  // namespace recomp
