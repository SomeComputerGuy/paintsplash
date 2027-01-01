#pragma once
#include <algorithm>
#include <map>
#include <string>
#include <vector>

#include "canvas.h"
#include "game_art.h"

namespace ui::level_art {

constexpr const char *kSpot = "Bln", *kFrame = "IconFrm", *kMario = "Player", *kExit = "Cur_RT", *kCard = "PnlBack_Default", *kNew = "lg_UI_Fld_Item_Check.00", *kUnknown = "Bln.30",
                     *kNote = "ItemIcon.25", *kBook = "ItemIcon.03", *kHeart = "Sheet", *kCards = "Cards", *kSave = "SavePin_Head", *kBonus = "Bln.19";
constexpr float kMargin = 26, kTitleTall = 150, kTitleWide = 440, kBoardY = 164;

struct Layout {
    float unit, wide, high;
    Layout(int w, int h) : unit(std::min(h / 1080.0f, w / 1240.0f)), wide(w / unit), high(h / unit) {}
    float right() const { return wide - kMargin; }
    float bottom() const { return high - kMargin; }
};

struct Art {
    std::map<std::string, ImagePtr> icons;
    ImagePtr cards, book;
    ImagePtr get(const std::string& name) const {
        const auto it = icons.find(name);
        return it == icons.end() ? nullptr : it->second;
    }
};

std::string icon(char kind);
bool load(const std::string& game, const std::string& folder, const std::string& language, const std::string& course, const std::vector<char>& kinds, Art& out);
ImagePtr backdrop(const Art& art, const std::string& folder, const std::string& course, const GameArt* colours, const Layout& at, int w, int h);
int area(const std::string& course);

}  // namespace ui::level_art
