#pragma once
#include <functional>
#include <map>
#include <string>
#include <vector>

namespace desktop::mods {

struct Pack {
    std::string folder;
    bool on = false;
    std::map<std::string, std::string> chosen;
};

struct Category {
    std::string name, active;
    std::vector<std::string> presets;
};

struct About {
    std::string name, description, versions;
    bool patches = false;
    int groups = 0, other_groups = 0, content = 0, added = 0, shaders = 0, texture_rules = 0;
    std::vector<std::string> added_files, notes, unsupported;
    std::vector<Category> categories;
    std::string summary() const;
};

void use(const std::string& packs, const std::string& game);
std::vector<Pack> all();
About about(const Pack& pack);
void set_on(const std::string& folder, bool on);
void choose(const std::string& folder, const std::string& category, const std::string& preset);
void move(const std::string& folder, int to);
void remove(const std::string& folder);
std::vector<std::string> import(const std::string& archive, std::string& error);
int same_files(const std::string& folder, const std::string& other);

std::string pending();
bool states_lost();

}  // namespace desktop::mods
