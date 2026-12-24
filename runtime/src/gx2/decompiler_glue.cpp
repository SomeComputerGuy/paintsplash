// Definitions the vendored Cemu decompiler expects from its host.
#include "Cafe/HW/Latte/Renderer/Renderer.h"
std::unique_ptr<Renderer> g_renderer = std::make_unique<Renderer>();
#include "runtime.h"

void cemu_shim_log(const std::string& msg) { LOG("[decompiler] %s", msg.c_str()); }
