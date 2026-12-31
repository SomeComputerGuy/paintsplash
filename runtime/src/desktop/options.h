#pragma once
#include <map>
#include <string>
#include <thread>

namespace desktop::options {

void load(const std::string& file);
void clear();
bool empty();
void replace(const std::string& file);
bool exchanged();  // cleared or replaced as a whole since the start
int number(const std::string& name, int otherwise);  // as the running game has it: safe mode's value first
int saved(const std::string& name, int otherwise);   // as the player set it: what the rows show
std::string word(const std::string& name, const std::string& otherwise = "");
std::map<std::string, std::string> all_of(const std::string& start);
void set(const std::string& name, const std::string& value);
void set(const std::string& name, int value);
void change(const std::map<std::string, std::string>& values);
void apply_all();
void plain();
bool is_plain();
inline bool usual_extra_thread() { return std::thread::hardware_concurrency() >= 4; }

}  // namespace desktop::options
