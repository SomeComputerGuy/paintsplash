#pragma once
#include <filesystem>
#include <functional>
#include <string>

namespace desktop::update_install {

enum class Kind { Folder, Image, Bundle };
struct Program {
    Kind kind = Kind::Folder;
    std::filesystem::path file;
};
struct Update {
    std::string package, from, to;
};

using Move = std::function<bool(const std::filesystem::path& from, const std::filesystem::path& to)>;
bool move_file(const std::filesystem::path& from, const std::filesystem::path& to);
bool move_when_free(const std::filesystem::path& from, const std::filesystem::path& to);

std::filesystem::path place(const Program& program);
std::filesystem::path download(const Program& program);
bool can_replace(const Program& program);
bool take(const Program& program);
void leave(const Program& program);

enum class Unpacked { Done, Damaged, NotWritten };
Unpacked unpack(const Program& program, const Update& update);
bool swap(const Program& program, const Update& update, const Move& move = move_when_free);

void repair(Program& program, const std::string& package, const std::string& own, const Move& move = move_file);
bool left_over(const Program& program, const std::string& own);
void forget(const Program& program);

}  // namespace desktop::update_install
