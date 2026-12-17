// This Source Code Form is subject to the terms of the Mozilla Public License, v. 2.0.
// If a copy of the MPL was not distributed with this file, You can obtain one at https://mozilla.org/MPL/2.0/.
#pragma once
#include <cstdint>
#include <string>

#include "release.h"

namespace gameid {

enum class Game { WindWakerHD, ColorSplash };

struct Build {
    Game game;
    const char* name;
    release::Id releaseId;
    uint32_t entry;
    const char* sha256;
};

const Build* by_sha256(const std::string& hex);
const Build* by_entry(uint32_t entry);
uint32_t entry_of(const char* header);

std::string sha256_hex(const uint8_t* data, size_t n);
std::string sha256_file(const std::string& path);

bool select(const std::string& sha256, uint32_t entry);

std::string game_rpx_path(const std::string& gameDir);
std::string game_rpx_name(const std::string& gameDir);

}
