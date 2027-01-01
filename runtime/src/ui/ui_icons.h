#pragma once
#include <cstdint>
#include <cstdio>
#include <string>
#include <utility>
#include <vector>

namespace ui_icons {
bool unpack_lz(const std::vector<uint8_t>& in, std::vector<uint8_t>& out);
bool read_lz(const std::string& path, std::vector<uint8_t>& out);
class Lzarc {
public:
    explicit Lzarc(const std::string& path);
    ~Lzarc();
    Lzarc(const Lzarc&) = delete;
    bool file(const std::string& name, std::vector<uint8_t>& out) const;  // a name after '*': the first that ends so

private:
    FILE* f_;
    uint64_t size_ = 0;
    std::vector<uint8_t> table_;
};
bool lzarc_file(const std::string& path, const std::string& name, std::vector<uint8_t>& out);
bool texture(const std::vector<uint8_t>& bfres, const std::string& name, uint32_t& w, uint32_t& h, std::vector<uint8_t>& rgba);
bool anim_param(const std::vector<uint8_t>& bfres, int group, const std::string& anim, const std::string& param, float frame, float* out, int n,
                uint32_t* frames = nullptr);
struct Pattern {
    uint32_t frames = 0;
    bool loop = false;
    std::vector<std::string> textures;
    std::vector<std::pair<float, uint32_t>> keys;
};
bool tex_pattern(const std::vector<uint8_t>& bfres, const std::string& anim, Pattern& p);
FILE* open_rgba(const std::string& path, uint32_t w, uint32_t h);
bool close_rgba(FILE* o, bool ok);
bool write_rgba(const std::string& path, uint32_t w, uint32_t h, const std::vector<uint8_t>& rgba);
struct Request {
    std::string file;
    std::string texture;
};
int extract(const std::string& gameDir, const std::string& outDir, const std::vector<Request>& requests);
bool extract_font(const std::string& gameDir, const std::string& outDir, const std::string& font);
}
