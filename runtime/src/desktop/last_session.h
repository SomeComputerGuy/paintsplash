#pragma once
#include <string>

namespace desktop::last_session {

void prepare(const std::string& save);
void tick();
void leave();  // once, however often it is asked
void stay();

}  // namespace desktop::last_session
