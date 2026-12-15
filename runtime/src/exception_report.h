// SPDX-License-Identifier: MPL-2.0
#pragma once
#include <atomic>
#include <cstdlib>
#include <cstdio>
#include <exception>
#include <stdexcept>
#include <string>
#include <utility>

namespace exception_report {
using Sink = void (*)(const char*) noexcept;
inline std::atomic<Sink> sink{nullptr};
inline thread_local char last[4096]{};
inline void remember(const char* message) noexcept {
    size_t i = 0;
    if (!message) message = "unknown exception";
    for (; i < sizeof(last) - 1 && message[i]; ++i) last[i] = message[i];
    last[i] = 0;
    if (message[i]) {
        constexpr char tail[] = " [truncated]";
        for (size_t j = 0; j < sizeof(tail); ++j) last[sizeof(last) - sizeof(tail) + j] = tail[j];
    }
}
inline void record(const char* message) noexcept {
    remember(message);
    if (auto output = sink.load(std::memory_order_acquire)) output(last);
}
[[noreturn]] inline void raise(const char* message) {
    record(message);
    throw std::runtime_error(message);
}
[[noreturn]] inline void raise(const std::string& message) { raise(message.c_str()); }
inline void note(int fd, void (*out)(int, const char*, size_t)) noexcept {
    if (!last[0]) return;
    constexpr char title[] = "\nLast reported runtime error on this thread (may have been caught):\n";
    out(fd, title, sizeof(title) - 1);
    size_t n = 0;
    while (n < sizeof(last) && last[n]) ++n;
    out(fd, last, n);
    out(fd, "\n", 1);
}
struct NoPassThrough {};
[[noreturn, gnu::noinline, gnu::cold]] inline void boundary_failed(const char* context, const char* what) noexcept {
    char message[4096];
    if (what) std::snprintf(message, sizeof(message), "%s: %s", context, what);
    else std::snprintf(message, sizeof(message), "%s: unknown C++ exception", context);
    record(message);
    std::abort();
}
template<class PassThrough = NoPassThrough, class F>
void boundary(const char* context, F&& fn) {
    try { std::forward<F>(fn)(); }
    catch (const PassThrough&) { throw; }
    catch (const std::exception& e) { boundary_failed(context, e.what()); }
    catch (...) { boundary_failed(context, nullptr); }
}
}
