#pragma once
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <string>
#include <vector>

#include "full_state_stream.h"

namespace ss {
inline constexpr uint32_t kSecSaveMark = 'SMRK';
struct SaveMark { uint64_t key = 0, order = 0; };

inline uint64_t save_key(const std::string& dir) {
    namespace fs = std::filesystem;
    std::vector<std::string> files;
    for (const char* part : {"user", "common"}) {
        std::error_code ec;
        const fs::path top = fs::path(dir) / part;
        if (!fs::exists(top, ec)) continue;
        fs::recursive_directory_iterator it(top, ec);
        for (; !ec && it != fs::recursive_directory_iterator(); it.increment(ec)) {
            const std::string name = it->path().filename().string();
            const size_t digits = name.find_last_not_of("0123456789") + 1;
            const bool unfinished = digits < name.size() && digits >= 5 && name.compare(digits - 5, 5, ".part") == 0;
            std::error_code type;
            if (!unfinished && it->is_regular_file(type)) files.push_back(it->path().lexically_relative(dir).generic_string());
        }
        if (ec) return 0;
    }
    std::sort(files.begin(), files.end());
    uint64_t h = 0xCBF29CE484222325ull;
    auto add = [&](const void* p, size_t n) {
        for (size_t i = 0; i < n; i++) h = (h ^ static_cast<const uint8_t*>(p)[i]) * 0x100000001B3ull;
    };
    std::vector<uint8_t> buf(65536);
    for (const std::string& name : files) {
        add(name.c_str(), name.size() + 1);
        FILE* f = fopen((dir + "/" + name).c_str(), "rb");
        if (!f) return 0;
        uint64_t size = 0;
        for (size_t n; (n = fread(buf.data(), 1, buf.size(), f)) > 0; size += n) add(buf.data(), n);
        const bool ok = !ferror(f);
        fclose(f);
        if (!ok) return 0;
        add(&size, sizeof size);
    }
    return h ? h : 1;
}

inline SaveMark read_save_mark(FILE* f, const FullStateHeader& h) {
    SaveMark m;
    uint32_t tag = 0;
    uint64_t n = 0;
    FullStateBlockReader br(f, h);
    if (fseek(f, long(h.header_size), SEEK_SET) != 0 || !br.read(&tag, 4) || !br.read(&n, 8) || tag != kSecSaveMark || n != sizeof m ||
        !br.read(&m, sizeof m)) return {};
    return m;
}
}  // namespace ss
