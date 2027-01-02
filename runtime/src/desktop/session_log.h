#pragma once
#include <filesystem>

// What the game logs, in the state folder: this session, and the one before because many players restart before they report
namespace desktop::session_log {

void open(const std::filesystem::path& folder, bool goes_on);  // only by the program that holds the lock. goes_on: no new session
std::filesystem::path now();  // empty: none is kept
std::filesystem::path before();

}  // namespace desktop::session_log
