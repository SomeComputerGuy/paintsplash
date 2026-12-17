// Loading the game code recompiled on the device (compile.h) from the code cache: ORC/JITLink
// links the object files into executable memory (Android doesn't let an app dlopen files it
// wrote), then the function and import tables of recomp_table.h are filled.
#pragma once
#include <cstdint>
#include <string>
#include <vector>

namespace recomp {

std::string code_base_key(const std::string& rpxPath, const std::string& features = "");
std::string code_cache_key(const std::string& rpxPath, const std::string& features = "");
// The cache holds object files named by a hash of their content (compile.h) and one manifest per
// code_cache_key (set_<sha1 of the key>: the key and its object files), so switching mod packs back
// and forth needs no compile, and a pack change compiles only the modules it touches.
// true if `dir` holds all code for `key`
bool code_cache_ready(const std::string& dir, const std::string& key);
// before compiling into `dir`: removes the files of the old cache layout (code_NNN.o)
void begin_code_cache(const std::string& dir);
bool finish_code_cache(const std::string& dir, const std::string& key, const std::vector<std::string>& objects, std::string& err);

// links the objects of the current code_cache_key in `dir` and fills g_recomp_funcs / g_recomp_imports;
// false and `err` on failure
bool load_game_code(const std::string& rpxPath, const std::string& dir, std::string& err);

}  // namespace recomp
