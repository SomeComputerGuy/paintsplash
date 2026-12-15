#pragma once
namespace fixed_seed {
bool enabled();
inline bool enabled_value(const char* v) { return v && *v && !(v[0] == '0' && v[1] == 0); }
}
