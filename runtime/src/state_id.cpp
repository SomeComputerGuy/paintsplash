// This Source Code Form is subject to the terms of the Mozilla Public License, v. 2.0.
// If a copy of the MPL was not distributed with this file, You can obtain one at https://mozilla.org/MPL/2.0/.
#include "state_id.h"

#include <cstdio>
#include <vector>

#include "gameid.h"

namespace gameid {

static std::string meta_value(const std::string& gameDir, const char* tag) {
    FILE* f = fopen((gameDir + "/meta/meta.xml").c_str(), "rb");
    if (!f) return {};
    std::string meta;
    char buf[4096];
    size_t n;
    while ((n = fread(buf, 1, sizeof buf, f)) > 0) meta.append(buf, n);
    fclose(f);
    size_t at = meta.find(std::string("<") + tag);
    size_t gt = at == std::string::npos ? at : meta.find('>', at);
    size_t lt = gt == std::string::npos ? gt : meta.find('<', gt);
    if (lt == std::string::npos) return {};
    std::string v = meta.substr(gt + 1, lt - gt - 1);
    const char* ws = " \t\r\n";
    size_t b = v.find_first_not_of(ws);
    return b == std::string::npos ? std::string() : v.substr(b, v.find_last_not_of(ws) - b + 1);
}

uint64_t state_id(const std::string& gameDir) {
    FILE* f = fopen(game_rpx_path(gameDir).c_str(), "rb");
    if (!f) return 0;
    uint64_t h = 0xcbf29ce484222325ull;
    std::vector<uint8_t> buf(1 << 20);
    size_t n;
    while ((n = fread(buf.data(), 1, buf.size(), f)) > 0)
        for (size_t i = 0; i < n; i++) h = (h ^ buf[i]) * 0x100000001b3ull;
    fclose(f);
    for (const char* tag : {"title_id", "title_version"})
        for (char c : meta_value(gameDir, tag) + '\0') h = (h ^ uint8_t(c)) * 0x100000001b3ull;
    return h;
}

}
