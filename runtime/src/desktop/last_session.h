#pragma once
#include <string>

namespace desktop::last_session {

void prepare(const std::string& save);
void tick();
void leave();

}  // namespace desktop::last_session
