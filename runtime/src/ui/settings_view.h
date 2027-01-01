#pragma once
#include <functional>
#include <memory>
#include <string>
#include <vector>

#include "dialog.h"

namespace ui {

struct Row {
    enum Kind { Heading, Title, Note, Toggle, Choice, Slider, Open, Delete, Slot };
    Kind kind = Note;
    std::string label, hint;
    std::vector<std::string> values;
    int at = 0;
    std::function<void(int)> act;
    bool wrap = true, enabled = true, indent = false;
    ImagePtr picture;
    bool first = true, second = true;
    std::function<void(Canvas&, Rect)> art;  // a note may have a picture above its words, drawn anew each time
    float art_height = 0;
    int usual = -1;  // the place in values it has when nobody changed it
    bool changed() const { return usual >= 0 && enabled && at != usual; }
};

using Rows = std::function<std::vector<Row>()>;

struct Tab {
    std::string name;
    Rows rows;
};

enum class Sound { Cursor, Decide, Cancel, Tab, Open, Close, Touch, Release };
enum class Input { Left, Right, Up, Down, Ok, Back, PreviousTab, NextTab };

class SettingsView {
public:
    std::vector<Tab> tabs;
    std::string quit, back;
    std::function<void()> on_quit, on_close, on_info, on_music;
    std::function<void(Sound)> on_sound;
    std::vector<Peeker> peekers;
    float text_scale = 1;
    bool bare = false, music_on = true;

    void start(int tab);
    int tab() const { return tab_; }
    void refill();
    void peek();
    void shift(int rows) {
        std::swap(rows_[row_], rows_[row_ + rows]);
        row_ += rows;
        reveal_ = true;
    }
    void open(Rows page);
    void back_to(size_t depth);
    size_t depth() const { return pages_.size(); }
    void ask(Dialog question, std::function<void(int)> answer);
    void say(Dialog message);
    bool asking() const { return asking_; }
    bool unseen() const { return asking_ && !dialog_.drawn(); }
    void dismiss() { asking_ = false; }

    void input(Input key);
    void pointer(float x, float y, bool down, bool was_down);
    void wheel(float lines);
    void draw(Canvas& canvas, const GameArt& art, float seconds);

private:
    enum Zone { kTabs, kRows, kFoot };
    enum Top { kTab, kMusic, kInfo };
    struct Place {
        Rect all, button, second;
    };
    void play(Sound sound);
    void answer(int button);
    void quit_asked();
    void info_asked();
    void music_asked();
    void handle(Input key);
    void choose_tab(int tab);
    void go_back();
    void leave_page();
    bool can(int row) const;
    void move(int way);
    void press(const Row& row, int sub, int way);
    void slide(int to);
    void slide_to(float x);
    float row_height(const Row& row, float width) const;
    void draw_row(Canvas& c, const GameArt& art, const Row& row, const Place& at, bool focused, float seconds) const;
    void draw_value(Canvas& c, const GameArt& art, Rect at, const std::string& text, bool left, bool right, bool focused, bool down, float dim = 1) const;
    void draw_slider(Canvas& c, const GameArt& art, Rect at, const std::string& text, int level, bool focused, bool down, float dim) const;
    float top_of(int row) const;
    void draw_peekers(Canvas& c, Rect page, float unit) const;
    void draw_tabs(Canvas& c, const GameArt& art, Rect page, float height);
    void draw_foot(Canvas& c, const GameArt& art, Rect page, float height, float cell);
    float px(float v) const { return v * px_; }
    float sp(float v) const { return v * px_ * 0.909f * text_scale; }

    struct Page {
        Rows rows;
        int focus;
        float scroll;
    };
    int tab_ = 0, row_ = -1, sub_ = 0, foot_ = 1, anchor_ = -1;
    Zone zone_ = kRows;
    std::vector<Page> pages_;
    std::vector<Row> rows_;
    std::vector<Place> places_;
    std::vector<Rect> tab_at_;
    std::vector<float> heights_;
    Rect foot_at_[2], view_, music_at_{}, info_at_{};
    struct Peek {
        size_t who = 0;
        float at = 0;
    } peek_[2];
    float peek_from_ = 0, heights_for_ = 0;
    float px_ = 1, anchor_top_ = 0, value_width_ = 0, slot_width_ = 0, scroll_ = 0, content_ = 0, cell_ = 0;
    float press_x_ = 0, press_y_ = 0, press_scroll_ = 0, seconds_ = 0, slide_from_ = -10;
    int slide_way_ = 0;
    Top top_ = kTab;
    bool held_ = false, dragged_ = false, sliding_ = false, asking_ = false, reveal_ = false, played_ = false;
    Dialog question_;
    DialogView dialog_;
    std::function<void(int)> answer_;
    std::vector<int> poses_;
};

}  // namespace ui
