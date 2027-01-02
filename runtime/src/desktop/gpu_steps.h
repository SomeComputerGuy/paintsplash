#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

namespace desktop::gpu_steps {

struct Step {
    std::string name;
    int64_t ticks = 0;
};

// pairs of clock and voltage, 4 bytes each, the first one for the chip switched off. Empty when it is anything else.
inline std::vector<int> table(const uint8_t* data, size_t size) {
    if (!data || size % 8) return {};
    std::vector<uint32_t> all;
    for (size_t i = 0; i < size; i += 8) memcpy(&all.emplace_back(), data + i, 4);
    while (!all.empty() && !all.back()) all.pop_back();
    if (!all.empty() && !all.front()) all.erase(all.begin());
    if (all.empty()) return {};
    const uint32_t unit = *std::ranges::max_element(all) >= 100'000'000 ? 1'000'000 : 1'000;  // Hz until now; Apple went over to kHz for the processor
    std::vector<int> mhz;
    for (const uint32_t v : all) {
        mhz.push_back((int)(v / unit));
        if (mhz.back() < 50 || mhz.back() > 10'000) return {};
    }
    return mhz;
}

// "338 MHz (338 96%, 444 4%), active 89%"; without a fitting table the steps have their names and there is no average. Empty when no time was counted.
inline std::string shares(const std::vector<Step>& steps, const std::vector<int>& mhz) {
    const auto off = [](const Step& s) { return s.name == "OFF" || s.name == "IDLE" || s.name == "DOWN"; };
    const auto time = [](const Step& s) { return (double)std::max<int64_t>(s.ticks, 0); };
    double all = 0, active = 0, sum = 0;
    for (const Step& s : steps) {
        all += time(s);
        if (!off(s)) active += time(s);
    }
    if (all <= 0) return "";
    const auto percent = [](double part, double of) { return std::to_string(std::lround(100 * part / of)) + "%"; };
    const bool known = !mhz.empty() && (size_t)std::ranges::count_if(steps, [&](const Step& s) { return !off(s); }) >= mhz.size() && [&] {
        size_t i = 0;
        for (const Step& s : steps)
            if (!off(s) && i++ >= mhz.size() && time(s) > 0) return false;
        return true;
    }();
    std::string list;
    size_t i = 0;
    for (const Step& s : steps) {
        if (off(s)) continue;
        const size_t at = i++;
        if (time(s) <= 0) continue;
        if (known) sum += time(s) * mhz[at];
        if (time(s) / active >= 0.005) list += (list.empty() ? "" : ", ") + (known ? std::to_string(mhz[at]) : s.name) + " " + percent(time(s), active);
    }
    if (active <= 0) return "off, active 0%";
    return (known ? std::to_string(std::lround(sum / active)) + " MHz (" : "steps (") + list + "), active " + percent(active, all);
}

}  // namespace desktop::gpu_steps
