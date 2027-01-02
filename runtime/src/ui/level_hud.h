#pragma once
#include <functional>
#include <memory>
#include <set>
#include <string>
#include <vector>

#include "canvas.h"
#include "game_art.h"

namespace ui {

namespace level_plan {
class State;
}

// The rooms of the level Mario has been in. Noted while the level map is on, also while no page is open: then the host calls look() about twice a second.
// One object for all pages, as only the first visit of a level in this game starts a new list.
class LevelRooms {
public:
    using Names = std::set<std::string>;
    LevelRooms(std::function<Names(const std::string& course)> read, std::function<void(const std::string& course, const Names&)> write);
    ~LevelRooms();
    void look();
    void look(const level_plan::State& now);
    bool visited(const std::string& room) const;

private:
    std::function<Names(const std::string&)> read_;
    std::function<void(const std::string&, const Names&)> write_;
    std::unique_ptr<level_plan::State> own_;
    std::string course_, room_;
    Names names_;
};

class LevelHud {
public:
    // in the corner of the page. Drawn: the game's menu and the settings. Host: their places are kept, the host draws them with button(). For one display: Close, or None where a controller closes the page
    enum class Corner { Drawn, Host, Close, None };
    struct Source {
        std::string game, folder, language;
        std::shared_ptr<const GameArt> art;
        bool all = false;
        std::shared_ptr<LevelRooms> rooms;
        Corner corner = Corner::Drawn;
        std::vector<std::string> help;   // the page that explains the signs: its title, then a line for each sign
        std::vector<std::string> names;  // what the other signs are, for a tap on one
        float least = 18;                // the smallest letters of a name, in 1/1080 of the height; larger for a page that is seen from afar
    };
    struct Spots {
        Rect game, settings, free;
        float unit;
    };
    enum class Hit { None, Map, Game, Settings, Close };
    struct Point {
        float x, y;
    };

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

    // Touch and mouse, in shares of the page. fingers(): all that are down, whenever one moves, comes or goes; release(): the last one has left
    Hit press(float x, float y);
    void fingers(const std::vector<Point>& all);
    Hit release(float x, float y);
    void drop();
    bool held() const;

    // What the page can do, for every host and every control; a held stick is the same small call each picture. The page of the level never moves, so zoom and move are for a room
    void zoom(float factor, float x, float y);  // the place of the map at (x, y), in shares of the page, stays there
    void zoom(float factor);                    // about Mario until the player has chosen a place, then about the middle
    void move(float dx, float dy);              // the map goes by so many points of the page
    void turn_over();                           // from the level to the picked room, and back
    void centre();                              // Mario's room, then Mario in its middle; on the level: picks his room
    void next(int step);                        // in a room: to the next (1) or previous (-1) letter; on the level: picks the next room
    void filter(int step);                      // everything, then each filter alone
    void guide();                               // the page that explains the signs
    bool back();                                // leaves the guide; false: there is nothing to leave but the map
    void closed();                              // the buttons have left the map. Where it lies over the game it begins with Mario's room the next time; on a display of its own it stays as it is
    void hide();                                // the host shows the page no more; the view stays as it is until the level is left
    void controlled(bool on);                   // the buttons belong to the map: the page shows it
    void corner(Corner now);                    // between Close and None, when a controller comes or goes

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

}  // namespace ui
