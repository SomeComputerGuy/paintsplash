#pragma once
#include <unistd.h>

#include <chrono>
#include <exception>
#include <future>
#include <memory>
#include <type_traits>
#include <utility>

#include "deep_thread.h"
#include "runtime.h"

// For all that reads from a drive of the player's: one that is asleep takes its time, and a network drive that is off may never answer.
// The work is done on a thread of its own and owns everything it uses, so whoever asked can go on without the answer
template <class F> auto on_thread(F work) {
    using Answer = std::invoke_result_t<F&>;
    const auto told = std::make_shared<std::promise<Answer>>();
    std::future<Answer> answer = told->get_future();
    pthread_detach(platform::deep_thread([told, work = std::move(work)]() mutable {
        Answer out{};
        try {
            out = work();
        } catch (const std::exception& e) {
            LOG("[thread] %s", e.what());
        }
        told->set_value(std::move(out));
    }));
    return answer;
}

template <class Answer> bool ready(const Answer& answer) { return answer.wait_for(std::chrono::seconds(0)) == std::future_status::ready; }

// closing asks the drive too
inline void close_later(int fd) {
    if (fd >= 0) on_thread([fd] { return ::close(fd) == 0; });
}
