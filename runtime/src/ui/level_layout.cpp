#include "level_layout.h"

#include <algorithm>

namespace ui::level_layout {

const Level* find(const std::string& course) {
    static const std::vector<Level> all = {
#include "level_layouts.inc"
    };
    const auto it = std::find_if(all.begin(), all.end(), [&](const Level& l) { return course == l.course; });
    return it == all.end() ? nullptr : &*it;
}

Page place(const Level& level, float w, float h) {
    const auto scale = [&](const Page& p) { return std::min(w / p.w, h / p.h); };
    const auto best = std::max_element(level.pages.begin(), level.pages.end(), [&](const Page& a, const Page& b) { return scale(a) < scale(b); });
    Page out = *best;
    const float k = scale(out), x = (w - out.w * k) / 2, y = (h - out.h * k) / 2;
    const auto fit = [&](Rect& r) {
        if (r.w > 0) r = {x + r.x * k, y + r.y * k, r.w * k, r.h * k};
    };
    for (Place& p : out.places) p = {p.scale * k, x + p.x * k, y + p.z * k};
    for (Sheet& s : out.sheets) {
        fit(s.paper);
        s.dot *= k;
    }
    fit(out.card);
    out.which = (size_t)(best - level.pages.begin());
    return out;
}

}  // namespace ui::level_layout
