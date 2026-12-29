#include "../mem_writes.h"
#include "../runtime.h"

#include <memory>
#include <mutex>
#include <unordered_map>

#include "LzmaDec.h"
#include "Lzma2Dec.h"

namespace {

constexpr uint32_t kOffPropLc = 0, kOffPropLp = 4, kOffPropPb = 8, kOffPropDicSize = 12;
constexpr uint32_t kOffProbs = 16, kOffDic = 20, kOffBuf = 24, kOffRange = 28, kOffCode = 32, kOffDicPos = 36;
constexpr uint32_t kOffDicBufSize = 40, kOffProcessedPos = 44, kOffCheckDicSize = 48, kOffState = 52, kOffReps = 56;
constexpr uint32_t kOffRemainLen = 72, kOffNeedFlush = 76, kOffNeedInitState = 80, kOffNumProbs = 84, kOffTempBufSize = 88;
constexpr uint32_t kOffTempBuf = 92, k2OffPackSize = 112, k2OffUnpackSize = 116, k2OffState = 120;
constexpr uint32_t k2OffControl = 124, k2OffNeedInitDic = 128, k2OffNeedInitState = 132, k2OffNeedInitProp = 136;

struct LzmaSlot {
    CLzmaDec dec{};
    CLzma2Dec dec2{};
    std::recursive_mutex mu;
};

std::unordered_map<uint32_t, std::shared_ptr<LzmaSlot>> g_slots;
std::recursive_mutex g_mu;
thread_local Cpu* t_alloc_cpu = nullptr;
thread_local uint32_t t_alloc_ea = 0;

bool valid_guest_range(uint32_t ea, uint64_t bytes) {
    return bytes <= 0x100000000ull && (uint64_t)ea <= 0x100000000ull - bytes;
}

uint32_t ptr_guest_ea(const void* p) {
    uintptr_t v = (uintptr_t)p, base = (uintptr_t)PPC_MEM_BASE;
    return p && v >= base && v < base + (uintptr_t)0x100000000ull ? mem::guest(p) : 0;
}

uint32_t buf_guest_ea(const CLzmaDec& dec, uint32_t ea) {
    const Byte* tb = dec.tempBuf;
    const Byte* b = dec.buf;
    if (b >= tb && b <= tb + LZMA_REQUIRED_INPUT_MAX) return ea + kOffTempBuf + (uint32_t)(b - tb);
    return ptr_guest_ea(b);
}

void sync_to_guest(const CLzmaDec& dec, uint32_t ea) {
    st32(ea + kOffPropLc, dec.prop.lc); st32(ea + kOffPropLp, dec.prop.lp);
    st32(ea + kOffPropPb, dec.prop.pb); st32(ea + kOffPropDicSize, dec.prop.dicSize);
    st32(ea + kOffProbs, ptr_guest_ea(dec.probs)); st32(ea + kOffDic, ptr_guest_ea(dec.dic));
    st32(ea + kOffBuf, buf_guest_ea(dec, ea)); st32(ea + kOffRange, dec.range);
    st32(ea + kOffCode, dec.code); st32(ea + kOffDicPos, (uint32_t)dec.dicPos);
    st32(ea + kOffDicBufSize, (uint32_t)dec.dicBufSize); st32(ea + kOffProcessedPos, dec.processedPos);
    st32(ea + kOffCheckDicSize, dec.checkDicSize); st32(ea + kOffState, dec.state);
    for (int i = 0; i < 4; i++) st32(ea + kOffReps + 4 * i, dec.reps[i]); st32(ea + kOffRemainLen, dec.remainLen); st32(ea + kOffNeedFlush, (uint32_t)dec.needFlush);
    st32(ea + kOffNeedInitState, (uint32_t)dec.needInitState); st32(ea + kOffNumProbs, dec.numProbs);
    st32(ea + kOffTempBufSize, dec.tempBufSize);
    memcpy(mem::ptr(ea + kOffTempBuf), dec.tempBuf, LZMA_REQUIRED_INPUT_MAX);
}

void sync_dic_from_guest(CLzmaDec& dec, uint32_t ea) {
    uint32_t probs_ea = ld32(ea + kOffProbs);
    dec.probs = probs_ea ? (CLzmaProb*)mem::ptr(probs_ea) : nullptr;
    uint32_t dic_ea = ld32(ea + kOffDic);
    dec.dic = dic_ea ? mem::ptr(dic_ea) : nullptr;
    dec.dicPos = ld32(ea + kOffDicPos); dec.dicBufSize = ld32(ea + kOffDicBufSize);
    uint32_t buf_ea = ld32(ea + kOffBuf);
    if (buf_ea >= ea + kOffTempBuf && buf_ea < ea + kOffTempBuf + LZMA_REQUIRED_INPUT_MAX)
        dec.buf = dec.tempBuf + (buf_ea - (ea + kOffTempBuf));
    else
        dec.buf = buf_ea ? mem::ptr(buf_ea) : nullptr;
}

void sync_all_from_guest(CLzmaDec& dec, uint32_t ea) {
    dec.prop.lc = ld32(ea + kOffPropLc); dec.prop.lp = ld32(ea + kOffPropLp);
    dec.prop.pb = ld32(ea + kOffPropPb); dec.prop.dicSize = ld32(ea + kOffPropDicSize);
    dec.range = ld32(ea + kOffRange); dec.code = ld32(ea + kOffCode);
    dec.processedPos = ld32(ea + kOffProcessedPos); dec.checkDicSize = ld32(ea + kOffCheckDicSize);
    dec.state = ld32(ea + kOffState);
    for (int i = 0; i < 4; i++) dec.reps[i] = ld32(ea + kOffReps + 4 * i);
    dec.remainLen = ld32(ea + kOffRemainLen); dec.needFlush = (int)ld32(ea + kOffNeedFlush);
    dec.needInitState = (int)ld32(ea + kOffNeedInitState); dec.numProbs = ld32(ea + kOffNumProbs);
    dec.tempBufSize = ld32(ea + kOffTempBufSize);
    memcpy(dec.tempBuf, mem::ptr(ea + kOffTempBuf), LZMA_REQUIRED_INPUT_MAX);
    sync_dic_from_guest(dec, ea);
}

std::shared_ptr<LzmaSlot> slot_state(uint32_t ea) {
    auto it = g_slots.find(ea);
    if (it != g_slots.end()) return it->second;
    auto s = std::make_shared<LzmaSlot>();
    g_slots[ea] = s;
    return s;
}

void sync2_extra_to_guest(const CLzma2Dec& dec, uint32_t ea) {
    st32(ea + k2OffPackSize, dec.packSize); st32(ea + k2OffUnpackSize, dec.unpackSize);
    st32(ea + k2OffState, (uint32_t)dec.state); st8(ea + k2OffControl, dec.control);
    st32(ea + k2OffNeedInitDic, (uint32_t)dec.needInitDic); st32(ea + k2OffNeedInitState, (uint32_t)dec.needInitState);
    st32(ea + k2OffNeedInitProp, (uint32_t)dec.needInitProp);
}

void sync2_extra_from_guest(CLzma2Dec& dec, uint32_t ea) {
    dec.packSize = ld32(ea + k2OffPackSize); dec.unpackSize = ld32(ea + k2OffUnpackSize);
    dec.state = (int)ld32(ea + k2OffState); dec.control = ld8(ea + k2OffControl);
    dec.needInitDic = (Bool)ld32(ea + k2OffNeedInitDic); dec.needInitState = (Bool)ld32(ea + k2OffNeedInitState);
    dec.needInitProp = (Bool)ld32(ea + k2OffNeedInitProp);
}

void* shim_alloc(void* p, size_t size) {
    (void)p;
    if (!t_alloc_cpu || !t_alloc_ea) return nullptr;
    uint32_t fn = ld32(t_alloc_ea);
    if (!fn) return nullptr;
    uint32_t r = guest_call(t_alloc_cpu, fn, {t_alloc_ea, (uint32_t)size});
    return r ? (void*)mem::ptr(r) : nullptr;
}

void shim_free(void* p, void* address) {
    (void)p;
    if (!t_alloc_cpu || !t_alloc_ea) return;
    uint32_t fn = ld32(t_alloc_ea + 4);
    if (!fn) return;
    uint32_t a = address ? ptr_guest_ea(address) : 0;
    guest_call(t_alloc_cpu, fn, {t_alloc_ea, a});
}

ISzAlloc g_host_alloc{shim_alloc, shim_free};

struct AllocGuard {
    Cpu* prev_cpu;
    uint32_t prev_ea;
    AllocGuard(Cpu* c, uint32_t ea) : prev_cpu(t_alloc_cpu), prev_ea(t_alloc_ea) {
        t_alloc_cpu = c;
        t_alloc_ea = ea;
    }
    ~AllocGuard() {
        t_alloc_cpu = prev_cpu;
        t_alloc_ea = prev_ea;
    }
};

}

HLE(lzma920, LzmaDec_Init) {
    uint32_t ea = arg(c, 0);
    if (!ea) return;
    std::shared_ptr<LzmaSlot> s;
    {
        std::lock_guard<std::recursive_mutex> lk(g_mu);
        s = slot_state(ea);
    }
    std::lock_guard<std::recursive_mutex> dlk(s->mu);
    sync_all_from_guest(s->dec, ea);
    LzmaDec_Init(&s->dec);
    sync_to_guest(s->dec, ea);
}

HLE(lzma920, LzmaDec_AllocateProbs) {
    uint32_t ea = arg(c, 0), props = arg(c, 1), props_size = arg(c, 2), alloc_ea = arg(c, 3);
    if (!ea || !props || !valid_guest_range(props, props_size)) {
        ret(c, (uint32_t)SZ_ERROR_PARAM);
        return;
    }
    std::shared_ptr<LzmaSlot> s;
    {
        std::lock_guard<std::recursive_mutex> lk(g_mu);
        s = slot_state(ea);
    }
    std::lock_guard<std::recursive_mutex> dlk(s->mu);
    sync_all_from_guest(s->dec, ea);
    SRes r;
    {
        AllocGuard guard(c, alloc_ea);
        r = LzmaDec_AllocateProbs(&s->dec, mem::ptr(props), props_size, &g_host_alloc);
    }
    sync_to_guest(s->dec, ea);
    ret(c, (uint32_t)r);
}

HLE(lzma920, LzmaDec_FreeProbs) {
    uint32_t ea = arg(c, 0), alloc_ea = arg(c, 1);
    if (!ea) return;
    std::shared_ptr<LzmaSlot> s;
    {
        std::lock_guard<std::recursive_mutex> lk(g_mu);
        s = slot_state(ea);
    }
    std::lock_guard<std::recursive_mutex> dlk(s->mu);
    sync_all_from_guest(s->dec, ea);
    {
        AllocGuard guard(c, alloc_ea);
        LzmaDec_FreeProbs(&s->dec, &g_host_alloc);
    }
    sync_to_guest(s->dec, ea);
    std::lock_guard<std::recursive_mutex> lk(g_mu);
    auto it = g_slots.find(ea);
    if (it != g_slots.end() && it->second.get() == s.get() && s.use_count() == 2) g_slots.erase(it);
}

HLE(lzma920, LzmaDec_DecodeToDic) {
    uint32_t ea = arg(c, 0), dic_limit = arg(c, 1), src = arg(c, 2), src_len_ptr = arg(c, 3);
    uint32_t finish_mode = arg(c, 4), status_ptr = arg(c, 5);
    if (!ea || !src_len_ptr) {
        ret(c, (uint32_t)SZ_ERROR_PARAM);
        return;
    }
    std::shared_ptr<LzmaSlot> s;
    {
        std::lock_guard<std::recursive_mutex> lk(g_mu);
        s = slot_state(ea);
    }
    SizeT src_len = ld32(src_len_ptr);
    if (src && !valid_guest_range(src, src_len)) {
        ret(c, (uint32_t)SZ_ERROR_PARAM);
        return;
    }
    ELzmaStatus status = LZMA_STATUS_NOT_SPECIFIED;
    SRes r = SZ_ERROR_PARAM;
    bool hasProbs = false;
    {
        BlockingScope b;
        std::lock_guard<std::recursive_mutex> dlk(s->mu);
        sync_all_from_guest(s->dec, ea);
        uint32_t dic_ea = ld32(ea + kOffDic);
        uint32_t dic_buf_size = ld32(ea + kOffDicBufSize);
        bool dic_ok = !dic_ea || (dic_limit <= dic_buf_size && s->dec.dicPos <= dic_limit &&
                                  valid_guest_range(dic_ea, dic_buf_size));
        hasProbs = s->dec.probs != nullptr && dic_ok;
        if (hasProbs) {
            size_t prev = s->dec.dicPos;
            r = LzmaDec_DecodeToDic(&s->dec, dic_limit, src ? mem::ptr(src) : nullptr, &src_len,
                                    (ELzmaFinishMode)finish_mode, &status);
            const size_t base = prev == s->dec.dicBufSize ? 0 : prev;
            if (dic_ea && s->dec.dicPos > base) memw::mark(dic_ea + (uint32_t)base, (uint32_t)(s->dec.dicPos - base));
            sync_to_guest(s->dec, ea);
        }
    }
    if (!hasProbs) {
        if (status_ptr) st32(status_ptr, (uint32_t)LZMA_STATUS_NOT_SPECIFIED);
        ret(c, (uint32_t)SZ_ERROR_PARAM);
        return;
    }
    st32(src_len_ptr, (uint32_t)src_len);
    if (status_ptr) st32(status_ptr, (uint32_t)status);
    ret(c, (uint32_t)r);
}

HLE(lzma920, Lzma2Dec_Init) {
    uint32_t ea = arg(c, 0);
    if (!ea) return;
    std::shared_ptr<LzmaSlot> s;
    {
        std::lock_guard<std::recursive_mutex> lk(g_mu);
        s = slot_state(ea);
    }
    std::lock_guard<std::recursive_mutex> dlk(s->mu);
    sync_all_from_guest(s->dec2.decoder, ea);
    sync2_extra_from_guest(s->dec2, ea);
    Lzma2Dec_Init(&s->dec2);
    sync_to_guest(s->dec2.decoder, ea);
    sync2_extra_to_guest(s->dec2, ea);
}

HLE(lzma920, Lzma2Dec_AllocateProbs) {
    uint32_t ea = arg(c, 0), prop = arg(c, 1), alloc_ea = arg(c, 2);
    if (!ea) {
        ret(c, (uint32_t)SZ_ERROR_PARAM);
        return;
    }
    std::shared_ptr<LzmaSlot> s;
    {
        std::lock_guard<std::recursive_mutex> lk(g_mu);
        s = slot_state(ea);
    }
    std::lock_guard<std::recursive_mutex> dlk(s->mu);
    sync_all_from_guest(s->dec2.decoder, ea);
    sync2_extra_from_guest(s->dec2, ea);
    SRes r;
    {
        AllocGuard guard(c, alloc_ea);
        r = Lzma2Dec_AllocateProbs(&s->dec2, (Byte)prop, &g_host_alloc);
    }
    sync_to_guest(s->dec2.decoder, ea);
    sync2_extra_to_guest(s->dec2, ea);
    ret(c, (uint32_t)r);
}

HLE(lzma920, Lzma2Dec_DecodeToDic) {
    uint32_t ea = arg(c, 0), dic_limit = arg(c, 1), src = arg(c, 2), src_len_ptr = arg(c, 3);
    uint32_t finish_mode = arg(c, 4), status_ptr = arg(c, 5);
    if (!ea || !src_len_ptr) {
        ret(c, (uint32_t)SZ_ERROR_PARAM);
        return;
    }
    std::shared_ptr<LzmaSlot> s;
    {
        std::lock_guard<std::recursive_mutex> lk(g_mu);
        s = slot_state(ea);
    }
    SizeT src_len = ld32(src_len_ptr);
    if (src && !valid_guest_range(src, src_len)) {
        ret(c, (uint32_t)SZ_ERROR_PARAM);
        return;
    }
    ELzmaStatus status = LZMA_STATUS_NOT_SPECIFIED;
    SRes r = SZ_ERROR_PARAM;
    bool hasProbs = false;
    {
        BlockingScope b;
        std::lock_guard<std::recursive_mutex> dlk(s->mu);
        sync_all_from_guest(s->dec2.decoder, ea);
        sync2_extra_from_guest(s->dec2, ea);
        uint32_t dic_ea = ld32(ea + kOffDic);
        uint32_t dic_buf_size = ld32(ea + kOffDicBufSize);
        bool dic_ok = !dic_ea || (dic_limit <= dic_buf_size && s->dec2.decoder.dicPos <= dic_limit &&
                                  valid_guest_range(dic_ea, dic_buf_size));
        hasProbs = s->dec2.decoder.probs != nullptr && dic_ok;
        if (hasProbs) {
            size_t prev = s->dec2.decoder.dicPos;
            r = Lzma2Dec_DecodeToDic(&s->dec2, dic_limit, src ? mem::ptr(src) : nullptr, &src_len,
                                     (ELzmaFinishMode)finish_mode, &status);
            const size_t base = prev == s->dec2.decoder.dicBufSize ? 0 : prev;
            if (dic_ea && s->dec2.decoder.dicPos > base)
                memw::mark(dic_ea + (uint32_t)base, (uint32_t)(s->dec2.decoder.dicPos - base));
            sync_to_guest(s->dec2.decoder, ea);
            sync2_extra_to_guest(s->dec2, ea);
        }
    }
    if (!hasProbs) {
        if (status_ptr) st32(status_ptr, (uint32_t)LZMA_STATUS_NOT_SPECIFIED);
        ret(c, (uint32_t)SZ_ERROR_PARAM);
        return;
    }
    st32(src_len_ptr, (uint32_t)src_len);
    if (status_ptr) st32(status_ptr, (uint32_t)status);
    ret(c, (uint32_t)r);
}
