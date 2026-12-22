#pragma once

#include <string_view>
#include <vector>

#include "card_layout.h"

namespace tutorial_layout {

inline constexpr int kMostPieces = 15;

std::vector<card_layout::Piece> pieces(char tutorial, std::string_view shape, card_layout::Scale part);

}
