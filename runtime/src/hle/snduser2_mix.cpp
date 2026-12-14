/* This Source Code Form is subject to the terms of the Mozilla Public License, v. 2.0. If a copy of the MPL was not distributed with this file, You can obtain one at https://mozilla.org/MPL-2.0/. */
#include "../runtime.h"

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <mutex>

extern "C" void imp_snd_core_AXSetVoiceDeviceMix(Cpu* c);
extern "C" void imp_snd_core_AXSetVoiceVe(Cpu* c);

namespace {

constexpr int kMaxVoices = 96;
constexpr int kTvChannels = 6;
constexpr int kDrcChannels = 4;
constexpr int kRmtChannels = 1;
constexpr int kBuses = 4;
constexpr int kAuxBuses = 3;
constexpr int kMaxDrc = 2;
constexpr int kMaxRmt = 4;
constexpr int kSamplesPerFrame = 96;
constexpr uint32_t kVpbIndex = 0x00;

constexpr uint32_t kModeAuxFlags = 0x00000007;
constexpr uint32_t kModeInputMute = 0x00000008;
constexpr uint32_t kModeInputLevel = 0x10000000;
constexpr uint32_t kModeVolumeCommit = 0x20000000;
constexpr uint32_t kModeVolume = 0x40000000;
constexpr uint32_t kModeApply = 0x80000000;
constexpr uint32_t kModeResetValue = 0x50000000;

enum Device : int { kDevTv = 0, kDevDrc = 1, kDevRmt = 2 };
enum SoundMode : int { kMono = 0, kStereo = 1, kSurround = 2, kSurroundDpl2 = 3, kSurround6Ch = 4 };

const uint16_t kVolumeTable[965] = {
    0, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1,
    1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1,
    1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1,
    1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1,
    1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1,
    1, 1, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2,
    2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2,
    2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2,
    2, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3,
    3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3,
    3, 3, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4,
    4, 4, 4, 4, 4, 4, 4, 4, 4, 5, 5, 5,
    5, 5, 5, 5, 5, 5, 5, 5, 5, 5, 5, 5,
    5, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6,
    6, 6, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7,
    7, 7, 8, 8, 8, 8, 8, 8, 8, 8, 8, 8,
    9, 9, 9, 9, 9, 9, 9, 9, 9, 0xA, 0xA, 0xA,
    0xA, 0xA, 0xA, 0xA, 0xA, 0xA, 0xB, 0xB, 0xB, 0xB, 0xB, 0xB,
    0xB, 0xC, 0xC, 0xC, 0xC, 0xC, 0xC, 0xC, 0xD, 0xD, 0xD, 0xD,
    0xD, 0xD, 0xD, 0xE, 0xE, 0xE, 0xE, 0xE, 0xE, 0xF, 0xF, 0xF,
    0xF, 0xF, 0x10, 0x10, 0x10, 0x10, 0x10, 0x11, 0x11, 0x11, 0x11, 0x11,
    0x12, 0x12, 0x12, 0x12, 0x12, 0x13, 0x13, 0x13, 0x13, 0x13, 0x14, 0x14,
    0x14, 0x14, 0x15, 0x15, 0x15, 0x15, 0x16, 0x16, 0x16, 0x16, 0x17, 0x17,
    0x17, 0x18, 0x18, 0x18, 0x18, 0x19, 0x19, 0x19, 0x1A, 0x1A, 0x1A, 0x1A,
    0x1B, 0x1B, 0x1B, 0x1C, 0x1C, 0x1C, 0x1D, 0x1D, 0x1D, 0x1E, 0x1E, 0x1E,
    0x1F, 0x1F, 0x20, 0x20, 0x20, 0x21, 0x21, 0x21, 0x22, 0x22, 0x23, 0x23,
    0x23, 0x24, 0x24, 0x25, 0x25, 0x26, 0x26, 0x26, 0x27, 0x27, 0x28, 0x28,
    0x29, 0x29, 0x2A, 0x2A, 0x2B, 0x2B, 0x2C, 0x2C, 0x2D, 0x2D, 0x2E, 0x2E,
    0x2F, 0x2F, 0x30, 0x31, 0x31, 0x32, 0x32, 0x33, 0x33, 0x34, 0x35, 0x35,
    0x36, 0x37, 0x37, 0x38, 0x38, 0x39, 0x3A, 0x3A, 0x3B, 0x3C, 0x3D, 0x3D,
    0x3E, 0x3F, 0x3F, 0x40, 0x41, 0x42, 0x42, 0x43, 0x44, 0x45, 0x46, 0x46,
    0x47, 0x48, 0x49, 0x4A, 0x4B, 0x4B, 0x4C, 0x4D, 0x4E, 0x4F, 0x50, 0x51,
    0x52, 0x53, 0x54, 0x55, 0x56, 0x57, 0x58, 0x59, 0x5A, 0x5B, 0x5C, 0x5D,
    0x5E, 0x5F, 0x60, 0x61, 0x62, 0x64, 0x65, 0x66, 0x67, 0x68, 0x6A, 0x6B,
    0x6C, 0x6D, 0x6F, 0x70, 0x71, 0x72, 0x74, 0x75, 0x76, 0x78, 0x79, 0x7B,
    0x7C, 0x7E, 0x7F, 0x80, 0x82, 0x83, 0x85, 0x87, 0x88, 0x8A, 0x8B, 0x8D,
    0x8F, 0x90, 0x92, 0x94, 0x95, 0x97, 0x99, 0x9B, 0x9C, 0x9E, 0xA0, 0xA2,
    0xA4, 0xA6, 0xA8, 0xAA, 0xAB, 0xAD, 0xAF, 0xB2, 0xB4, 0xB6, 0xB8, 0xBA,
    0xBC, 0xBE, 0xC0, 0xC3, 0xC5, 0xC7, 0xCA, 0xCC, 0xCE, 0xD1, 0xD3, 0xD6,
    0xD8, 0xDB, 0xDD, 0xE0, 0xE2, 0xE5, 0xE7, 0xEA, 0xED, 0xF0, 0xF2, 0xF5,
    0xF8, 0xFB, 0xFE, 0x101, 0x104, 0x107, 0x10A, 0x10D, 0x110, 0x113, 0x116, 0x11A,
    0x11D, 0x120, 0x124, 0x127, 0x12A, 0x12E, 0x131, 0x135, 0x138, 0x13C, 0x140, 0x143,
    0x147, 0x14B, 0x14F, 0x153, 0x157, 0x15B, 0x15F, 0x163, 0x167, 0x16B, 0x16F, 0x173,
    0x178, 0x17C, 0x180, 0x185, 0x189, 0x18E, 0x193, 0x197, 0x19C, 0x1A1, 0x1A6, 0x1AB,
    0x1AF, 0x1B4, 0x1BA, 0x1BF, 0x1C4, 0x1C9, 0x1CE, 0x1D4, 0x1D9, 0x1DF, 0x1E4, 0x1EA,
    0x1EF, 0x1F5, 0x1FB, 0x201, 0x207, 0x20D, 0x213, 0x219, 0x21F, 0x226, 0x22C, 0x232,
    0x239, 0x240, 0x246, 0x24D, 0x254, 0x25B, 0x262, 0x269, 0x270, 0x277, 0x27E, 0x286,
    0x28D, 0x295, 0x29D, 0x2A4, 0x2AC, 0x2B4, 0x2BC, 0x2C4, 0x2CC, 0x2D5, 0x2DD, 0x2E6,
    0x2EE, 0x2F7, 0x300, 0x309, 0x312, 0x31B, 0x324, 0x32D, 0x337, 0x340, 0x34A, 0x354,
    0x35D, 0x367, 0x371, 0x37C, 0x386, 0x390, 0x39B, 0x3A6, 0x3B1, 0x3BB, 0x3C7, 0x3D2,
    0x3DD, 0x3E9, 0x3F4, 0x400, 0x40C, 0x418, 0x424, 0x430, 0x43D, 0x449, 0x456, 0x463,
    0x470, 0x47D, 0x48A, 0x498, 0x4A5, 0x4B3, 0x4C1, 0x4CF, 0x4DD, 0x4EC, 0x4FA, 0x509,
    0x518, 0x527, 0x536, 0x546, 0x555, 0x565, 0x575, 0x586, 0x596, 0x5A6, 0x5B7, 0x5C8,
    0x5D9, 0x5EB, 0x5FC, 0x60E, 0x620, 0x632, 0x644, 0x657, 0x66A, 0x67D, 0x690, 0x6A4,
    0x6B7, 0x6CB, 0x6DF, 0x6F4, 0x708, 0x71D, 0x732, 0x748, 0x75D, 0x773, 0x789, 0x79F,
    0x7B6, 0x7CD, 0x7E4, 0x7FB, 0x813, 0x82B, 0x843, 0x85C, 0x874, 0x88E, 0x8A7, 0x8C1,
    0x8DA, 0x8F5, 0x90F, 0x92A, 0x945, 0x961, 0x97D, 0x999, 0x9B5, 0x9D2, 0x9EF, 0xA0D,
    0xA2A, 0xA48, 0xA67, 0xA86, 0xAA5, 0xAC5, 0xAE5, 0xB05, 0xB25, 0xB47, 0xB68, 0xB8A,
    0xBAC, 0xBCF, 0xBF2, 0xC15, 0xC39, 0xC5D, 0xC82, 0xCA7, 0xCCC, 0xCF2, 0xD19, 0xD3F,
    0xD67, 0xD8E, 0xDB7, 0xDDF, 0xE08, 0xE32, 0xE5C, 0xE87, 0xEB2, 0xEDD, 0xF09, 0xF36,
    0xF63, 0xF91, 0xFBF, 0xFEE, 0x101D, 0x104D, 0x107D, 0x10AE, 0x10DF, 0x1111, 0x1144, 0x1177,
    0x11AB, 0x11DF, 0x1214, 0x124A, 0x1280, 0x12B7, 0x12EE, 0x1326, 0x135F, 0x1399, 0x13D3, 0x140D,
    0x1449, 0x1485, 0x14C2, 0x14FF, 0x153E, 0x157D, 0x15BC, 0x15FD, 0x163E, 0x1680, 0x16C3, 0x1706,
    0x174A, 0x178F, 0x17D5, 0x181C, 0x1863, 0x18AC, 0x18F5, 0x193F, 0x198A, 0x19D5, 0x1A22, 0x1A6F,
    0x1ABE, 0x1B0D, 0x1B5D, 0x1BAE, 0x1C00, 0x1C53, 0x1CA7, 0x1CFC, 0x1D52, 0x1DA9, 0x1E01, 0x1E5A,
    0x1EB4, 0x1F0F, 0x1F6B, 0x1FC8, 0x2026, 0x2086, 0x20E6, 0x2148, 0x21AA, 0x220E, 0x2273, 0x22D9,
    0x2341, 0x23A9, 0x2413, 0x247E, 0x24EA, 0x2557, 0x25C6, 0x2636, 0x26A7, 0x271A, 0x278E, 0x2803,
    0x287A, 0x28F2, 0x296B, 0x29E6, 0x2A62, 0x2AE0, 0x2B5F, 0x2BDF, 0x2C61, 0x2CE5, 0x2D6A, 0x2DF1,
    0x2E79, 0x2F03, 0x2F8E, 0x301B, 0x30AA, 0x313A, 0x31CC, 0x325F, 0x32F5, 0x338C, 0x3425, 0x34BF,
    0x355B, 0x35FA, 0x369A, 0x373C, 0x37DF, 0x3885, 0x392C, 0x39D6, 0x3A81, 0x3B2F, 0x3BDE, 0x3C90,
    0x3D43, 0x3DF9, 0x3EB1, 0x3F6A, 0x4026, 0x40E5, 0x41A5, 0x4268, 0x432C, 0x43F4, 0x44BD, 0x4589,
    0x4657, 0x4727, 0x47FA, 0x48D0, 0x49A8, 0x4A82, 0x4B5F, 0x4C3E, 0x4D20, 0x4E05, 0x4EEC, 0x4FD6,
    0x50C3, 0x51B2, 0x52A4, 0x5399, 0x5491, 0x558C, 0x5689, 0x578A, 0x588D, 0x5994, 0x5A9D, 0x5BAA,
    0x5CBA, 0x5DCD, 0x5EE3, 0x5FFC, 0x6119, 0x6238, 0x635C, 0x6482, 0x65AC, 0x66D9, 0x680A, 0x693F,
    0x6A77, 0x6BB2, 0x6CF2, 0x6E35, 0x6F7B, 0x70C6, 0x7214, 0x7366, 0x74BC, 0x7616, 0x7774, 0x78D6,
    0x7A3D, 0x7BA7, 0x7D16, 0x7E88, 0x7FFF, 0x817B, 0x82FB, 0x847F, 0x8608, 0x8795, 0x8927, 0x8ABE,
    0x8C59, 0x8DF9, 0x8F9E, 0x9148, 0x92F6, 0x94AA, 0x9663, 0x9820, 0x99E3, 0x9BAB, 0x9D79, 0x9F4C,
    0xA124, 0xA302, 0xA4E5, 0xA6CE, 0xA8BC, 0xAAB0, 0xACAA, 0xAEAA, 0xB0B0, 0xB2BC, 0xB4CE, 0xB6E5,
    0xB904, 0xBB28, 0xBD53, 0xBF84, 0xC1BC, 0xC3FA, 0xC63F, 0xC88B, 0xCADD, 0xCD37, 0xCF97, 0xD1FE,
    0xD46D, 0xD6E3, 0xD960, 0xDBE4, 0xDE70, 0xE103, 0xE39E, 0xE641, 0xE8EB, 0xEB9E, 0xEE58, 0xF11B,
    0xF3E6, 0xF6B9, 0xF994, 0xFC78, 0xFF64,
};
const int16_t kPanValues[128] = {
    0, 0, -1, -1, -1, -2, -2, -2, -3, -3, -4, -4, -4, -5,
    -5, -5, -6, -6, -7, -7, -7, -8, -8, -9, -9, -10, -10, -10,
    -11, -11, -12, -12, -13, -13, -14, -14, -14, -15, -15, -16, -16, -17,
    -17, -18, -18, -19, -20, -20, -21, -21, -22, -22, -23, -23, -24, -25,
    -25, -26, -26, -27, -28, -28, -29, -30, -30, -31, -32, -33, -33, -34,
    -35, -36, -36, -37, -38, -39, -40, -40, -41, -42, -43, -44, -45, -46,
    -47, -48, -49, -50, -51, -52, -54, -55, -56, -57, -59, -60, -61, -63,
    -64, -66, -67, -69, -71, -72, -74, -76, -78, -80, -83, -85, -87, -90,
    -93, -96, -99, -102, -106, -110, -115, -120, -126, -133, -140, -150, -163, -180,
    -210, -904,
};
const int16_t kPanValuesLow[128] = {
    0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, -1,
    -1, -1, -1, -1, -2, -2, -2, -2, -3, -3, -3, -4, -4, -4,
    -5, -5, -6, -6, -6, -7, -7, -8, -8, -9, -9, -10, -11, -11,
    -12, -12, -13, -14, -14, -15, -16, -17, -17, -18, -19, -20, -21, -21,
    -22, -23, -24, -25, -26, -27, -28, -29, -30, -31, -32, -34, -35, -36,
    -37, -38, -40, -41, -42, -44, -45, -47, -48, -50, -52, -53, -55, -57,
    -58, -60, -62, -64, -66, -68, -70, -73, -75, -77, -80, -82, -85, -88,
    -90, -93, -96, -100, -103, -106, -110, -114, -118, -122, -126, -131, -136, -141,
    -146, -152, -159, -166, -173, -181, -190, -201, -212, -225, -241, -261, -286, -321,
    -381, -960,
};
const int16_t kPanValuesHigh[128] = {
    -61, -61, -60, -59, -59, -58, -58, -57, -56, -56, -55, -55, -54, -53,
    -53, -52, -52, -51, -50, -50, -49, -49, -48, -48, -47, -47, -46, -46,
    -45, -45, -44, -44, -43, -43, -42, -42, -41, -41, -40, -40, -39, -39,
    -38, -38, -38, -37, -37, -36, -36, -35, -35, -35, -34, -34, -33, -33,
    -32, -32, -32, -31, -31, -31, -30, -30, -29, -29, -29, -28, -28, -28,
    -27, -27, -27, -26, -26, -26, -25, -25, -25, -24, -24, -24, -23, -23,
    -23, -22, -22, -22, -21, -21, -21, -20, -20, -20, -20, -19, -19, -19,
    -18, -18, -18, -18, -17, -17, -17, -17, -16, -16, -16, -16, -15, -15,
    -15, -15, -14, -14, -14, -14, -13, -13, -13, -13, -13, -12, -12, -12,
    -12, -11,
};

struct VolumeData {
    uint16_t volume = 0;
    uint16_t target = 0;
};

struct MixControl {
    int16_t aux[kAuxBuses] = {};
    int16_t pan = 0;
    int16_t span = 0;
    int16_t fader = 0;
    int16_t lfe = 0;
};

struct MixChannel {
    uint32_t voice = 0;
    uint32_t update_mode = 0;
    int16_t input_level = 0;
    VolumeData volume;
    MixControl tv_control;
    int16_t tv_channels[kTvChannels] = {};
    VolumeData tv_volume[kBuses][kTvChannels];
    uint32_t tv_mode = 0;
    MixControl drc_control[kMaxDrc];
    int16_t drc_channels[kMaxDrc][kDrcChannels] = {};
    VolumeData drc_volume[kMaxDrc][kBuses][kDrcChannels];
    uint32_t drc_mode[kMaxDrc] = {};
    MixControl rmt_control[kMaxRmt];
    int16_t rmt_channels[kMaxRmt][kRmtChannels] = {};
    VolumeData rmt_volume[kMaxRmt][kBuses][kRmtChannels];
    uint32_t rmt_mode[kMaxRmt] = {};
};

std::mutex g_mix_mutex;
MixChannel g_channels[kMaxVoices];
bool g_initialized = false;
int g_max_voices = 0;
int g_tv_sound_mode = kMono;
int g_drc_sound_mode = kMono;
int g_rmt_sound_mode = kMono;
uint32_t g_mix_buf = 0;
uint32_t g_ve_buf = 0;

uint16_t translate_volume(int32_t input) {
    if (input <= -904) return 0;
    if (input >= 0x3C) return 0xFF64;
    return kVolumeTable[input + 904];
}

int clamp_pan(int v) { return std::clamp(v, 0, 127); }

void set_device_pan(const MixControl& control, int device, int16_t* channels) {
    if (device != kDevTv) return;
    const int pan = clamp_pan(control.pan);
    const int span = clamp_pan(control.span);
    const int pandiff = 127 - pan;
    const int spandiff = 127 - span;
    if (g_tv_sound_mode == kSurroundDpl2) {
        channels[0] = kPanValuesLow[pan];
        channels[1] = kPanValuesLow[pandiff];
        channels[2] = kPanValuesHigh[pandiff];
        channels[3] = kPanValuesHigh[pan];
        channels[4] = kPanValuesLow[spandiff];
        channels[5] = kPanValuesLow[span];
    } else if (g_tv_sound_mode == kSurround6Ch) {
        const int pan2 = std::min(pan * 2, 127);
        channels[0] = (int16_t)(kPanValues[pan2] + kPanValues[spandiff]);
        int span2 = pandiff * 2;
        if (span2 >= 0x7E) span2 = 0x7F;
        channels[1] = (int16_t)(kPanValues[span2] + kPanValues[spandiff]);
        int surround_pan = std::min(std::abs(pan - 64) * 2, 127);
        channels[2] = (int16_t)(kPanValues[span] + kPanValues[pan]);
        channels[3] = (int16_t)(kPanValues[span] + kPanValues[pandiff]);
        channels[4] = (int16_t)(kPanValues[surround_pan] + kPanValues[spandiff]);
        channels[5] = 0;
    } else {
        channels[0] = kPanValues[pan];
        channels[1] = kPanValues[pandiff];
        channels[2] = 0;
        channels[3] = 0;
        channels[4] = kPanValues[spandiff];
        channels[5] = kPanValues[span];
    }
}

void reset_tv(MixChannel& ch) {
    ch.tv_mode = 0;
    ch.tv_control.pan = 64;
    ch.tv_control.span = 127;
    ch.tv_control.fader = 0;
    for (int i = 0; i < kAuxBuses; i++) ch.tv_control.aux[i] = -960;
    for (auto& bus : ch.tv_volume)
        for (auto& v : bus) v = VolumeData{};
}

void reset_drc(MixChannel& ch, int index) {
    ch.drc_mode[index] = 0;
    ch.drc_control[index].pan = 0x40;
    ch.drc_control[index].span = 0x7F;
    ch.drc_control[index].fader = 0;
    ch.drc_control[index].lfe = -960;
    for (int i = 0; i < kAuxBuses; i++) ch.drc_control[index].aux[i] = -960;
    for (auto& bus : ch.drc_volume[index])
        for (auto& v : bus) v = VolumeData{};
}

void reset_rmt(MixChannel& ch, int index) {
    ch.rmt_mode[index] = 0;
    ch.rmt_control[index].pan = 0x40;
    ch.rmt_control[index].span = 0x7F;
    ch.rmt_control[index].fader = 0;
    ch.rmt_control[index].lfe = -960;
    for (int i = 0; i < kAuxBuses; i++) ch.rmt_control[index].aux[i] = -960;
    for (auto& bus : ch.rmt_volume[index])
        for (auto& v : bus) v = VolumeData{};
}

void reset_channel(MixChannel& ch) {
    ch.update_mode = kModeResetValue;
    ch.input_level = 0;
    ch.volume = VolumeData{};
    reset_tv(ch);
    for (int i = 0; i < kMaxDrc; i++) reset_drc(ch, i);
    for (int i = 0; i < kMaxRmt; i++) reset_rmt(ch, i);
}

void ensure_scratch() {
    if (g_mix_buf) return;
    g_mix_buf = mem::host_alloc(4 * kTvChannels * kBuses + 16, 16);
    g_ve_buf = g_mix_buf + 4 * kTvChannels * kBuses;
}

void apply_ve(uint32_t vpb, uint16_t vol, int16_t delta) {
    ensure_scratch();
    st16(g_ve_buf, vol);
    st16(g_ve_buf + 2, (uint16_t)delta);
    Cpu fc{};
    fc.r[3] = vpb;
    fc.r[4] = g_ve_buf;
    imp_snd_core_AXSetVoiceVe(&fc);
}

void apply_tv_mix(uint32_t vpb, MixChannel& ch) {
    ensure_scratch();
    for (int bus = 0; bus < kBuses; bus++)
        for (int c = 0; c < kTvChannels; c++) {
            uint32_t e = g_mix_buf + 4 * (c * kBuses + bus);
            const VolumeData& v = ch.tv_volume[bus][c];
            st16(e, v.volume);
            st16(e + 2, (uint16_t)(int16_t)(((int32_t)v.target - (int32_t)v.volume) / kSamplesPerFrame));
        }
    Cpu fc{};
    fc.r[3] = vpb;
    fc.r[4] = kDevTv;
    fc.r[5] = 0;
    fc.r[6] = g_mix_buf;
    imp_snd_core_AXSetVoiceDeviceMix(&fc);
}

void update_tv(MixChannel& ch) {
    bool updated_volume = false;
    if (ch.tv_mode & kModeApply) {
        for (auto& bus : ch.tv_volume)
            for (auto& v : bus) v.volume = v.target;
        ch.tv_mode &= ~kModeApply;
        updated_volume = true;
    }
    if (!(ch.tv_mode & kModeVolume) && !updated_volume) return;
    if (ch.tv_mode & kModeVolume) {
        const int32_t fader = ch.tv_control.fader;
        if (g_tv_sound_mode == kMono) {
            int32_t chan4 = std::max<int32_t>(ch.tv_channels[4], -0x78);
            ch.tv_volume[0][0].target = translate_volume(chan4 + fader);
            ch.tv_volume[0][1].target = translate_volume(chan4 + fader);
            for (int c = 2; c < kTvChannels; c++) ch.tv_volume[0][c].target = 0;
            for (int i = 0; i < kAuxBuses; i++) {
                int32_t aux = ch.tv_control.aux[i];
                int32_t base = (ch.tv_mode & (1u << i)) ? chan4 + aux : chan4 + fader + aux;
                ch.tv_volume[1 + i][0].target = translate_volume(base);
                ch.tv_volume[1 + i][1].target = translate_volume(base);
                for (int c = 2; c < kTvChannels; c++) ch.tv_volume[1 + i][c].target = 0;
            }
        } else if (g_tv_sound_mode == kStereo || g_tv_sound_mode == kSurround) {
            int32_t chan4 = std::max<int32_t>(ch.tv_channels[4], -0x78);
            int32_t chan0 = ch.tv_channels[0];
            int32_t chan1 = ch.tv_channels[1];
            ch.tv_volume[0][0].target = translate_volume(chan4 + chan0 + fader);
            ch.tv_volume[0][1].target = translate_volume(chan4 + chan1 + fader);
            for (int c = 2; c < kTvChannels; c++) ch.tv_volume[0][c].target = 0;
            for (int i = 0; i < kAuxBuses; i++) {
                int32_t aux = ch.tv_control.aux[i];
                int32_t base = (ch.tv_mode & (1u << i)) ? aux : fader + aux;
                ch.tv_volume[1 + i][0].target = translate_volume(chan4 + chan0 + base);
                ch.tv_volume[1 + i][1].target = translate_volume(chan4 + chan1 + base);
                for (int c = 2; c < kTvChannels; c++) ch.tv_volume[1 + i][c].target = 0;
            }
        } else if (g_tv_sound_mode == kSurroundDpl2) {
            int32_t chan0 = ch.tv_channels[0];
            int32_t chan1 = ch.tv_channels[1];
            int32_t chan2 = ch.tv_channels[2];
            int32_t chan3 = ch.tv_channels[3];
            int32_t chan4 = ch.tv_channels[4];
            int32_t chan5 = ch.tv_channels[5];
            ch.tv_volume[0][0].target = translate_volume(fader + chan4 + chan0);
            ch.tv_volume[0][1].target = translate_volume(fader + chan4 + chan1);
            ch.tv_volume[0][2].target = translate_volume(fader + chan5);
            ch.tv_volume[0][3].target = translate_volume(fader + chan3 + chan5);
            ch.tv_volume[0][4].target = 0;
            ch.tv_volume[0][5].target = 0;
            for (int i = 0; i < 2; i++) {
                int32_t aux = ch.tv_control.aux[i];
                int32_t base = (ch.tv_mode & (1u << i)) ? aux : fader + aux;
                ch.tv_volume[1 + i][0].target = translate_volume(base + chan4 + chan0);
                ch.tv_volume[1 + i][1].target = translate_volume(base + chan4 + chan1);
                ch.tv_volume[1 + i][2].target = translate_volume(base + chan5 + chan2);
                ch.tv_volume[1 + i][3].target = translate_volume(base + chan5 + chan3);
                ch.tv_volume[1 + i][4].target = 0;
                ch.tv_volume[1 + i][5].target = 0;
            }
            for (int c = 0; c < kTvChannels; c++) ch.tv_volume[3][c].target = 0;
        } else if (g_tv_sound_mode == kSurround6Ch) {
            int32_t chan0 = ch.tv_channels[0];
            int32_t chan1 = ch.tv_channels[1];
            int32_t chan2 = ch.tv_channels[2];
            int32_t chan3 = ch.tv_channels[3];
            int32_t chan4 = ch.tv_channels[4];
            int32_t lfe = ch.tv_control.lfe;
            ch.tv_volume[0][0].target = translate_volume(fader + chan0);
            ch.tv_volume[0][1].target = translate_volume(fader + chan1);
            ch.tv_volume[0][4].target = translate_volume(fader + chan4);
            ch.tv_volume[0][2].target = translate_volume(fader + chan2);
            ch.tv_volume[0][3].target = translate_volume(fader + chan3);
            ch.tv_volume[0][5].target = translate_volume(fader + lfe);
            for (int i = 0; i < kAuxBuses; i++) {
                int32_t aux = ch.tv_control.aux[i];
                int32_t base = (ch.tv_mode & (1u << i)) ? aux : fader + aux;
                ch.tv_volume[1 + i][0].target = translate_volume(base + chan0);
                ch.tv_volume[1 + i][1].target = translate_volume(base + chan1);
                ch.tv_volume[1 + i][4].target = translate_volume(base + chan4);
                ch.tv_volume[1 + i][2].target = translate_volume(base + chan2);
                ch.tv_volume[1 + i][3].target = translate_volume(base + chan3);
                ch.tv_volume[1 + i][5].target = translate_volume(base + lfe);
            }
        }
        ch.tv_mode &= ~kModeVolume;
        ch.tv_mode |= kModeApply;
    }
    apply_tv_mix(ch.voice, ch);
}

int voice_index(uint32_t vpb) {
    if (!vpb) return -1;
    uint32_t idx = ld32(vpb + kVpbIndex);
    return idx < (uint32_t)kMaxVoices ? (int)idx : -1;
}

MixChannel* channel_of(uint32_t vpb) {
    int idx = voice_index(vpb);
    if (idx < 0) return nullptr;
    return &g_channels[idx];
}

MixControl* control_of(MixChannel& ch, uint32_t device, uint32_t index, uint32_t** mode_out, int16_t** channels_out) {
    if (device == (uint32_t)kDevTv && index == 0) {
        if (mode_out) *mode_out = &ch.tv_mode;
        if (channels_out) *channels_out = ch.tv_channels;
        return &ch.tv_control;
    }
    if (device == (uint32_t)kDevDrc && index < (uint32_t)kMaxDrc) {
        if (mode_out) *mode_out = &ch.drc_mode[index];
        if (channels_out) *channels_out = ch.drc_channels[index];
        return &ch.drc_control[index];
    }
    if (device == (uint32_t)kDevRmt && index < (uint32_t)kMaxRmt) {
        if (mode_out) *mode_out = &ch.rmt_mode[index];
        if (channels_out) *channels_out = ch.rmt_channels[index];
        return &ch.rmt_control[index];
    }
    return nullptr;
}

void assign_channel(uint32_t vpb, MixChannel& ch) {
    reset_channel(ch);
    ch.voice = vpb;
}

void init_input_control(MixChannel& ch, uint16_t input, uint32_t mode) {
    ch.update_mode = (mode & kModeInputMute) | kModeInputLevel;
    ch.input_level = (int16_t)input;
}

}

HLE(snduser2, MIXInit) {
    std::lock_guard<std::mutex> lk(g_mix_mutex);
    if (g_initialized) return;
    g_max_voices = kMaxVoices;
    for (int i = 0; i < g_max_voices; i++) reset_channel(g_channels[i]);
    g_initialized = true;
    g_tv_sound_mode = kStereo;
    g_drc_sound_mode = kStereo;
    g_rmt_sound_mode = kMono;
}

HLE(snduser2, MIXQuit) {
    std::lock_guard<std::mutex> lk(g_mix_mutex);
    g_initialized = false;
    g_max_voices = 0;
    for (auto& ch : g_channels) ch.voice = 0;
}

HLE(snduser2, MIXAssignChannel) {
    std::lock_guard<std::mutex> lk(g_mix_mutex);
    MixChannel* ch = channel_of(arg(c, 0));
    if (ch) assign_channel(arg(c, 0), *ch);
}

HLE(snduser2, MIXReleaseChannel) {
    std::lock_guard<std::mutex> lk(g_mix_mutex);
    MixChannel* ch = channel_of(arg(c, 0));
    if (ch) ch->voice = 0;
}

HLE(snduser2, MIXInitInputControl) {
    std::lock_guard<std::mutex> lk(g_mix_mutex);
    MixChannel* ch = channel_of(arg(c, 0));
    if (ch) init_input_control(*ch, (uint16_t)arg(c, 1), arg(c, 2));
}

HLE(snduser2, MIXSetInput) {
    std::lock_guard<std::mutex> lk(g_mix_mutex);
    MixChannel* ch = channel_of(arg(c, 0));
    if (!ch) return;
    ch->input_level = (int16_t)arg(c, 1);
    ch->update_mode |= kModeInputLevel;
}

HLE(snduser2, MIXInitChannel) {
    std::lock_guard<std::mutex> lk(g_mix_mutex);
    uint32_t vpb = arg(c, 0);
    MixChannel* ch = channel_of(vpb);
    if (!ch) return;
    uint32_t flags = arg(c, 1);
    assign_channel(vpb, *ch);
    init_input_control(*ch, (uint16_t)arg(c, 2), flags);
    ch->tv_control.aux[0] = (int16_t)arg(c, 3);
    ch->tv_control.aux[1] = (int16_t)arg(c, 4);
    ch->tv_control.aux[2] = (int16_t)arg(c, 5);
    ch->tv_control.pan = (int16_t)arg(c, 6);
    ch->tv_control.span = (int16_t)arg(c, 7);
    ch->tv_control.fader = (int16_t)ld32(c->r[1] + 8);
    ch->tv_mode = flags & (kModeVolume | kModeAuxFlags);
    set_device_pan(ch->tv_control, kDevTv, ch->tv_channels);
    ch->tv_mode |= kModeVolume;
    update_tv(*ch);
}

HLE(snduser2, MIXDRCInitChannel) {
    std::lock_guard<std::mutex> lk(g_mix_mutex);
    MixChannel* ch = channel_of(arg(c, 0));
    if (!ch) return;
    reset_drc(*ch, 0);
    ch->drc_control[0].aux[0] = (int16_t)arg(c, 2);
    ch->drc_control[0].pan = (int16_t)arg(c, 3);
    ch->drc_control[0].fader = (int16_t)arg(c, 4);
    ch->drc_mode[0] = arg(c, 1) & (kModeVolume | kModeAuxFlags);
    set_device_pan(ch->drc_control[0], kDevDrc, ch->drc_channels[0]);
    ch->drc_mode[0] |= kModeVolume;
}

HLE(snduser2, MIXInitDeviceControl) {
    std::lock_guard<std::mutex> lk(g_mix_mutex);
    uint32_t vpb = arg(c, 0);
    MixChannel* ch = channel_of(vpb);
    if (!ch) return;
    uint32_t device = arg(c, 1);
    uint32_t sub = arg(c, 2);
    uint32_t control = arg(c, 3);
    uint32_t mode = arg(c, 4);
    if (!control) return;
    uint32_t* mode_ptr = nullptr;
    int16_t* channels = nullptr;
    MixControl* dst = control_of(*ch, device, sub, &mode_ptr, &channels);
    if (!dst) return;
    ch->voice = vpb;
    MixControl guest;
    for (int i = 0; i < kAuxBuses; i++) guest.aux[i] = (int16_t)ld16(control + 2 * i);
    guest.pan = (int16_t)ld16(control + 6);
    guest.span = (int16_t)ld16(control + 8);
    guest.fader = (int16_t)ld16(control + 10);
    if (device == (uint32_t)kDevTv) reset_tv(*ch);
    else if (device == (uint32_t)kDevDrc) reset_drc(*ch, (int)sub);
    else reset_rmt(*ch, (int)sub);
    dst->pan = guest.pan;
    dst->span = guest.span;
    dst->fader = guest.fader;
    for (int i = 0; i < kAuxBuses; i++) dst->aux[i] = guest.aux[i];
    set_device_pan(*dst, (int)device, channels);
    if (device == (uint32_t)kDevRmt)
        *mode_ptr = mode & 0xF;
    else
        *mode_ptr = (mode & 0xF) | kModeVolume;
    if (device == (uint32_t)kDevTv) update_tv(*ch);
}

HLE(snduser2, MIXSetSoundMode) {
    std::lock_guard<std::mutex> lk(g_mix_mutex);
    int mode = (int)arg(c, 0);
    if (mode == kSurround || mode == kSurroundDpl2) mode = kStereo;
    if (mode != kMono && mode != kStereo) mode = kStereo;
    g_tv_sound_mode = mode;
}

HLE(snduser2, MIXGetSoundMode) {
    std::lock_guard<std::mutex> lk(g_mix_mutex);
    ret(c, (uint32_t)g_tv_sound_mode);
}

HLE(snduser2, MIXSetDeviceSoundMode) {
    std::lock_guard<std::mutex> lk(g_mix_mutex);
    uint32_t device = arg(c, 0);
    int mode = (int)arg(c, 1);
    bool is_tv = false;
    bool is_drc = false;
    if (device == (uint32_t)kDevTv) {
        if (mode != kMono && mode != kStereo && mode != kSurround && mode != kSurroundDpl2 && mode != kSurround6Ch) mode = kStereo;
        g_tv_sound_mode = mode;
        is_tv = true;
    } else if (device == (uint32_t)kDevDrc) {
        if (mode != kMono && mode != kStereo && mode != kSurround) mode = kStereo;
        g_drc_sound_mode = mode;
        is_drc = true;
    } else if (device == (uint32_t)kDevRmt) {
        if (mode != kMono) mode = kMono;
        g_rmt_sound_mode = mode;
    }
    for (int i = 0; i < g_max_voices; i++) {
        MixChannel& ch = g_channels[i];
        if (!ch.voice) continue;
        if (is_tv) {
            ch.tv_mode |= kModeVolume;
            set_device_pan(ch.tv_control, kDevTv, ch.tv_channels);
        }
        if (is_drc) {
            for (int j = 0; j < kMaxDrc; j++) {
                ch.drc_mode[j] |= kModeVolume;
                set_device_pan(ch.drc_control[j], kDevDrc, ch.drc_channels[j]);
            }
        }
    }
}

HLE(snduser2, MIXSetDeviceFader) {
    std::lock_guard<std::mutex> lk(g_mix_mutex);
    MixChannel* ch = channel_of(arg(c, 0));
    if (!ch) return;
    uint32_t* mode_ptr = nullptr;
    MixControl* ctl = control_of(*ch, arg(c, 1), arg(c, 2), &mode_ptr, nullptr);
    if (!ctl) return;
    int16_t nf = (int16_t)arg(c, 3);
    if (ctl->fader == nf) return;
    ctl->fader = nf;
    *mode_ptr |= kModeVolume;
}

HLE(snduser2, MIXSetDevicePan) {
    std::lock_guard<std::mutex> lk(g_mix_mutex);
    MixChannel* ch = channel_of(arg(c, 0));
    if (!ch) return;
    uint32_t* mode_ptr = nullptr;
    int16_t* channels = nullptr;
    MixControl* ctl = control_of(*ch, arg(c, 1), arg(c, 2), &mode_ptr, &channels);
    if (!ctl) return;
    int16_t np = (int16_t)arg(c, 3);
    if (ctl->pan == np) return;
    ctl->pan = np;
    set_device_pan(*ctl, (int)arg(c, 1), channels);
    *mode_ptr |= kModeVolume;
}

HLE(snduser2, MIXSetDeviceSPan) {
    std::lock_guard<std::mutex> lk(g_mix_mutex);
    MixChannel* ch = channel_of(arg(c, 0));
    if (!ch) return;
    uint32_t* mode_ptr = nullptr;
    int16_t* channels = nullptr;
    MixControl* ctl = control_of(*ch, arg(c, 1), arg(c, 2), &mode_ptr, &channels);
    if (!ctl) return;
    int16_t ns = (int16_t)arg(c, 3);
    if (ctl->span == ns) return;
    ctl->span = ns;
    set_device_pan(*ctl, (int)arg(c, 1), channels);
    *mode_ptr |= kModeVolume;
}

HLE(snduser2, MIXSetDeviceLFE) {
    std::lock_guard<std::mutex> lk(g_mix_mutex);
    MixChannel* ch = channel_of(arg(c, 0));
    if (!ch) return;
    if (arg(c, 1) != (uint32_t)kDevTv || arg(c, 2) != 0) return;
    int16_t nl = (int16_t)arg(c, 3);
    if (ch->tv_control.lfe == nl) return;
    ch->tv_control.lfe = nl;
    ch->tv_mode |= kModeVolume;
}

HLE(snduser2, MIXSetDeviceAux) {
    std::lock_guard<std::mutex> lk(g_mix_mutex);
    MixChannel* ch = channel_of(arg(c, 0));
    if (!ch) return;
    uint32_t aux = arg(c, 3);
    if (aux >= (uint32_t)kAuxBuses) return;
    uint32_t* mode_ptr = nullptr;
    MixControl* ctl = control_of(*ch, arg(c, 1), arg(c, 2), &mode_ptr, nullptr);
    if (!ctl) return;
    int16_t na = (int16_t)arg(c, 4);
    if (ctl->aux[aux] == na) return;
    ctl->aux[aux] = na;
    *mode_ptr |= kModeVolume;
}

HLE(snduser2, MIXUpdateSettings) {
    std::lock_guard<std::mutex> lk(g_mix_mutex);
    if (!g_initialized || g_max_voices <= 0) return;
    for (int i = 0; i < g_max_voices; i++) {
        MixChannel& ch = g_channels[i];
        if (!ch.voice) continue;
        bool volume_updated = false;
        if (ch.update_mode & kModeVolumeCommit) {
            ch.volume.volume = ch.volume.target;
            ch.update_mode &= ~kModeVolumeCommit;
            volume_updated = true;
        }
        if (!(ch.update_mode & kModeInputLevel)) {
            if (volume_updated)
                apply_ve(ch.voice, ch.volume.volume,
                         (int16_t)(((int32_t)ch.volume.target - (int32_t)ch.volume.volume) / kSamplesPerFrame));
        } else {
            uint16_t volume = 0;
            if (!(ch.update_mode & kModeInputMute)) volume = translate_volume(ch.input_level);
            ch.volume.target = volume;
            ch.update_mode &= ~kModeInputLevel;
            ch.update_mode |= kModeVolumeCommit;
            apply_ve(ch.voice, ch.volume.volume,
                     (int16_t)(((int32_t)ch.volume.target - (int32_t)ch.volume.volume) / kSamplesPerFrame));
        }
        update_tv(ch);
    }
}
