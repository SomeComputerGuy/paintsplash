#pragma once
#include <SDL3/SDL_stdinc.h>

#include <chrono>
#include <filesystem>
#include <functional>
#include <string>
#include <utility>
#include <vector>

// The app's own list of folders and files, for where the system has no window to choose in: the Steam Deck's Game Mode has none
namespace desktop::browse {

constexpr Uint64 kNobody = 500, kLate = 1000;  // ms: an empty answer sooner than this is no player's; a window of the system should be there by then
constexpr Uint64 kAgain = 1000;             // ms: a card can come and go while the page with the places is open

constexpr Uint64 kGiveUp = 10000;           // ms: a remembered folder on a drive that has not answered by then counts as not there

#ifdef __linux__
constexpr bool kInstead = true;  // the list is offered beside a window of the system that does not answer
#else
constexpr bool kInstead = false;  // no drives in it
#endif

enum class Want { File, FileOrFolder, Folder, NewPlace, Save };  // the last two: a folder that can be written to
struct Question {
    Want want = Want::File;
    std::vector<std::string> endings;                                       // of the files shown, without the dot
    std::vector<std::pair<std::string, std::filesystem::path>> also = {};  // places to start at that are in hidden folders
};

struct Entry {
    std::filesystem::path path;
    std::string name;
    bool folder = false, here = false;  // here: the folder that is open, chosen as it is
};
struct Page {
    std::string where, note;  // where: empty for the places to start at
    std::vector<Entry> entries;
    bool late = false;  // the folder is still being read
    std::vector<std::filesystem::path> drives = {};  // with the places to start at
    bool same(const Page& other) const;
};

bool only_ours();
std::filesystem::path home();
std::filesystem::path backups();  // where a Flatpak may write: its folder in Documents, or else its own

std::vector<std::filesystem::path> drives();                   // cards too
bool is_remote(const std::filesystem::path& path);             // may hang when touched: its server can be away
bool on_network(const std::filesystem::path& path);            // really on another computer. Asked after the drive has answered: some are only there then
// Whether it does not answer now. The drive is asked on a thread, and asked again only when it has answered: one that is off is waited for once
bool away(const std::filesystem::path& path, std::chrono::milliseconds patience = std::chrono::milliseconds(300));
bool silent(const std::filesystem::path& path);  // the same for a page that is drawn: never waits, true after most of a second without an answer
bool answered(const std::filesystem::path& path);
std::filesystem::path downloads();
std::filesystem::path real(const std::filesystem::path& path);  // without links: those of a card go with its slot
std::filesystem::path chosen(const std::filesystem::path& path);  // the same, but one on a network drive as it is

// Goes through the folders without the hidden ones, all of one depth before the next. Not into a network drive, unless it starts there
enum class Go { On, Past, Stop };  // Past: not into this folder
using Visit = std::function<Go(const std::filesystem::path& path, bool folder)>;
void search(const std::vector<std::pair<std::filesystem::path, int>>& from, const Visit& visit);  // int: how deep

Page places(const Question& question);
Page look(const std::filesystem::path& folder, const Question& question);
bool arrived(const std::filesystem::path& folder);  // a late page can be looked at again

class Walk {
public:
    explicit Walk(Question question);
    Page page() const { return at_.empty() ? places(question_) : look(at_.back().first, question_); }
    const Question& question() const { return question_; }
    bool changed(const Page& shown) const;  // a card came or went
    void stay_at(const Entry& entry);
    int line(const Page& shown) const;
    bool up();  // false: it was the first page
    bool choose(int line, const Entry& entry);  // false: the entry is a folder and is open now

private:
    Question question_;
    std::vector<std::pair<std::filesystem::path, int>> at_;
    std::filesystem::path entry_;
    int line_ = 0;
    bool one_ = false;
};

}  // namespace desktop::browse
