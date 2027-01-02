#include "level_layout.h"

#include <algorithm>
#include <cmath>

namespace ui::level_layout {

// the table of all levels is built for each answer and goes again, so that only the level on the page is in memory
std::shared_ptr<const Level> find(const std::string& course) {
    std::vector<Level> all = {
#include "level_layouts.inc"
    };
    const auto it = std::find_if(all.begin(), all.end(), [&](const Level& l) { return course == l.course; });
    return it == all.end() ? nullptr : std::make_shared<const Level>(std::move(*it));
}

Page moved(Page out, float k, float x, float y) {
    const auto fit = [&](Rect& r) {
        if (r.w > 0) r = {x + r.x * k, y + r.y * k, r.w * k, r.h * k};
    };
    for (Place& p : out.places) p = {p.scale * k, x + p.x * k, y + p.z * k};
    for (Sheet& s : out.sheets) {
        fit(s.paper);
        s.dot *= k;
    }
    fit(out.card);
    fit(out.body);
    return out;
}

Page place(const Level& level, float w, float h) {
    constexpr float kFull = .8f, kGap = 16, kCardWorth = .4f;
    Page out;
    float best = 0;
    const auto scale = [](const Rect& r, float w, float h) { return std::min(w / r.w, h / r.h); };
    for (size_t i = 0; i < level.pages.size(); i++) {
        const Page& p = level.pages[i];
        const float k = scale({0, 0, p.w, p.h}, w, h), filled = p.w * p.h * k * k / (w * h);
        if (filled < kFull || filled <= best) continue;
        best = filled;
        out = moved(p, k, (w - p.w * k) / 2, (h - p.h * k) / 2);
        out.which = i;
    }
    if (best > 0) return out;
    for (size_t i = 0; i < level.pages.size(); i++) {
        const Page& p = level.pages[i];
        for (int share = 25; share <= 65; share++)
            for (const bool beside : {true, false}) {
                if (beside && share < 30) continue;
                const float cw = beside ? w * share / 100 : w, ch = beside ? h : h * share / 100, bw = beside ? w - cw - kGap : w, bh = beside ? h : h - ch - kGap;
                const float k = scale(p.body, bw, bh), worth = 1.3f * k * std::sqrt(p.body.w * p.body.h / (w * h)) + kCardWorth * std::min({cw, 1.4f * ch, std::min(w, h)}) / std::min(w, h) + .2f * cw * ch / (w * h);
                if (worth <= best) continue;
                best = worth;
                out = moved(p, k, (bw - p.body.w * k) / 2 - p.body.x * k, (bh - p.body.h * k) / 2 - p.body.y * k);
                out.which = i;
                out.card = {w - cw, h - ch, cw, ch};
            }
    }
    return out;
}

}  // namespace ui::level_layout
