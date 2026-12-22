#include "drc_shown.h"

#include <deque>
#include <mutex>
#include <utility>

namespace drc_shown {
namespace {
struct Frame {
    uint64_t number;
    View view;
};
std::mutex g_mutex;
std::deque<Frame> g_frames;
View g_view;
uint32_t g_covered = 0;
}

void drawn(uint64_t frame, View v) {
    std::lock_guard lock(g_mutex);
    g_frames.push_back({frame, v});
    if (g_frames.size() > 16) g_frames.pop_front();
}

View at(uint64_t finished) {
    std::lock_guard lock(g_mutex);
    for (; !g_frames.empty() && g_frames.front().number <= finished; g_frames.pop_front()) {
        g_view = g_frames.front().view;
        if (g_view.veil >> 24 == 255) g_covered = g_view.veil;
    }
    return g_view;
}

uint32_t covered() {
    std::lock_guard lock(g_mutex);
    return std::exchange(g_covered, 0);
}
}
