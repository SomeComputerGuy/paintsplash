#pragma once
#include <pthread.h>

#include <cstdlib>
#include <functional>
#include <utility>

namespace platform {

inline pthread_t deep_thread(std::function<void()> work) {
    pthread_attr_t attr;
    pthread_attr_init(&attr);
#ifdef __APPLE__
    pthread_attr_setstacksize(&attr, 8 << 20);
#endif
    auto* held = new std::function<void()>(std::move(work));
    pthread_t thread;
    if (pthread_create(&thread, &attr, [](void* p) -> void* {
            auto* work = static_cast<std::function<void()>*>(p);
            (*work)();
            delete work;
            return nullptr;
        }, held) != 0) abort();
    pthread_attr_destroy(&attr);
    return thread;
}

}  // namespace platform
