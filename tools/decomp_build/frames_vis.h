#pragma once
#define GABI_FRAME_INFO_EXTERN 1
#include <cstdint>
#include "native_frames.h"
extern "C" __attribute__((visibility("default"))) const GabiFrameInfo* gmem_frame_info(uint32_t addr);

#define PAINTSPLASH_DECOMP_FRAME_SLOTS 1
enum : uint8_t {
    DECOMP_FS_NONE = 0,
    DECOMP_FS_TAIL = 1,
    DECOMP_FS_FRAME = 2,
    DECOMP_FS_ITEMS = 3,
};
enum : uint8_t { DECOMP_FS_BACKCHAIN = 1, DECOMP_FS_LR = 2 };
struct DecompFrameSlot {
    uint32_t addr;
    uint32_t size;
    uint8_t kind;
    uint8_t flags;
    uint8_t ngpr;
    uint8_t reserved;
    uint16_t lr_off;
    uint16_t hi_off, lo_off;
    uint16_t reserved2;
    const GabiFrameInfo* fi;
    const GabiFrameItem* gpr;
};
extern "C" __attribute__((visibility("default"))) const DecompFrameSlot* g_decomp_frame_slots;
extern "C" __attribute__((visibility("default"))) const DecompFrameSlot* decomp_frame_slot_find(uint32_t addr);
