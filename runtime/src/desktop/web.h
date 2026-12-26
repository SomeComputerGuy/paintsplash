#pragma once
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <string>

namespace desktop::web {

struct Answer {
    int status = 0;
    std::string location;
    int64_t length = -1, retry_after = -1, remaining = -1, reset = 0;
};

bool available();
bool get(const std::string& url, Answer& answer, const std::function<bool(const char*, size_t)>& body, const std::atomic<bool>& stop);

}  // namespace desktop::web
