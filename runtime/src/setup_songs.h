#pragma once
#include <algorithm>
#include <iterator>
#include <string_view>

namespace setup_songs {

inline constexpr std::string_view kSongs[] = {"content/sound/stream/BGM_SYS_Title_aac.aac", "content/sound/stream/BGM_FLD_R1_ch1_aac.aac",
                                                "content/sound/stream/BGM_SYS_Title_Rag_aac.aac", "content/sound/stream/BGM_FLD_R1_ch0_aac.aac"};

inline bool first(std::string_view path) { return path == kSongs[0]; }
inline bool later(std::string_view path) { return std::find(std::next(std::begin(kSongs)), std::end(kSongs), path) != std::end(kSongs); }

}  // namespace setup_songs
