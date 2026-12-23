#pragma once
#include <functional>
#include <memory>
#include <set>
#include <string>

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
    };
    enum class Hit { None, Map, Game, Settings };

    explicit LevelHud(Source source);
    ~LevelHud();
    bool ready(int w, int h);
    bool loading() const;
    void draw(Canvas& canvas, float seconds);
    Hit press(float x, float y);
    Hit release(float x, float y);
    void drop();

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

}  // namespace ui
