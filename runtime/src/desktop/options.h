#pragma once
#include <string>

namespace desktop::options {

void load(const std::string& file);
void clear();
void replace(const std::string& file);
int number(const std::string& name, int otherwise);
std::string word(const std::string& name, const std::string& otherwise = "");
void set(const std::string& name, const std::string& value);
void set(const std::string& name, int value);
void forget(const std::string& name);
void apply_all();
void plain();
bool is_plain();

}  // namespace desktop::options
