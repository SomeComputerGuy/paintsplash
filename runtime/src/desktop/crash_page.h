#pragma once
#include <string>

#include "stage.h"

namespace desktop {

enum class AfterCrash { Start, Safe, Leave };
AfterCrash ask_after_crash(Stage& stage, const windows::Options& options, const std::string& game, const std::string& logs);

}  // namespace desktop
