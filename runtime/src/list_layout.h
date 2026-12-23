#pragma once

#include <vector>

#include "card_layout.h"

namespace list_layout {

inline constexpr float kShopList = -46, kGalleryList = -58, kLargest = 1.5f;

float extra(card_layout::Scale part);
float size(card_layout::Scale part);
float place(float list, card_layout::Scale part, float y);

std::vector<card_layout::Piece> button(card_layout::Scale part);
std::vector<card_layout::Piece> shop_paper(card_layout::Scale part);
std::vector<card_layout::Piece> selling_paper(card_layout::Scale part);
std::vector<card_layout::Piece> shop_board(card_layout::Scale part);
std::vector<card_layout::Piece> gallery_paper(card_layout::Scale part);
std::vector<card_layout::Piece> gallery_board(card_layout::Scale part);
std::vector<card_layout::Piece> songs_board(card_layout::Scale part);
std::vector<card_layout::Piece> cover(card_layout::Scale part);
std::vector<card_layout::Piece> cover_edge(card_layout::Scale part);

}
