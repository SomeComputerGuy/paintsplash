#pragma once
#include <string>
#include <utility>
#include <vector>

// Takes out what says who the player is, before a log leaves the computer
namespace desktop::clean_log {

struct Personal {
    std::vector<std::pair<std::string, std::string>> folders;  // and what stands for them. They can have any name, with spaces and commas too
    std::vector<std::string> names;
};

std::string clean(const std::string& log, const Personal& personal);

}  // namespace desktop::clean_log
