#pragma once
#include <cstdint>

namespace drc_turn {
enum Cover : int { kNone, kFading, kWhole };
constexpr float kHold = -3;

struct View {
    float raw = -1;
    uint32_t menu = 0;
    bool field = false;
};

class Turn {
public:
    float step(const View& v, int cover);
    bool wait_to_close();
    bool at_once() const { return whole_ > 0; }
    bool hides_game() const { return whole_ > 1 && shown_ >= 0 && !held_; }
    float spread(float opened, bool wanted, float by);

private:
    float shown_ = -1;
    int cover_ = kNone, whole_ = 0, covered_ = 0, late_ = 0, settle_ = 0, closing_ = 0, shrinking_ = 0;
    bool held_ = false;
};

Turn& turn();
void cover(int state);
int cover();
extern const char* const kPatch;
}
