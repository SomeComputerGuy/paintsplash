/* This Source Code Form is subject to the terms of the Mozilla Public
   License, v. 2.0. If a copy of the MPL was not distributed with this
   file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#include "../runtime.h"
#include "h264_sps.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <chrono>
#include <cstdint>
#include <cstring>
#include <deque>
#include <memory>
#include <mutex>
#include <thread>
#include <unordered_map>
#include <vector>

#if defined(__ANDROID__)
#include <media/NdkMediaCodec.h>
#include <media/NdkMediaError.h>
#include <media/NdkMediaFormat.h>
#endif

namespace {

constexpr uint32_t kOk = 0;
constexpr uint32_t kExecOk = 0x80u | 100u;
constexpr uint32_t kExecRecover = 0x400u;
constexpr uint32_t kGuestCtxSize = 40;
constexpr uint32_t kMaxBitstreamCopy = 64u << 20;

struct FrameInfo {
    uint32_t width = 0;
    uint32_t height = 0;
    uint32_t bytesPerRow = 0;
    bool cropEnable = false;
    uint32_t cropTop = 0, cropBottom = 0, cropLeft = 0, cropRight = 0;
    double timestamp = 0.0;
    uint32_t imageOutput = 0;
};

struct Pending {
    uint64_t seq = 0;
    uint32_t imageOutput = 0;
    double timestamp = 0.0;
    int64_t ptsUs = 0;
    uint32_t width = 0, height = 0, cropLeft = 0, cropRight = 0, cropTop = 0, cropBottom = 0; bool cropEnable = false;
};

struct Session {
    std::recursive_mutex mutex;
    uint32_t work = 0;
    uint32_t id = 0;
    uint32_t bitstreamPtr = 0;
    uint32_t bitstreamLen = 0;
    double timestamp = 0.0;
    uint32_t outputFunc = 0;
    uint32_t outputPerFrame = 0;
    uint32_t userParam = 0;
    uint32_t scratchBlock = 0;
    uint32_t cbDepth = 0;
    bool firstBegin = true;
    bool tryingToRecover = false;
    bool opened = false;
    uint32_t width = 0;
    uint32_t height = 0;
    bool cropEnable = false;
    bool frameMbsOnly = true;
    uint32_t cropLeft = 0, cropRight = 0, cropTop = 0, cropBottom = 0;
    uint64_t nextSeq = 1;
    std::vector<uint8_t> cachedSps;
    std::vector<uint8_t> cachedPps;
    std::deque<Pending> pending;
#if defined(__ANDROID__)
    AMediaCodec* codec = nullptr;
    bool codecStarted = false;
    bool fmtValid = false;
    uint32_t outW = 0;
    uint32_t outH = 0;
    uint32_t outStride = 0;
    uint32_t outSliceH = 0;
    uint32_t outColor = 21;
    uint32_t cropL = 0, cropT = 0, cropR = 0, cropB = 0;
    bool haveCrop = false;
    bool eosSeen = false;
#endif
};

using SessionPtr = std::shared_ptr<Session>;

std::mutex g_mutex;
std::unordered_map<uint32_t, SessionPtr> g_sessions;
std::atomic<uint32_t> g_nextId{1};

SessionPtr acquireRaw(uint32_t work, bool create) {
    if (!work) return nullptr;
    std::lock_guard<std::mutex> lock(g_mutex);
    auto it = g_sessions.find(work);
    if (it != g_sessions.end()) {
        return it->second;
    }
    if (!create) return nullptr;
    SessionPtr session = std::make_shared<Session>();
    session->work = work;
    g_sessions.emplace(work, session);
    return session;
}

struct SessionGuard {
    SessionPtr session;
    std::unique_lock<std::recursive_mutex> lock;
    explicit SessionGuard(SessionPtr s) : session(std::move(s)) {
        if (!session) return;
        while (!session->mutex.try_lock()) {
            BlockingScope b;
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        lock = std::unique_lock<std::recursive_mutex>(session->mutex, std::adopt_lock);
    }
};

void writeCtxMirror(const Session& s, uint32_t work) {
    if (!work) return;
    st32(work + 0, s.bitstreamPtr);
    st32(work + 4, s.bitstreamLen);
    stf64(work + 8, s.timestamp);
    st32(work + 16, s.outputFunc);
    st8(work + 20, s.outputPerFrame ? 1 : 0);
    st32(work + 24, s.userParam);
    st32(work + 28, s.id);
    st8(work + 36, s.firstBegin ? 1 : 0);
    st8(work + 37, s.tryingToRecover ? 1 : 0);
}

void syncInFlight(Session& s) {
    if (s.work) st32(s.work + 32, static_cast<uint32_t>(s.pending.size()));
}

void refreshFromGuest(Session& s) {
    if (!s.work) return;
    if (s.id && ld32(s.work + 28) != s.id) return;
    s.bitstreamPtr = ld32(s.work + 0);
    s.bitstreamLen = ld32(s.work + 4);
    s.timestamp = ldf64(s.work + 8);
    s.outputFunc = ld32(s.work + 16);
    s.outputPerFrame = ld8(s.work + 20);
    s.userParam = ld32(s.work + 24);
}

uint32_t guestStrideFor(uint32_t width) { return (width + 0xFFu) & ~0xFFu; }

void fillBlack(uint32_t guestAddr, uint32_t width, uint32_t height) {
    if (!guestAddr || !width || !height) return;
    uint32_t stride = guestStrideFor(width);
    uint8_t* dst = mem::ptr(guestAddr);
    std::memset(dst, 16, static_cast<size_t>(stride) * height);
    uint8_t* uv = dst + static_cast<size_t>(stride) * height;
    std::memset(uv, 128, static_cast<size_t>(stride) * (height / 2));
}

void doCallback(Cpu* c, Session& s, const FrameInfo& frame) {
    if (s.work && (!s.id || ld32(s.work + 28) == s.id)) {
        s.outputFunc = ld32(s.work + 16);
        s.userParam = ld32(s.work + 24);
    }
    if (!s.outputFunc) return;
    if (!s.scratchBlock) s.scratchBlock = mem::host_alloc(256 * 8, 8);
    uint32_t base = s.scratchBlock + (s.cbDepth % 8) * 256;
    std::memset(mem::ptr(base), 0, 256);
    uint32_t frameOut = base;
    uint32_t resultArray = base + 128;
    uint32_t cb = base + 144;
    st32(frameOut + 0x00, 100);
    stf64(frameOut + 0x08, frame.timestamp);
    st32(frameOut + 0x10, frame.width);
    st32(frameOut + 0x14, frame.height);
    st32(frameOut + 0x18, frame.bytesPerRow);
    st32(frameOut + 0x1C, frame.cropEnable ? 1 : 0);
    st32(frameOut + 0x20, frame.cropTop);
    st32(frameOut + 0x24, frame.cropBottom);
    st32(frameOut + 0x28, frame.cropLeft);
    st32(frameOut + 0x2C, frame.cropRight);
    st32(frameOut + 0x44, frame.imageOutput);
    st32(resultArray + 0, frameOut);
    st32(cb + 0, 1);
    st32(cb + 4, resultArray);
    st32(cb + 8, s.userParam);
    s.cbDepth++;
    guest_call(c, s.outputFunc, {cb});
    s.cbDepth--;
}

void emitBlackFrame(Cpu* c, Session& s, uint32_t imageOutput, double timestamp) {
    FrameInfo frame;
    frame.width = s.width;
    frame.height = s.height;
    frame.bytesPerRow = guestStrideFor(frame.width);
    frame.cropEnable = s.cropEnable;
    frame.cropLeft = s.cropLeft;
    frame.cropRight = s.cropRight;
    frame.cropTop = s.cropTop;
    frame.cropBottom = s.cropBottom;
    frame.timestamp = timestamp;
    frame.imageOutput = imageOutput;
    fillBlack(imageOutput, frame.width, frame.height);
    doCallback(c, s, frame);
}

#if defined(__ANDROID__)
bool removePending(Session& s, uint64_t seq) {
    for (auto it = s.pending.begin(); it != s.pending.end(); ++it) {
        if (it->seq == seq) {
            s.pending.erase(it);
            syncInFlight(s);
            return true;
        }
    }
    return false;
}

int64_t ptsFromTimestamp(double ts) {
    if (std::isfinite(ts) && ts > 0.0 && ts < 100000.0) return static_cast<int64_t>(std::llround(ts * 1000000.0));
    if (std::isfinite(ts) && ts >= 100000.0 && ts < 1.0e15) return static_cast<int64_t>(std::llround(ts));
    return 0;
}
#endif

#if defined(__ANDROID__)
void destroyCodec(Session& s);
#endif

void emitBlackPending(Cpu* c, Session& s, const Pending& p) {
    FrameInfo frame{p.width, p.height, guestStrideFor(p.width), p.cropEnable, p.cropTop, p.cropBottom, p.cropLeft, p.cropRight, p.timestamp, p.imageOutput};
    fillBlack(p.imageOutput, p.width, p.height);
    doCallback(c, s, frame);
}

bool emitBlackFront(Cpu* c, Session& s, bool afterCallback = false) {
    if (s.pending.empty()) return false;
    Pending pending = s.pending.front();
    s.pending.pop_front();
    if (!afterCallback) syncInFlight(s);
    emitBlackPending(c, s, pending);
    if (afterCallback) syncInFlight(s);
    return true;
}

void noteStream([[maybe_unused]] Cpu* c, Session& s, const uint8_t* data, size_t length) {
    bool parsed = false;
    bool gotSps = false;
    bool gotPps = false;
    size_t pos = 0, segStart = 0, segEnd = 0;
    while (h264sps::nextSegment(data, length, pos, segStart, segEnd, false)) {
        if (segStart >= segEnd) continue;
        uint8_t type = static_cast<uint8_t>(data[segStart] & 0x1Fu);
        if (type == 7 && !gotSps) {
            gotSps = true;
            s.cachedSps = {0, 0, 0, 1};
            s.cachedSps.insert(s.cachedSps.end(), data + segStart, data + segEnd);
            h264sps::SpsInfo info;
            if (h264sps::parseSps(data + segStart + 1, segEnd - (segStart + 1), info)) {
                parsed = true;
                s.cropEnable = info.cropEnable;
                s.frameMbsOnly = info.frameMbsOnly;
                s.cropLeft = info.cropLeft;
                s.cropRight = info.cropRight;
                s.cropTop = info.cropTop;
                s.cropBottom = info.cropBottom;
                if (!s.width || s.width != info.width || s.height != info.height) {
                    s.width = info.width;
                    s.height = info.height;
                    s.cachedPps.clear();
                    gotPps = false;
#if defined(__ANDROID__)
                    while (emitBlackFront(c, s)) {}
                    if (s.codec) destroyCodec(s);
#endif
                }
            }
        } else if (type == 8 && !gotPps) {
            gotPps = true;
            s.cachedPps = {0, 0, 0, 1};
            s.cachedPps.insert(s.cachedPps.end(), data + segStart, data + segEnd);
        }
        if (gotSps && gotPps && parsed) break;
    }
}

#if defined(__ANDROID__)
void destroyCodec(Session& s) {
    if (s.codec) {
        if (s.codecStarted) AMediaCodec_stop(s.codec);
        AMediaCodec_delete(s.codec);
        s.codec = nullptr;
        s.codecStarted = false;
    }
    s.eosSeen = s.fmtValid = false;
    s.outW = s.outH = s.outStride = s.outSliceH = 0;
    s.outColor = 21;
    s.cropL = s.cropT = s.cropR = s.cropB = 0;
    s.haveCrop = false;
}

bool startConfiguredCodec(Session& s, size_t length) {
    AMediaFormat* format = AMediaFormat_new();
    if (!format) return false;
    AMediaFormat_setString(format, AMEDIAFORMAT_KEY_MIME, "video/avc");
    AMediaFormat_setInt32(format, AMEDIAFORMAT_KEY_WIDTH, static_cast<int32_t>(s.width));
    AMediaFormat_setInt32(format, AMEDIAFORMAT_KEY_HEIGHT, static_cast<int32_t>(s.height));
    AMediaFormat_setInt32(format, AMEDIAFORMAT_KEY_COLOR_FORMAT, 21);
    int32_t maxInput = static_cast<int32_t>(std::max<size_t>(length, size_t(1) << 18));
    AMediaFormat_setInt32(format, AMEDIAFORMAT_KEY_MAX_INPUT_SIZE, maxInput);
    if (!s.cachedSps.empty()) AMediaFormat_setBuffer(format, AMEDIAFORMAT_KEY_CSD_0, s.cachedSps.data(), s.cachedSps.size());
    if (!s.cachedPps.empty()) AMediaFormat_setBuffer(format, AMEDIAFORMAT_KEY_CSD_1, s.cachedPps.data(), s.cachedPps.size());
    media_status_t status = AMediaCodec_configure(s.codec, format, nullptr, nullptr, 0);
    AMediaFormat_delete(format);
    if (status != AMEDIA_OK) return false;
    if (AMediaCodec_start(s.codec) != AMEDIA_OK) return false;
    s.codecStarted = true;
    s.fmtValid = false;
    s.eosSeen = false;
    return true;
}

bool ensureCodec(Session& s, size_t length) {
    if (s.codec && s.codecStarted) return true;
    if (!s.width) return false;
    if (!s.codec) {
        s.codec = AMediaCodec_createDecoderByType("video/avc");
        if (!s.codec) return false;
    }
    if (!startConfiguredCodec(s, length)) {
        destroyCodec(s);
        return false;
    }
    return true;
}

void readOutputFormat(Session& s) {
    if (!s.codec) return;
    AMediaFormat* format = AMediaCodec_getOutputFormat(s.codec);
    if (!format) return;
    int32_t value = 0;
    if (AMediaFormat_getInt32(format, AMEDIAFORMAT_KEY_WIDTH, &value)) s.outW = static_cast<uint32_t>(value);
    if (AMediaFormat_getInt32(format, AMEDIAFORMAT_KEY_HEIGHT, &value)) s.outH = static_cast<uint32_t>(value);
    if (AMediaFormat_getInt32(format, AMEDIAFORMAT_KEY_STRIDE, &value)) s.outStride = static_cast<uint32_t>(value);
    if (AMediaFormat_getInt32(format, AMEDIAFORMAT_KEY_SLICE_HEIGHT, &value)) s.outSliceH = static_cast<uint32_t>(value);
    if (AMediaFormat_getInt32(format, AMEDIAFORMAT_KEY_COLOR_FORMAT, &value)) s.outColor = static_cast<uint32_t>(value);
    int32_t cropLeft = 0, cropTop = 0, cropRight = 0, cropBottom = 0;
    bool haveLeft = AMediaFormat_getInt32(format, "crop-left", &cropLeft) != 0;
    bool haveTop = AMediaFormat_getInt32(format, "crop-top", &cropTop) != 0;
    bool haveRight = AMediaFormat_getInt32(format, "crop-right", &cropRight) != 0;
    bool haveBottom = AMediaFormat_getInt32(format, "crop-bottom", &cropBottom) != 0;
    s.haveCrop = haveLeft && haveTop && haveRight && haveBottom && cropLeft >= 0 && cropTop >= 0 && cropRight >= cropLeft && cropBottom >= cropTop && static_cast<uint32_t>(cropRight) < s.outW && static_cast<uint32_t>(cropBottom) < s.outH;
    if (s.haveCrop) {
        s.cropL = static_cast<uint32_t>(cropLeft);
        s.cropT = static_cast<uint32_t>(cropTop);
        s.cropR = static_cast<uint32_t>(cropRight);
        s.cropB = static_cast<uint32_t>(cropBottom);
    }
    AMediaFormat_delete(format);
    s.fmtValid = true;
}

bool copyDecodedFrame(Session& s, const uint8_t* src, size_t srcSize, uint32_t guestAddr, FrameInfo& frame) {
    uint32_t codedW = s.outW ? s.outW : s.width;
    uint32_t codedH = s.outH ? s.outH : s.height;
    if (!codedW || !codedH || !src || !guestAddr) return false;
    if (s.outColor == 20) return false;
    uint32_t dispL = 0, dispT = 0, dispW = codedW, dispH = codedH, cropRight = 0, cropBottom = 0;
    bool cropEnable = false;
    if (s.haveCrop) {
        dispL = s.cropL;
        dispT = s.cropT;
        dispW = s.cropR - s.cropL + 1;
        dispH = s.cropB - s.cropT + 1;
        cropEnable = dispW != codedW || dispH != codedH;
        cropRight = ((codedW - 1) - s.cropR) >> 1;
        cropBottom = ((codedH - 1) - s.cropB) >> (s.frameMbsOnly ? 1 : 2);
    }
    if (dispL > codedW || dispT > codedH || dispW > codedW - dispL || dispH > codedH - dispT) return false;
    uint32_t srcStride = s.outStride ? s.outStride : codedW;
    uint32_t srcSliceH = s.outSliceH ? s.outSliceH : codedH;
    if (srcSize < static_cast<size_t>(srcStride) * codedH) return false;
    uint32_t guestStride = guestStrideFor(codedW);
    uint8_t* dst = mem::ptr(guestAddr);
    frame.width = codedW;
    frame.height = codedH;
    frame.bytesPerRow = guestStride;
    frame.cropEnable = cropEnable;
    frame.cropTop = dispT >> (s.frameMbsOnly ? 1 : 2);
    frame.cropBottom = cropBottom;
    frame.cropLeft = dispL >> 1;
    frame.cropRight = cropRight;
    frame.imageOutput = guestAddr;
    uint8_t* uvDst = dst + static_cast<size_t>(guestStride) * codedH;
    for (uint32_t row = 0; row < codedH; row++) {
        std::memcpy(dst + static_cast<size_t>(row) * guestStride, src + static_cast<size_t>(row) * srcStride, codedW);
    }
    uint32_t chromaRowsToCopy = codedH / 2;
    if (s.outColor == 19) {
        uint32_t chromaStride = (srcStride + 1) / 2;
        uint32_t chromaRows = srcSliceH / 2;
        size_t uOff = static_cast<size_t>(srcStride) * srcSliceH;
        size_t vOff = uOff + static_cast<size_t>(chromaStride) * chromaRows;
        if (srcSize < vOff + static_cast<size_t>(chromaStride) * chromaRows) return false;
        const uint8_t* uSrc = src + uOff;
        const uint8_t* vSrc = src + vOff;
        for (uint32_t row = 0; row < chromaRowsToCopy && row < chromaRows; row++) {
            const uint8_t* uRow = uSrc + static_cast<size_t>(row) * chromaStride;
            const uint8_t* vRow = vSrc + static_cast<size_t>(row) * chromaStride;
            uint8_t* dstRow = uvDst + static_cast<size_t>(row) * guestStride;
            for (uint32_t x = 0; x < codedW / 2; x++) {
                dstRow[2 * x] = uRow[x];
                dstRow[2 * x + 1] = vRow[x];
            }
        }
    } else {
        const uint8_t* uvSrc = src + static_cast<size_t>(srcStride) * srcSliceH;
        if (srcSize < static_cast<size_t>(srcStride) * srcSliceH + static_cast<size_t>(srcStride) * (codedH / 2)) return false;
        uint32_t uvBytes = codedW & ~1u;
        for (uint32_t row = 0; row < chromaRowsToCopy; row++) {
            std::memcpy(uvDst + static_cast<size_t>(row) * guestStride, uvSrc + static_cast<size_t>(row) * srcStride, uvBytes);
        }
    }
    return true;
}

bool drainOne(Cpu* c, Session& s, int64_t timeoutUs, bool afterCallback = false) {
    if (!s.codec || !s.codecStarted || s.pending.empty()) return false;
    AMediaCodecBufferInfo info{};
    ssize_t index;
    {
        BlockingScope blockingScope;
        index = AMediaCodec_dequeueOutputBuffer(s.codec, &info, timeoutUs);
    }
    if (index == AMEDIACODEC_INFO_OUTPUT_FORMAT_CHANGED) {
        readOutputFormat(s);
        return false;
    }
    if (index < 0) return false;
    if (!s.fmtValid) readOutputFormat(s);
    if (info.flags & AMEDIACODEC_BUFFER_FLAG_END_OF_STREAM) {
        s.eosSeen = true;
        AMediaCodec_releaseOutputBuffer(s.codec, static_cast<size_t>(index), false);
        return false;
    }
    size_t pick = s.pending.size();
    for (size_t i = 0; i < s.pending.size(); i++) {
        if (s.pending[i].ptsUs == static_cast<int64_t>(info.presentationTimeUs)) {
            pick = i;
            break;
        }
    }
    if (pick == s.pending.size()) {
        AMediaCodec_releaseOutputBuffer(s.codec, static_cast<size_t>(index), false);
        return false;
    }
    Pending pending = s.pending[pick];
    if (!afterCallback) {
        s.pending.erase(s.pending.begin() + static_cast<std::ptrdiff_t>(pick));
        syncInFlight(s);
    }
    size_t outSize = 0;
    uint8_t* buffer = AMediaCodec_getOutputBuffer(s.codec, static_cast<size_t>(index), &outSize);
    FrameInfo frame;
    frame.timestamp = pending.timestamp;
    frame.imageOutput = pending.imageOutput;
    bool copied = false;
    if (buffer && outSize > static_cast<size_t>(info.offset)) {
        size_t available = outSize - static_cast<size_t>(info.offset);
        copied = copyDecodedFrame(s, buffer + info.offset, available, pending.imageOutput, frame);
    }
    AMediaCodec_releaseOutputBuffer(s.codec, static_cast<size_t>(index), false);
    if (!copied) emitBlackPending(c, s, pending);
    else doCallback(c, s, frame);
    if (afterCallback) {
        for (auto it = s.pending.begin(); it != s.pending.end(); ++it) {
            if (it->seq == pending.seq) { s.pending.erase(it); break; }
        }
        syncInFlight(s);
    }
    return true;
}

bool feedInput(Cpu* c, Session& s, const uint8_t* data, size_t length, int64_t ptsUs) {
    AMediaCodec* codec = s.codec;
    size_t offset = 0;
    bool queued = false;
    auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
    while (offset < length) {
        if (s.codec != codec) break;
        BlockingScope blockingScope;
        ssize_t index = AMediaCodec_dequeueInputBuffer(s.codec, 100000);
        if (index < 0) {
            if (drainOne(c, s, 0)) continue;
            if (std::chrono::steady_clock::now() > deadline) break;
            continue;
        }
        size_t bufferSize = 0;
        uint8_t* buffer = AMediaCodec_getInputBuffer(s.codec, static_cast<size_t>(index), &bufferSize);
        if (!buffer || !bufferSize) break;
        size_t chunk = std::min(bufferSize, length - offset);
        std::memcpy(buffer, data + offset, chunk);
        uint32_t flags = (offset + chunk < length) ? AMEDIACODEC_BUFFER_FLAG_PARTIAL_FRAME : 0;
        if (AMediaCodec_queueInputBuffer(s.codec, static_cast<size_t>(index), 0, chunk, static_cast<uint64_t>(ptsUs), flags) != AMEDIA_OK) break;
        queued = true;
        offset += chunk;
    }
    if (offset < length) {
        if (queued && s.codec == codec) {
            while (emitBlackFront(c, s)) {}
            if (s.codec == codec) destroyCodec(s);
            s.pending.clear();
            syncInFlight(s);
        }
        return false;
    }
    return true;
}

bool queueEos(Cpu* c, Session& s) {
    if (!s.codec || !s.codecStarted) return false;
    auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(2);
    while (std::chrono::steady_clock::now() < deadline) {
        BlockingScope blockingScope;
        ssize_t index = AMediaCodec_dequeueInputBuffer(s.codec, 100000);
        if (index >= 0) {
            return AMediaCodec_queueInputBuffer(s.codec, static_cast<size_t>(index), 0, 0, 0, AMEDIACODEC_BUFFER_FLAG_END_OF_STREAM) == AMEDIA_OK;
        }
        drainOne(c, s, 0, true);
    }
    return false;
}
#endif

void setParamField(Cpu* c, uint32_t Session::*field, uint32_t value) {
    uint32_t work = arg(c, 0);
    SessionGuard guard(acquireRaw(work, false));
    if (guard.session) {
        refreshFromGuest(*guard.session);
        (*guard.session).*field = value;
        writeCtxMirror(*guard.session, work);
    } else if (work && field == &Session::outputFunc) st32(work + 16, value);
    else if (work && field == &Session::outputPerFrame) st8(work + 20, value);
    else if (work) st32(work + 24, value);
    ret(c, kOk);
}

void findPoint(Cpu* c, int32_t (*fn)(const uint8_t*, size_t, uint32_t&)) {
    uint32_t offsetOut = 0;
    int32_t status = arg(c, 2) ? fn(arg(c, 0) ? mem::ptr(arg(c, 0)) : nullptr, arg(c, 1), offsetOut) : h264sps::kInvalidParam;
    if (status == h264sps::kOk) st32(arg(c, 2), offsetOut);
    ret(c, static_cast<uint32_t>(status));
}

}

HLE(h264, H264DECMemoryRequirement) {
    uint32_t profile = arg(c, 0), level = arg(c, 1), width = arg(c, 2), height = arg(c, 3);
    if (width < 32 || height < 32 || width > 2800 || height > 1408 || !arg(c, 4) || level >= 52 || (profile != 66 && profile != 77 && profile != 100)) {
        ret(c, static_cast<uint32_t>(h264sps::kInvalidParam));
        return;
    }
    static const uint32_t kLevelSizes[][2] = {
        {0xA, 0x18C << 10}, {0xB, 0x384 << 10}, {0x14, 0x948 << 10}, {0x15, 0x1290 << 10},
        {0x1E, 0x1FA4 << 10}, {0x1F, 0x4650 << 10}, {0x20, 0x1400000}, {0x29, 0x8000 << 10},
        {0x2A, 0x2200000}, {0x32, 0x1AF40 << 10}, {0xFFFFFFFFu, 0x2D000 << 10},
    };
    uint32_t workbufferSize = 0;
    for (const auto& e : kLevelSizes) {
        if (level <= e[0]) {
            workbufferSize = e[1];
            break;
        }
    }
    st32(arg(c, 4), workbufferSize + 0x447);
    ret(c, kOk);
}

HLE(h264, H264DECCheckMemSegmentation) {
    (void)c;
    ret(c, 0);
}

HLE(h264, H264DECFindDecstartpoint) { findPoint(c, h264sps::findDecStartPoint); }

HLE(h264, H264DECGetImageSize) {
    int32_t streamSize = static_cast<int32_t>(arg(c, 1));
    int32_t offset = static_cast<int32_t>(arg(c, 2));
    if (!arg(c, 0) || streamSize < 4 || !arg(c, 3) || !arg(c, 4)) {
        ret(c, static_cast<uint32_t>(h264sps::kInvalidParam));
        return;
    }
    uint32_t width = 0;
    uint32_t height = 0;
    int32_t status = h264sps::getImageSize(mem::ptr(arg(c, 0)), streamSize, offset, width, height);
    if (status == h264sps::kOk) {
        st32(arg(c, 3), width);
        st32(arg(c, 4), height);
    }
    ret(c, static_cast<uint32_t>(status));
}

HLE(h264, H264DECInitParam) {
    uint32_t work = arg(c, 1);
    if (!work) {
        ret(c, 0);
        return;
    }
    SessionPtr fresh = std::make_shared<Session>();
    fresh->work = work;
    SessionGuard oldGuard(acquireRaw(work, false));
    {
        std::lock_guard<std::mutex> lock(g_mutex);
        g_sessions[work] = fresh;
    }
#if defined(__ANDROID__)
    if (oldGuard.session) destroyCodec(*oldGuard.session);
#endif
    std::memset(mem::ptr(work), 0, kGuestCtxSize);
    st8(work + 36, 1);
    SessionGuard guard(fresh);
    writeCtxMirror(*fresh, work);
    ret(c, 0);
}

HLE(h264, H264DECOpen) {
    uint32_t work = arg(c, 0);
    if (!work) {
        ret(c, 0);
        return;
    }
    SessionGuard guard(acquireRaw(work, true));
    Session& s = *guard.session;
    refreshFromGuest(s);
    s.firstBegin = ld8(work + 36) != 0; s.tryingToRecover = ld8(work + 37) != 0;
#if defined(__ANDROID__)
    destroyCodec(s);
#endif
    s.id = g_nextId.fetch_add(1);
    s.opened = true;
    s.pending.clear();
    st32(work + 28, s.id);
    ret(c, 0);
}

HLE(h264, H264DECClose) {
    SessionGuard guard(acquireRaw(arg(c, 0), false));
    if (guard.session) {
        guard.session->opened = false;
        guard.session->pending.clear();
#if defined(__ANDROID__)
        destroyCodec(*guard.session);
#endif
        std::lock_guard<std::mutex> lock(g_mutex);
        g_sessions.erase(arg(c, 0));
    }
    ret(c, 0);
}

HLE(h264, H264DECBegin) {
    SessionGuard guard(acquireRaw(arg(c, 0), false));
    if (guard.session && guard.session->opened) {
        Session& s = *guard.session;
        if (!s.id || ld32(arg(c, 0) + 28) == s.id) s.outputPerFrame = ld8(arg(c, 0) + 20);
        if (!s.firstBegin) s.tryingToRecover = true;
        s.firstBegin = false;
        st8(arg(c, 0) + 36, 0); st8(arg(c, 0) + 37, s.tryingToRecover ? 1 : 0);
    }
    ret(c, 0);
}

HLE(h264, H264DECEnd) {
    SessionGuard guard(acquireRaw(arg(c, 0), false));
    if (guard.session && guard.session->opened) {
        Session& s = *guard.session;
#if defined(__ANDROID__)
        if (s.codec && s.codecStarted) {
            if (queueEos(c, s)) {
                auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(3);
                while (!s.pending.empty() && !s.eosSeen && s.codec && s.codecStarted && std::chrono::steady_clock::now() < deadline) {
                    drainOne(c, s, 100000, true);
                }
            }
            AMediaCodec_stop(s.codec);
            s.codecStarted = false;
            s.fmtValid = false;
            s.eosSeen = false;
        }
#endif
        while (emitBlackFront(c, s, true)) {}
        s.pending.clear();
    }
    ret(c, kOk);
}

HLE(h264, H264DECSetParam_FPTR_OUTPUT) { setParamField(c, &Session::outputFunc, arg(c, 1)); }

HLE(h264, H264DECSetParam_OUTPUT_PER_FRAME) { setParamField(c, &Session::outputPerFrame, arg(c, 1) != 0 ? 1 : 0); }

HLE(h264, H264DECSetParam_USER_MEMORY) { setParamField(c, &Session::userParam, arg(c, 1) ? ld32(arg(c, 1)) : 0); }

HLE(h264, H264DECSetParam) {
    uint32_t work = arg(c, 0);
    SessionGuard guard(acquireRaw(work, false));
    uint32_t paramId = arg(c, 1);
    uint32_t paramValue = arg(c, 2);
    if (!guard.session) {
        if (work && paramId == 0x1) st32(work + 16, paramValue);
        else if (work && paramId == 0x70000001u) st32(work + 24, paramValue);
        else if (work && paramId == 0x20000002u) st8(work + 20, (paramValue && ld8(paramValue)) ? 1 : 0);
        else if (paramId != 0x20000030u) LOG("[h264] H264DECSetParam unsupported id %08X", paramId);
        ret(c, kOk);
        return;
    }
    Session& s = *guard.session;
    refreshFromGuest(s);
    if (paramId == 0x1) {
        s.outputFunc = paramValue;
    } else if (paramId == 0x70000001u) {
        s.userParam = paramValue;
    } else if (paramId == 0x20000002u) {
        s.outputPerFrame = (paramValue && ld8(paramValue)) ? 1 : 0;
    } else if (paramId != 0x20000030u) {
        LOG("[h264] H264DECSetParam unsupported id %08X", paramId);
    }
    writeCtxMirror(s, work);
    ret(c, kOk);
}

HLE(h264, H264DECSetBitstream) {
    uint32_t work = arg(c, 0);
    SessionGuard guard(acquireRaw(work, false));
    if (guard.session) {
        Session& s = *guard.session;
        refreshFromGuest(s);
        s.bitstreamPtr = arg(c, 1);
        s.bitstreamLen = arg(c, 2);
        s.timestamp = c->f[1].ps0;
        writeCtxMirror(s, work);
    } else if (work) {
        st32(work + 0, arg(c, 1));
        st32(work + 4, arg(c, 2));
        stf64(work + 8, c->f[1].ps0);
    }
    ret(c, 0);
}

HLE(h264, H264DECExecute) {
    SessionGuard guard(acquireRaw(arg(c, 0), false));
    if (!guard.session) {
        ret(c, 0);
        return;
    }
    Session& s = *guard.session;
    if (!s.opened) {
        ret(c, 0);
        return;
    }
    refreshFromGuest(s);
    uint32_t imageOutput = arg(c, 1);
    TRACE("[h264] H264DECExecute work=%08X image=%08X len=%u", arg(c, 0), imageOutput, s.bitstreamLen);
    if (s.tryingToRecover) {
        const uint8_t* guestData = s.bitstreamPtr ? mem::ptr(s.bitstreamPtr) : nullptr;
        if (guestData && s.bitstreamLen && h264sps::isIdrSlice(guestData, s.bitstreamLen)) {
            s.tryingToRecover = false;
            st8(arg(c, 0) + 37, 0);
        } else {
            ret(c, kExecRecover);
            return;
        }
    }
    if (!s.bitstreamPtr || !s.bitstreamLen) {
        if (s.outputPerFrame != 0) emitBlackFrame(c, s, imageOutput, s.timestamp);
        ret(c, kExecOk);
        return;
    }
    bool oversize = s.bitstreamLen > kMaxBitstreamCopy;
    std::vector<uint8_t> input;
    const uint8_t* streamData = nullptr;
    size_t streamLen = s.bitstreamLen;
    if (oversize) {
        LOG("[h264] H264DECExecute oversize bitstream %u, emitting black frame", s.bitstreamLen);
        streamData = mem::ptr(s.bitstreamPtr);
    } else {
        input.assign(mem::ptr(s.bitstreamPtr), mem::ptr(s.bitstreamPtr) + s.bitstreamLen);
        streamData = input.data();
        streamLen = input.size();
    }
    noteStream(c, s, streamData, streamLen);
    uint32_t framesToBuffer = s.outputPerFrame == 0 ? 5 : 0;
#if defined(__ANDROID__)
    int64_t ptsUs = ptsFromTimestamp(s.timestamp);
    for (bool again = true; again;) {
        again = false;
        for (const Pending& p : s.pending) if (p.ptsUs == ptsUs) { ptsUs++; again = true; break; }
    }
    uint64_t seq = s.nextSeq++;
    s.pending.push_back(Pending{seq, imageOutput, s.timestamp, ptsUs, s.width, s.height, s.cropLeft, s.cropRight, s.cropTop, s.cropBottom, s.cropEnable});
    syncInFlight(s);
    if (!oversize) {
        if (!ensureCodec(s, streamLen) || !feedInput(c, s, streamData, streamLen, ptsUs)) {
            if (removePending(s, seq)) emitBlackFrame(c, s, imageOutput, s.timestamp);
            ret(c, kExecOk);
            return;
        }
        if (s.pending.size() > framesToBuffer) {
            auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
            while (!s.pending.empty() && s.codec && s.codecStarted && std::chrono::steady_clock::now() < deadline) {
                if (drainOne(c, s, 100000)) break;
            }
            if (s.pending.size() > framesToBuffer) emitBlackFront(c, s);
        }
    } else if (s.pending.size() > framesToBuffer) {
        bool emitted = false;
        auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
        while (!emitted && s.codec && s.codecStarted && std::chrono::steady_clock::now() < deadline) {
            emitted = drainOne(c, s, 100000);
        }
        if (!emitted) emitBlackFront(c, s);
    }
    ret(c, kExecOk);
#else
    s.pending.push_back(Pending{s.nextSeq++, imageOutput, s.timestamp, 0, s.width, s.height, s.cropLeft, s.cropRight, s.cropTop, s.cropBottom, s.cropEnable});
    syncInFlight(s);
    if (s.pending.size() > framesToBuffer) {
        Pending pending = s.pending.front();
        s.pending.pop_front();
        syncInFlight(s);
        emitBlackPending(c, s, pending);
    }
    ret(c, kExecOk);
#endif
}

HLE(h264, H264DECCheckDecunitLength) {
    uint32_t data = arg(c, 1);
    uint32_t maxLength = arg(c, 2);
    uint32_t offset = arg(c, 3);
    if (!data || offset >= maxLength || maxLength < 4) {
        ret(c, static_cast<uint32_t>(h264sps::kInvalidParam));
        return;
    }
    uint32_t unitLength = 0;
    int32_t status = h264sps::checkDecUnitLength(mem::ptr(data + offset), maxLength - offset, unitLength);
    if (status == h264sps::kOk && arg(c, 4)) st32(arg(c, 4), unitLength);
    ret(c, static_cast<uint32_t>(status));
}
