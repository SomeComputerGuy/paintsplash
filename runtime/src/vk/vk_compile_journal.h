// SPDX-License-Identifier: MPL-2.0
#pragma once
#include <cstddef>
#include <cstdint>
#include <string>

namespace gfx::compile_journal {
enum Type : uint32_t { kModule = 1, kPipeline = 2, kGlslang = 3, kTranslation = 4 };
size_t open(const std::string& dir, const std::string& key, const std::string& driver);
// a run crashed while it made something only for later (Guessed), with this device and driver version
bool guessed_crashed();
bool left_out(Type type, uint64_t id);
void begin(Type type, uint64_t id);
void end();
struct Scope {
    Scope(Type type, uint64_t id) { begin(type, id); }
    ~Scope() { end(); }
    Scope(const Scope&) = delete;
    Scope& operator=(const Scope&) = delete;
};
// while it lives, what this thread makes is only prepared: the game has not drawn it
struct Guessed {
    explicit Guessed(bool on);
    ~Guessed();
    Guessed(const Guessed&) = delete;
    Guessed& operator=(const Guessed&) = delete;

private:
    bool before_;
};
inline uint64_t id_hash(const void* data, size_t size, uint64_t seed) {
    const uint8_t* p = static_cast<const uint8_t*>(data);
    uint64_t h = 14695981039346656037ull ^ seed;
    for (size_t i = 0; i < size; ++i) h = (h ^ p[i]) * 1099511628211ull;
    return h ? h : 1;
}
inline uint64_t module_id(const uint32_t* words, size_t bytes) { return id_hash(words, bytes, 0x6D6F64756C65ull); }
inline uint64_t glslang_id(const char* src, size_t size, int stage) {
    return id_hash(src, size, 0x676C736C00ull + uint64_t(stage));
}
inline uint64_t pipeline_id(const uint64_t* modules, size_t count) {
    return id_hash(modules, count * sizeof(uint64_t), 0x7069706500ull);
}
}

extern "C" int paintsplash_compile_journal_on_crash(char* out, size_t size);
