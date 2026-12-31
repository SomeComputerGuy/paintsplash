#pragma once
#include <algorithm>
#include <iterator>
#include <string_view>

namespace setup_songs {

inline constexpr std::string_view kSongs[] = {
    "content/sound/stream/BGM_SYS_Title_aac.aac",
    "content/sound/stream/BGM_FLD_R1_ch1_aac.aac",
    "content/sound/stream/BGM_SYS_Title_Rag_aac.aac",
    "content/sound/stream/BGM_FLD_TN_ch0_aac.aac",
    "content/sound/stream/BGM_FLD_Y1_aac.aac",
    "content/sound/stream/BGM_FLD_G1_aac.aac",
    "content/sound/stream/BGM_FLD_O1_aac.aac",
    "content/sound/stream/BGM_FLD_B1_aac.aac",
    "content/sound/stream/BGM_FLD_V1_aac.aac",
    "content/sound/stream/BGM_FLD_R2_aac.aac",
    "content/sound/stream/BGM_FLD_Y2_aac.aac",
    "content/sound/stream/BGM_FLD_G2_aac.aac",
    "content/sound/stream/BGM_FLD_O2_aac.aac",
    "content/sound/stream/BGM_FLD_B2_aac.aac",
    "content/sound/stream/BGM_FLD_V2_aac.aac",
    "content/sound/stream/BGM_FLD_R3_aac.aac",
    "content/sound/stream/BGM_FLD_Y3_aac.aac",
    "content/sound/stream/BGM_FLD_G4_aac.aac",
    "content/sound/stream/BGM_FLD_O3_aac.aac",
    "content/sound/stream/BGM_FLD_B3_ch0_aac.aac",
    "content/sound/stream/BGM_FLD_V3_ch0_aac.aac",
    "content/sound/stream/BGM_FLD_O4_aac.aac",
};
inline constexpr int kEarly = 4, kCount = (int)std::size(kSongs);
inline constexpr float kAgain = 3;

inline bool first(std::string_view path) { return path == kSongs[0]; }
inline bool later(std::string_view path) { return std::find(kSongs + 1, kSongs + kEarly, path) != kSongs + kEarly; }

// The song after a press on a player's buttons: the next one, or back to the start of this one, early in it the one before.
template <class There>
int step(int song, bool forward, float seconds, There there) {
    if (!forward && seconds >= kAgain) return song;
    int to = song;
    do to = (to + (forward ? 1 : kCount - 1)) % kCount;
    while (to != song && !there(to));
    return to;
}

}  // namespace setup_songs
