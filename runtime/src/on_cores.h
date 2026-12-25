// SPDX-License-Identifier: MPL-2.0
#pragma once
#include <algorithm>
#include <functional>
#include <thread>
#include <vector>

template <class F> void on_cores(F&& work) {
    std::vector<std::thread> pool;
    for (unsigned t = std::clamp(std::thread::hardware_concurrency(), 1u, 8u); t > 1; t--) pool.emplace_back(std::ref(work));
    work();
    for (std::thread& t : pool) t.join();
}
