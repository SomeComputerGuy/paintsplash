#pragma once
#include <cstdint>
#include <cstring>
#include "../mem_writes.h"

struct GuestPicture {
    uint64_t seq = 0;
    uint64_t hash = 0;
    uint64_t gen = 0;

    static uint64_t mix(uint64_t h, uint64_t w) {
        h = (h ^ w) * 0x100000001B3ull;
        return h ^ (h >> 29);
    }

    static uint64_t rows_hash(const uint8_t* base, uint32_t rowBytes, uint32_t pitchBytes, uint32_t rows) {
        uint64_t h[4] = {0xCBF29CE484222325ull, 0x84222325CBF29CE4ull, 0x9E3779B97F4A7C15ull, 0xC2B2AE3D27D4EB4Full};
        for (uint32_t y = 0; y < rows; y++) {
            const uint8_t* p = base + (size_t)y * pitchBytes;
            uint32_t x = 0;
            for (; x + 32 <= rowBytes; x += 32) {
                uint64_t w[4];
                memcpy(w, p + x, 32);
                for (int k = 0; k < 4; k++) h[k] = mix(h[k], w[k]);
            }
            for (; x + 8 <= rowBytes; x += 8) {
                uint64_t w;
                memcpy(&w, p + x, 8);
                h[0] = mix(h[0], w);
            }
            for (; x < rowBytes; x++) h[0] = mix(h[0], p[x]);
        }
        return mix(mix(mix(h[0], h[1]), h[2]), h[3]);
    }

    void written(uint64_t writeSeq, const uint8_t* base, uint32_t rowBytes, uint32_t pitchBytes, uint32_t rows) {
        seq = writeSeq;
        gen = memw::now();
        hash = rows_hash(base, rowBytes, pitchBytes, rows);
    }

    bool cpu_replaced(uint64_t writeSeq, uint32_t addr, const uint8_t* base, uint32_t rowBytes, uint32_t pitchBytes, uint32_t rows) {
        if (!seq || seq != writeSeq || memw::unchanged_since(addr, pitchBytes * rows, gen)) return false;
        gen = memw::now();
        const uint64_t h = rows_hash(base, rowBytes, pitchBytes, rows);
        if (h == hash) return false;
        hash = h;
        return true;
    }
};
