#pragma once
#include <string>

#include "stage.h"

namespace desktop {

enum class AfterCrash { Start, Safe, Reset, Import, Leave };
AfterCrash ask_after_crash(Stage& stage, const windows::Options& options, const std::string& game, const std::string& logs);
void start_begins();
void start_goes_on(bool shown);
void start_over();

}  // namespace desktop
