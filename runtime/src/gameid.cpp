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
    {Game::ColorSplash, "CS-USA", release::Id::CS_USA, release::kCsUsaEntry,
     "0b6993a5b83e9e0a844c0fea549503ebf728399f64406cae17fd4cff27e219dc"},
    {Game::ColorSplash, "CS-EUR", release::Id::CS_EUR, release::kCsEurEntry,
     "6c6369eaf984994ac64cde79b4244a4622bab5dc153e0e07a4fe5f5d60d7f7b2"},
    {Game::WindWakerHD, "USA", release::Id::USA, 0x028EA120u,
     "c4f0ab300542e0bfc462696850534e71db2ad02288a7eb55e5a4cd4062f16153"},
    {Game::WindWakerHD, "EUR", release::Id::EUR, 0x028EA9E0u,
     "f9f461738949a09481dc1a31c01ad27db813c4c6058fdd7d015624a4146bbf0b"},
    {Game::WindWakerHD, "JPN", release::Id::JPN, 0x028EAC00u,
     "91183a3dffade4931490ed143620ad4fe97cef5e1d24239ab4be215d1959de8f"},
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

std::string game_rpx_path(const std::string& gameDir) {
    const std::string dir = gameDir + "/code";
    for (const char* name : {"main.rpx", "cking.rpx"}) {
        const std::string path = dir + "/" + name;
        if (file_exists(path)) return path;
    }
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
    return dir + "/cking.rpx";
}

std::string game_rpx_name(const std::string& gameDir) {
    std::string path = game_rpx_path(gameDir);
    size_t slash = path.find_last_of('/');
    return slash == std::string::npos ? path : path.substr(slash + 1);
}

}
