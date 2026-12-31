#pragma once
#include <cstdint>
#include <span>
#include <vector>

#include "card_layout.h"

namespace drc_shapes {

uint32_t reserve(uint32_t from);

void fit(uint32_t model, card_layout::Scale part, card_layout::Scale backdrop);
uint32_t file_of(uint32_t model);
const char* name(uint32_t model);
void fit_shade(uint32_t model, card_layout::Scale window);

struct Drawing {
    const char* shape;
    std::vector<card_layout::Piece> (*make)(card_layout::Scale part);
    bool lying = false;  // the shape lies in x and z, a bone sets it upright
};
struct Pose {
    const char* bone;
    card_layout::Point move;
    card_layout::Scale grow{};
};
void draw(uint32_t model, int slot, std::span<const Drawing> drawings, card_layout::Scale part);
void pose(uint32_t model, std::span<const Pose> poses, float amount);
struct Quad {
    const char* shape;
    float left, right, left_share, right_share;
};
void spread(uint32_t model, std::span<const Quad> quads, float side);
uint32_t changed_value(uint32_t model, const char* material, const char* value);
void lower(uint32_t model, const char* bone, float closed, float extra);
void fit_page(uint32_t model, int page, card_layout::Gaps gaps, card_layout::Scale part, bool sheet);
void widen_page(uint32_t model, int page, int pattern, float side);

}
