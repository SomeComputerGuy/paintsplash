/* This Source Code Form is subject to the terms of the Mozilla Public
   License, v. 2.0. If a copy of the MPL was not distributed with this
   file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#pragma once
#include <cstddef>
#include <cstdint>

namespace h264sps {

inline constexpr int32_t kOk = 0;
inline constexpr int32_t kBadStream = 0x1000000;
inline constexpr int32_t kInvalidParam = 0x1010000;

struct SpsInfo {
    uint32_t width = 0;
    uint32_t height = 0;
    bool frameMbsOnly = true;
    bool cropEnable = false;
    uint32_t cropLeft = 0, cropRight = 0, cropTop = 0, cropBottom = 0;
};

class BitReader {
  public:
    BitReader(const uint8_t* data, size_t length, bool stripEmulation = true) : data_(data), length_(length), stripEmulation_(stripEmulation) {}
    uint32_t readBit() {
        if (bitPos_ == 0) current_ = nextByte();
        uint32_t v = (current_ >> (7 - bitPos_)) & 1u;
        bitPos_ = (bitPos_ + 1) & 7;
        return v;
    }
    uint32_t readBits(int count) {
        uint32_t v = 0;
        for (int i = 0; i < count; i++) {
            v <<= 1;
            v |= readBit();
        }
        return v;
    }
    uint32_t readUe() {
        if (readBit()) return 0;
        for (int i = 1; i < 31; i++) {
            if (readBit()) return ((1u << i) - 1u) + readBits(i);
        }
        return 0;
    }
    int32_t readSe() {
        uint32_t codeNum = readUe();
        if (codeNum == 0) return 0;
        if (codeNum & 1u) return static_cast<int32_t>((codeNum + 1) / 2);
        return -static_cast<int32_t>((codeNum + 1) / 2);
    }

  private:
    uint8_t nextByte() {
        while (rawPos_ < length_) {
            uint8_t b = data_[rawPos_++];
            if (stripEmulation_ && zeroRun_ >= 2 && b == 0x03) {
                zeroRun_ = 0;
                continue;
            }
            zeroRun_ = (b == 0) ? zeroRun_ + 1 : 0;
            return b;
        }
        return 0;
    }
    const uint8_t* data_;
    size_t length_;
    bool stripEmulation_;
    size_t rawPos_ = 0;
    int zeroRun_ = 0;
    uint8_t current_ = 0;
    int bitPos_ = 0;
};

inline void parseScalingList(BitReader& reader, int size) {
    int32_t lastScale = 8;
    int32_t nextScale = 8;
    for (int i = 0; i < size; i++) {
        if (nextScale != 0) {
            int32_t delta = reader.readSe();
            nextScale = (lastScale + delta + 256) % 256;
        }
        if (nextScale != 0) lastScale = nextScale;
    }
}

inline bool parseSps(const uint8_t* rbsp, size_t length, SpsInfo& out, bool stripEmulation = true) {
    if (!rbsp) return false;
    BitReader reader(rbsp, length, stripEmulation);
    out = SpsInfo{};
    uint32_t profile = reader.readBits(8);
    if (profile != 66 && profile != 77 && profile != 100) return false;
    reader.readBits(8);
    reader.readBits(8);
    if (reader.readUe() >= 32) return false;
    if (profile == 100) {
        uint32_t chromaFormat = reader.readUe();
        if (chromaFormat > 1) return false;
        reader.readUe();
        reader.readUe();
        reader.readBit();
        if (reader.readBit()) {
            for (int i = 0; i < 8; i++) {
                if (reader.readBit()) parseScalingList(reader, i < 6 ? 16 : 64);
            }
        }
    }
    if (reader.readUe() > 12) return false;
    uint32_t pocType = reader.readUe();
    if (pocType > 2) return false;
    if (pocType == 0) {
        if (reader.readUe() > 12) return false;
    } else if (pocType == 1) {
        reader.readBit();
        reader.readSe();
        reader.readSe();
        uint32_t numRef = reader.readUe();
        if (numRef > 0xFF) return false;
        for (uint32_t i = 0; i < numRef; i++) reader.readSe();
    }
    if (reader.readUe() > 16) return false;
    reader.readBit();
    uint32_t width = 16u * (reader.readUe() + 1u);
    if ((width & 0xFFF0u) < 0x10u) return false;
    uint32_t heightMap = 16u * (reader.readUe() + 1u);
    if ((heightMap & 0xFFF0u) < 0x10u) return false;
    out.width = width;
    out.frameMbsOnly = reader.readBit() != 0;
    if (!out.frameMbsOnly) reader.readBit();
    reader.readBit();
    if (reader.readBit()) {
        out.cropEnable = true;
        out.cropLeft = reader.readUe();
        out.cropRight = reader.readUe();
        out.cropTop = reader.readUe();
        out.cropBottom = reader.readUe();
    }
    reader.readBit();
    out.height = out.frameMbsOnly ? heightMap : heightMap * 2u;
    return out.width != 0 && out.height != 0;
}

inline int32_t findDecStartPoint(const uint8_t* data, size_t length, uint32_t& offsetOut) {
    if (!data || length < 4) return kInvalidParam;
    for (size_t i = 0; i + 4 < length; i++) {
        if (data[i] != 0 || data[i + 1] != 0 || data[i + 2] != 1) continue;
        if ((data[i + 3] & 0x9Fu) != 7) continue;
        offsetOut = i > 0 ? static_cast<uint32_t>(i - 1) : 0;
        return kOk;
    }
    return kBadStream;
}

inline bool nextSegment(const uint8_t* data, size_t length, size_t& pos, size_t& segStart, size_t& segEnd, bool mustEndAtStartCode) {
    if (pos >= length) return false;
    size_t next = pos;
    if (next + 3 <= length && data[next] == 0 && data[next + 1] == 0 && data[next + 2] == 1) next += 3;
    else if (next + 4 <= length && data[next] == 0 && data[next + 1] == 0 && data[next + 2] == 0 && data[next + 3] == 1) next += 4;
    size_t found = static_cast<size_t>(-1);
    while (next + 3 < length) {
        if (data[next] == 0 && data[next + 1] == 0 && (data[next + 2] == 1 || (next + 4 <= length && data[next + 2] == 0 && data[next + 3] == 1))) { found = next; break; }
        next++;
    }
    if (found == static_cast<size_t>(-1)) {
        if (mustEndAtStartCode) return false;
        found = length;
    }
    if (found <= pos) return false;
    segStart = pos;
    if (pos + 3 <= length && data[pos] == 0 && data[pos + 1] == 0 && data[pos + 2] == 1) segStart = pos + 3;
    else if (pos + 4 <= length && data[pos] == 0 && data[pos + 1] == 0 && data[pos + 2] == 0 && data[pos + 3] == 1) segStart = pos + 4;
    segEnd = found;
    pos = found;
    return true;
}

inline int32_t getImageSize(const uint8_t* data, int32_t streamSize, int32_t offset, uint32_t& widthOut, uint32_t& heightOut) {
    if (!data || streamSize < 4 || offset < 0) return kInvalidParam;
    if (offset >= streamSize - 4) return kInvalidParam;
    size_t length = static_cast<size_t>(streamSize);
    size_t cur = static_cast<size_t>(offset);
    while (cur + 2 < length) {
        if (data[cur] != 1) { cur++; continue; }
        if (cur < 2 || data[cur - 2] != 0 || data[cur - 1] != 0) { cur++; continue; }
        if ((data[cur + 1] & 0x1Fu) != 7) { cur++; continue; }
        SpsInfo sps;
        if (!parseSps(data + cur + 2, length - (cur + 2), sps, false)) return kBadStream;
        widthOut = sps.width;
        heightOut = sps.height;
        return (widthOut && heightOut) ? kOk : kBadStream;
    }
    return kBadStream;
}

inline int32_t checkDecUnitLength(const uint8_t* data, size_t length, uint32_t& unitLengthOut) {
    if (!data) return kInvalidParam;
    if (length < 4) return kBadStream;
    bool hasStartcode = false;
    size_t firstStart = 0;
    for (size_t i = 0; i + 3 < length; i++) {
        if (data[i] == 0 && data[i + 1] == 0 && data[i + 2] == 1) {
            hasStartcode = true;
            firstStart = i;
            break;
        }
    }
    if (!hasStartcode) return kBadStream;
    size_t pos = firstStart, segStart = 0, segEnd = 0;
    while (nextSegment(data, length, pos, segStart, segEnd, true)) {
        if (segStart >= segEnd) continue;
        uint8_t header = data[segStart];
        if (header & 0x80u) continue;
        uint8_t type = static_cast<uint8_t>(header & 0x1Fu);
        if (type == 14 || type == 20 || type == 21) continue;
        if (type == 1 || type == 5) {
            unitLengthOut = static_cast<uint32_t>(segEnd);
            return kOk;
        }
    }
    return kBadStream;
}

inline bool isIdrSlice(const uint8_t* data, size_t length) {
    if (!data || !length) return false;
    size_t pos = 0, segStart = 0, segEnd = 0;
    while (nextSegment(data, length, pos, segStart, segEnd, false)) {
        if (segStart >= segEnd) continue;
        uint8_t header = data[segStart];
        if (header & 0x80u) return false;
        uint8_t type = static_cast<uint8_t>(header & 0x1Fu);
        if (type == 1) return false;
        if (type == 5) return true;
    }
    return false;
}

}
