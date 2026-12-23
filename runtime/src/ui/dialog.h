#pragma once
#include <functional>
#include <optional>
#include <string>
#include <vector>

#include "plates.h"

namespace ui {

struct Dialog {
    struct Field {
        std::string before, composing, after;
    };
    struct Toggle {
        std::string label;
        bool on;
        std::function<void(bool)> set;
    };
    std::string title, text;
    std::vector<Button> buttons;
    std::function<void(Canvas&, Rect)> art;
    float art_height = 0;
    std::optional<Field> field;
    std::vector<Toggle> toggles;
    int first = -1, cancel = 0;
    bool top = false, reader = false, small = false, within = false, to_end = false;

    int focus() const;
    bool flip(int target);
};

class DialogView : public Targets {
public:
    void open(const Dialog& dialog);
    void draw(Canvas& c, const Dialog& dialog, const GameArt* art, float d, float seconds, float text_scale = 1, Rect within = {});
    Rect field_at() const { return field_; }
    bool scroll(float lines);
    void glide() { glides_ = true; }

private:
    struct Words {
        std::string text;
        std::vector<std::u32string> lines;
        const Font* font = nullptr;
        float size = 0, room = -1, line = 0, widest = 0;
        float height() const { return line * (float)lines.size(); }
    };
    void measure(const std::string& text, Face face, float size, float spread);
    void wrap_to(float room);
    void toggle(Canvas& c, const Dialog::Toggle& toggle, const GameArt* art, Rect to, bool focused, bool down) const;
    void words(Canvas& c, Rect in, float top, bool centre) const;

    Words words_;
    Parchment paper_;
    Rect field_;
    float wide_ = 0, scroll_ = 0, most_ = 0, d_ = 1, from_ = -1, seconds_ = 0;
    bool glides_ = false;
};

}  // namespace ui
