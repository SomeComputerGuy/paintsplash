#include "profiles.h"

#include <algorithm>
#include <fstream>
#include <map>

#include "../ui/texts.h"
#include "options.h"

// The same profiles as in the Android app (Profiles.java)
namespace desktop::profiles {
namespace {

using Values = std::vector<std::pair<const char*, int>>;

enum Profile { kCustom, kThor, kShield, kPixelPro, kPixel, kOrangePi };
constexpr const char *kKey = "profile", *kOwnKept = "profile_own";

const std::vector<std::pair<const char*, Values>> kProfiles = {
    {"preset_custom", {}},
    {"profile_ayn_thor", {{"res_scale", 150}, {"res_scale_drc", 0}, {"dyn_res", 0}, {"edge_smoothing", 0}, {"depth_of_field", 1}, {"shadows", 2}, {"bloom_strength", 100}, {"aniso", 1}, {"fast_shaders", 1},
                          {"frame_rate", 1}, {"fg_flow", 100}, {"cut_top", 1}, {"tv_aspect", 0}, {"level_map", 1}}},
    {"profile_shield_pro", {{"res_scale", 100}, {"res_scale_drc", 0}, {"dyn_res", 0}, {"edge_smoothing", 0}, {"depth_of_field", 1}, {"shadows", 2}, {"bloom_strength", 100}, {"aniso", 1}, {"fast_shaders", 0}, {"frame_rate", 1}}},
    {"profile_pixel_pro", {{"res_scale", 200}, {"res_scale_drc", 0}, {"dyn_res", 0}, {"edge_smoothing", 0}, {"depth_of_field", 1}, {"shadows", 2}, {"bloom_strength", 100}, {"aniso", 1}, {"fast_shaders", 1}, {"frame_rate", 1}}},
    {"profile_pixel", {{"res_scale", 150}, {"res_scale_drc", 0}, {"dyn_res", 0}, {"edge_smoothing", 0}, {"depth_of_field", 1}, {"shadows", 2}, {"bloom_strength", 100}, {"aniso", 1}, {"fast_shaders", 1}, {"frame_rate", 4}}},
    {"profile_orange_pi", {{"res_scale", 100}, {"res_scale_drc", 100}, {"dyn_res", 0}, {"match_display", 1}, {"edge_smoothing", 0}, {"depth_of_field", 0}, {"shadows", 0}, {"bloom_strength", 100}, {"aniso", 0}, {"fast_shaders", 1},
                           {"frame_rate", 0}, {"tv_aspect", 0}}},
};

const Values& own_names() {
    static const Values all = [] {
        Values v = kProfiles[kThor].second;
        v.emplace_back("match_display", 0);
        return v;
    }();
    return all;
}
std::string own(const std::string& name) { return "own_" + name; }

int this_device() {
#ifdef __linux__
    std::ifstream in("/proc/device-tree/compatible");
    std::string board;
    if (std::getline(in, board, '\0') && board.starts_with("xunlong,orangepi-5")) return kOrangePi;
#endif
    return kCustom;
}

void take(std::map<std::string, std::string>& to, int profile) {
    to[kKey] = std::to_string(profile);
    for (const auto& [name, value] : kProfiles[profile].second) to[name] = std::to_string(value);
}

}  // namespace

std::vector<std::string> names() {
    std::vector<std::string> out;
    for (const auto& p : kProfiles) out.push_back(ui::text(p.first));
    return out;
}

int chosen() { return std::clamp(options::number(kKey, kCustom), 0, (int)kProfiles.size() - 1); }

int standard(const std::string& name, int usual) {
    for (const auto& [known, value] : kProfiles[chosen() == kCustom ? this_device() : chosen()].second)
        if (name == known) return value;
    return usual;
}

void choose(int profile) {
    std::map<std::string, std::string> to;
    const bool keep = chosen() == kCustom || !options::number(kOwnKept, 0);
    if (keep) to[kOwnKept] = "1";
    for (const auto& [name, value] : own_names()) {
        if (keep) to[own(name)] = options::word(name);
        else to[name] = options::word(own(name));
    }
    take(to, profile);
    options::change(to);
}

void first_start() {
    const int device = this_device();
    if (device == kCustom || !options::empty()) return;
    std::map<std::string, std::string> to;
    take(to, device);
    options::change(to);
}

void changed(const std::string& name, int value) {
    if (chosen() == kCustom) return;
    for (const auto& [known, wanted] : kProfiles[chosen()].second)
        if (name == known) {
            if (value != wanted) options::change({{kKey, "0"}});
            return;
        }
    if (options::number(kOwnKept, 0) && std::ranges::any_of(own_names(), [&](const auto& v) { return name == v.first; }))
        options::change({{own(name), std::to_string(value)}});
}

void reset_picture() {
    std::map<std::string, std::string> device, to;
    take(device, this_device());
    if (std::to_string(chosen()) != device[kKey]) {
        to[kKey] = "0";
        // the profile of another device goes: the own settings are back
        if (chosen() != kCustom && options::number(kOwnKept, 0))
            for (const auto& [name, value] : own_names()) to[name] = options::word(own(name));
    }
    for (const char* name : {"res_scale", "res_scale_drc", "dyn_res", "match_display", "frame_rate", "fg_quality", "fg_flow"}) to[name] = to[own(name)] = device[name];
    options::change(to);
}

}  // namespace desktop::profiles
