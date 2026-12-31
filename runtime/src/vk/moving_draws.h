#pragma once
#include <array>
#include <vector>

#include "moving.h"
#include "vk.h"

namespace gfx::moving {
struct Push { float v[8][4]{}; };
struct Passes {
    VkRenderPass ids = VK_NULL_HANDLE, picture = VK_NULL_HANDLE;
    VkDescriptorSetLayout inputs = VK_NULL_HANDLE;
    const char *idShader = nullptr, *pictureShader = nullptr;
    VkRenderPass cast = VK_NULL_HANDLE;
    const char *castShader = nullptr, *castAgainShader = nullptr;
    bool bright = false;
};
enum Way { AHEAD, BACK };
struct Found {
    uint32_t count = 0;
    bool ahead = false, back = false, bounded = true;
    std::vector<Box> boxes;
};
struct Spot {
    float at[3][4], box[3][4], middle[3], deep, open, up;
};
struct Piece {
    Box box;
    float fall;
};
using Cast = std::vector<Piece>;

struct Shades {
    Surface* map[2] = {};
    uint32_t casters[2] = {};
    float clip[2][4][4]{}, sun[3]{}, dark[3]{}, reach[2]{};
    std::vector<Cast> bodies[2];
    std::vector<std::array<Spot, 3>> spots;
    bool any() const { return casters[0] || casters[1] || !spots.empty(); }
};
void use(const Passes& p);
bool lit(Surface* const* colors, Surface* made[3]);
Shades shades(uint64_t frame, const float eye[3], float pixel, int ways);
void draw_casters(VkCommandBuffer cmd, VkDescriptorSet inputs, int map, Way way, float time, const int to[2], const int box[4], const std::vector<uint8_t>& seen);
std::vector<Cast> may_cast(float along[3]);
void scene_done(uint32_t depth, bool uncleared);
Found gather(uint64_t frame, const float eye[3], float pixel, int ways);
void draw_ids(VkCommandBuffer cmd, VkDescriptorSet inputs, const VkRect2D& area);
void draw_picture(VkCommandBuffer cmd, VkDescriptorSet inputs, Push push, Way way, float time, float w, float h, const VkViewport& shown, bool figures);
}
