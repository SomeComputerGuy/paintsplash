// This Source Code Form is subject to the terms of the Mozilla Public License, v. 2.0.
// If a copy of the MPL was not distributed with this file, You can obtain one at https://mozilla.org/MPL/2.0/.
#include "gameid.h"

#include <dirent.h>
#include <sys/stat.h>

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <vector>

#include "release.h"
#include "sha256.h"

namespace gameid {
namespace {

const Build kBuilds[] = {
    {"CS-USA", release::Id::CS_USA, release::kCsUsaEntry,
     "0b6993a5b83e9e0a844c0fea549503ebf728399f64406cae17fd4cff27e219dc"},
    {"CS-EUR", release::Id::CS_EUR, release::kCsEurEntry,
     "6c6369eaf984994ac64cde79b4244a4622bab5dc153e0e07a4fe5f5d60d7f7b2"},
};

bool file_exists(const std::string& path) {
    struct stat st {};
    return stat(path.c_str(), &st) == 0 && S_ISREG(st.st_mode);
}

std::string hex_of(const uint8_t* data, size_t n) {
    static const char* digits = "0123456789abcdef";
    std::string s;
    s.resize(2 * n);
    for (size_t i = 0; i < n; i++) s[2 * i] = digits[data[i] >> 4], s[2 * i + 1] = digits[data[i] & 15];
    return s;
}

}

const Build* by_sha256(const std::string& hex) {
    if (hex.size() != 64) return nullptr;
    for (const Build& b : kBuilds)
        if (hex == b.sha256) return &b;
    return nullptr;
}

const Build* by_entry(uint32_t entry) {
    for (const Build& b : kBuilds)
        if (entry == b.entry) return &b;
    return nullptr;
}

uint32_t entry_of(const char* header) {
    const uint8_t* h = (const uint8_t*)header;
    return (uint32_t)h[0x18] << 24 | (uint32_t)h[0x19] << 16 | (uint32_t)h[0x1A] << 8 | h[0x1B];
}

std::string sha256_hex(const uint8_t* data, size_t n) {
    shasum::Sha256 s;
    if (n > 0) s.update(data, n);
    uint8_t out[32];
    s.final(out);
    return hex_of(out, 32);
}

std::string sha256_file(const std::string& path) {
    FILE* f = fopen(path.c_str(), "rb");
    if (!f) return {};
    shasum::Sha256 s;
    uint8_t buf[65536];
    size_t n;
    bool ok = true;
    while ((n = fread(buf, 1, sizeof buf, f)) > 0) s.update(buf, n);
    if (ferror(f)) ok = false;
    fclose(f);
    if (!ok) return {};
    uint8_t out[32];
    s.final(out);
    return hex_of(out, 32);
}

bool select(const std::string& sha256, uint32_t entry) {
    const Build* b = by_sha256(sha256);
    if (!b) b = by_entry(entry);
    if (!b) return false;
    release::select_id(b->releaseId);
    return true;
}

uint64_t title_id(const std::string& gameDir) {
    FILE* f = fopen((gameDir + "/meta/meta.xml").c_str(), "rb");
    if (!f) return 0;
    std::string meta;
    char buf[4096];
    size_t n;
    while ((n = fread(buf, 1, sizeof buf, f)) > 0) meta.append(buf, n);
    fclose(f);
    size_t at = meta.find("<title_id");
    size_t gt = at == std::string::npos ? at : meta.find('>', at);
    if (gt == std::string::npos) return 0;
    size_t i = gt + 1;
    while (i < meta.size() && (meta[i] == ' ' || meta[i] == '\t' || meta[i] == '\n' || meta[i] == '\r')) i++;
    if (i + 16 > meta.size()) return 0;
    uint64_t id = 0;
    for (int k = 0; k < 16; k++) {
        char c = meta[i + k];
        unsigned d = c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : 16;
        if (d > 15) return 0;
        id = id * 16 + d;
    }
    return id;
}

release::Id dump_release(release::Id code, uint64_t title) {
    return code == release::Id::CS_USA && title == 0x000500001F600900ull ? release::Id::CS_JPN : code;
}

std::string game_rpx_path(const std::string& gameDir) {
    const std::string dir = gameDir + "/code";
    if (file_exists(dir + "/main.rpx")) return dir + "/main.rpx";
    DIR* d = opendir(dir.c_str());
    if (d) {
        std::vector<std::string> names;
        while (const dirent* e = readdir(d)) {
            const std::string name = e->d_name;
            if (name.size() > 4 && name.compare(name.size() - 4, 4, ".rpx") == 0) names.push_back(name);
        }
        closedir(d);
        std::sort(names.begin(), names.end());
        for (const std::string& name : names)
            if (file_exists(dir + "/" + name)) return dir + "/" + name;
    }
    return dir + "/main.rpx";
}

std::string game_rpx_name(const std::string& gameDir) {
    std::string path = game_rpx_path(gameDir);
    size_t slash = path.find_last_of('/');
    return slash == std::string::npos ? path : path.substr(slash + 1);
}

}
