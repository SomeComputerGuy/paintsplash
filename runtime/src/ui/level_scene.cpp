#include "level_scene.h"

#include <algorithm>
#include <cctype>
#include <string_view>

#include "ui_icons.h"

namespace level_scene {
namespace {
constexpr std::string_view kFolder = "UI/WorldTran/", kOrder[] = {"_Bg", "_D_B", "_U_B", "_D_M", "_U_M", "_D_F", "_U_F"};

std::string path(const std::string& gameDir, const std::string& file) { return gameDir + "/content/Graphics/" + std::string(kFolder) + file + ".bfres.lz"; }

size_t depth(const std::string& layer) {
    return std::find_if(std::begin(kOrder), std::end(kOrder), [&](std::string_view s) { return layer.size() > 2 && layer.substr(2) == s; }) - std::begin(kOrder);
}

bool plain(const std::string& s) {
    return !s.empty() && s.size() < 16 && std::all_of(s.begin(), s.end(), [](unsigned char c) { return std::isalnum(c) || c == '_'; });
}
}

std::vector<std::string> layers(const std::string& gameDir, const std::string& level) {
    std::vector<std::string> out;
    std::vector<uint8_t> b;
    if (!plain(level)) return out;
    const std::string shared = level[0] == 'J' ? "JK" : level == "G2" ? "G1" : level;
    if (!ui_icons::read_lz(path(gameDir, shared + "Pos"), b)) return out;
    const std::string_view all((const char*)b.data(), b.size());
    for (size_t at = all.find(kFolder); at != all.npos; at = all.find(kFolder, at + 1)) {
        const size_t from = at + kFolder.size(), to = all.find('\0', from);
        if (to == all.npos) break;
        const std::string name(all.substr(from, std::min<size_t>(to - from, 16)));
        if (plain(name) && depth(name) < std::size(kOrder) && std::find(out.begin(), out.end(), name) == out.end()) out.push_back(name);
    }
    std::stable_sort(out.begin(), out.end(), [](const std::string& a, const std::string& c) { return depth(a) < depth(c); });
    if (out.empty() || depth(out[0])) out.clear();
    return out;
}

bool texture(const std::string& gameDir, const std::string& layer, bool torn, uint32_t& w, uint32_t& h, std::vector<uint8_t>& rgba) {
    std::vector<uint8_t> b;
    if (!plain(layer) || !ui_icons::read_lz(path(gameDir, layer), b) || !ui_icons::texture(b, torn ? layer + "_End" : layer, w, h, rgba)) return false;
    if (!w || !h || w > 4096 || h > 4096 || rgba.size() < (size_t)w * h * 4) return false;
    for (size_t i = 0; i < (size_t)w * h * 4; i += 4)
        for (int k = 0; k < 3; k++) rgba[i + k] = (uint8_t)((rgba[i + k] * rgba[i + 3] + 127) / 255);
    return true;
}
}
