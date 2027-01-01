#pragma once
#include <functional>
#include <memory>
#include <set>
#include <string>
#include <vector>

#include "canvas.h"
#include "game_art.h"

namespace ui {

class LevelHud {
public:
    struct Source {
        std::string game, folder, language;
        std::shared_ptr<const GameArt> art;
        bool all = false;
        std::function<std::set<std::string>(const std::string&)> seen;
        std::function<void(const std::string&, const std::set<std::string>&)> remember;
        bool buttons = true;
        std::vector<std::string> help;  // the page that explains the signs: its title, then a line for each sign
    };
    struct Spots {
        Rect game, settings, free;
        float unit;
    };
    enum class Hit { None, Map, Game, Settings };

    explicit LevelHud(Source source);
    ~LevelHud();
    bool ready(int w, int h);
    bool loading() const;
    bool working() const;  // results are on their way: ready() takes them
    void spare();          // gives back what is made again when it is needed
    bool away() const;
    bool drawn() const;
    void draw(Canvas& canvas, float seconds);
    Spots spots() const;
    void button(Canvas& canvas, const Rect& to, bool game, bool down) const;
    Hit press(float x, float y);
    Hit release(float x, float y);
    void drop();
    bool held() const;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

}  // namespace ui
