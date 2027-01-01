#pragma once
#include <cstdint>
#include <filesystem>
#include <functional>
#include <string>
#include <utility>
#include <vector>

namespace folders {

enum class Kind { Game, Save, States, Settings };
constexpr int kKinds = 4;

// A drive that does not answer now: what is on it counts as not there, instead of being waited for
extern bool (*g_away)(const std::filesystem::path& path);

const char* name(Kind kind);
bool belongs(Kind kind, const std::filesystem::path& file);
bool holds(Kind kind, const std::filesystem::path& at);

bool same(const std::filesystem::path& a, const std::filesystem::path& b);
bool inside(const std::filesystem::path& path, const std::filesystem::path& folder);
bool writable(const std::filesystem::path& folder);
std::filesystem::path base_of(Kind kind, const std::filesystem::path& chosen);

bool files(Kind kind, const std::filesystem::path& at, std::vector<std::filesystem::path>& out);  // false: not all could be read
uint64_t size_of(Kind kind, const std::filesystem::path& at);

constexpr uint64_t kSpare = 32ull << 20;  // stays free besides a copy
enum class Result { Done, Stopped, NoSpace, NotWritten, Different };
struct Copy {
    Kind kind;
    std::filesystem::path from, to;
    std::function<bool(uint64_t done, uint64_t total)> progress;
    std::string kept;
    uint64_t need = 0, free = 0;
};
Result copy(Copy& job);
bool writable(const std::filesystem::path& folder);
int64_t changed(Kind kind, const std::filesystem::path& at);
constexpr bool newer(int64_t a, int64_t b) { return a > b + 2; }
bool make(Kind kind, const std::filesystem::path& at);
std::filesystem::path unfinished(const std::filesystem::path& to);
void forget_unfinished(const std::filesystem::path& to);
std::filesystem::path free_name(const std::filesystem::path& at);  // at, or with -2, -3 behind it where that is taken
std::filesystem::path aside(Kind kind, const std::filesystem::path& folder);  // the name with the date of now for what is put away there for good

bool remove(Kind kind, const std::filesystem::path& at);
void finish_removing(Kind kind, const std::filesystem::path& at);

bool write_whole(const std::filesystem::path& file, const std::string& text);
void sync(const std::filesystem::path& path);

struct Job {
    Kind kind = Kind::Save;
    bool copy = false;
    std::filesystem::path to;
};

struct Old {
    Kind kind;
    std::filesystem::path at;
    bool newer = false;
};

enum class Fit { Good, Same, Inside, NotWritable };

class Places {
public:
    void load(const std::filesystem::path& file, const std::filesystem::path& standard, std::vector<std::filesystem::path> closed, bool relative = false) {
        read(file, standard, std::move(closed), relative);
        mend();
    }
    void read(const std::filesystem::path& file, const std::filesystem::path& standard, std::vector<std::filesystem::path> closed, bool relative);  // touches none of the folders
    void mend();                                       // ends what was cut off in them
    std::vector<std::filesystem::path> needed() const;  // the player's own folders in use, and those of a job
    std::string written(const std::filesystem::path& path) const;
    std::filesystem::path found(const std::string& written) const;

    std::filesystem::path at(Kind kind) const;
    std::filesystem::path in(Kind kind, const std::filesystem::path& base) const { return base / name(kind); }
    std::filesystem::path standard(Kind kind) const { return standard_ / name(kind); }
    bool custom(Kind kind) const;
    bool missing(Kind kind) const;
    bool lost(Kind kind) const;  // the standard save folder is a link that leads nowhere
    bool ours(const std::filesystem::path& game) const;
    std::vector<Old> old() const;

    Fit fit(Kind kind, const std::filesystem::path& to) const;
    bool set(Kind kind, const std::filesystem::path& at);
    bool drop_old(const Old& old);
    bool empty(Kind kind);
    bool remove_game();

    bool want(const Job& job);
    bool take(Job& job);
    Result run(const Job& job, Copy& copy);

private:
    using Lines = std::vector<std::pair<std::string, std::string>>;
    std::string find(const std::string& key) const;
    bool store(Lines lines);
    void note_copy(Lines& lines, const std::string& kind, const std::string& at, bool newer = false) const;
    void place(Lines& lines, Kind kind, const std::filesystem::path& at) const;

    std::filesystem::path file_, standard_;
    std::vector<std::filesystem::path> closed_;
    Lines lines_;
    bool relative_ = false;
};

}  // namespace folders
