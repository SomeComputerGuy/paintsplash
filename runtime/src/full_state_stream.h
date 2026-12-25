// SPDX-License-Identifier: MPL-2.0
#pragma once
#include "full_state_header.h"
#include <algorithm>
#include <array>
#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <sys/stat.h>
#include <thread>
#include <unistd.h>
#include <vector>
#include <zstd.h>
namespace ss {
inline constexpr uint32_t kStreamVersion = 5;
inline constexpr uint32_t kStreamBlock = 65536;
inline constexpr uint64_t kMaxStateBytes = 2ull << 30;
inline bool full_state_version_supported(uint32_t version) {
    return version == kStreamVersion;
}
template <class F> void on_cores(F&& work) {
    std::vector<std::thread> pool;
    for (unsigned t = std::clamp(std::thread::hardware_concurrency(), 1u, 8u); t > 1; t--) pool.emplace_back(std::ref(work));
    work();
    for (std::thread& t : pool) t.join();
}
inline constexpr uint32_t kBlockRun = 16;
struct Piece { const void* data; size_t size; };
inline bool write_full_state(FILE* file, FullStateHeader h, const std::vector<Piece>& pieces) {
    std::vector<uint64_t> starts;
    uint64_t total = 0;
    for (const Piece& p : pieces) {
        starts.push_back(total);
        total += p.size;
    }
    if (!total || total > kMaxStateBytes) return false;
    h.version = kStreamVersion;
    h.header_size = sizeof h;
    h.raw_size = total;
    h.blocks = uint32_t((total + kStreamBlock - 1) / kStreamBlock);
    if (fwrite(&h, sizeof h, 1, file) != 1) return false;
    std::atomic<uint32_t> next{0};
    std::mutex mutex;
    std::condition_variable turn;
    uint32_t written = 0;
    bool good = true;
    auto work = [&] {
        std::unique_ptr<ZSTD_CCtx, decltype(&ZSTD_freeCCtx)> codec{ZSTD_createCCtx(), ZSTD_freeCCtx};
        const bool ready = codec && !ZSTD_isError(ZSTD_CCtx_setParameter(codec.get(), ZSTD_c_compressionLevel, 1)) &&
                           !ZSTD_isError(ZSTD_CCtx_setParameter(codec.get(), ZSTD_c_checksumFlag, 1));
        const size_t bound = ZSTD_compressBound(kStreamBlock);
        std::vector<uint8_t> raw(kStreamBlock), out(kBlockRun * (8 + bound));
        for (uint32_t from; (from = next.fetch_add(kBlockRun)) < h.blocks;) {
            const uint32_t to = std::min(from + kBlockRun, h.blocks);
            size_t used = 0;
            bool ok = ready;
            for (uint32_t b = from; ok && b < to; b++) {
                const uint64_t at = uint64_t(b) * kStreamBlock;
                const size_t size = size_t(std::min<uint64_t>(kStreamBlock, total - at));
                size_t i = size_t(std::upper_bound(starts.begin(), starts.end(), at) - starts.begin()) - 1;
                for (size_t have = 0; have < size; i++) {
                    const size_t skip = size_t(at + have - starts[i]), n = std::min(size - have, pieces[i].size - skip);
                    if (n) memcpy(raw.data() + have, static_cast<const uint8_t*>(pieces[i].data) + skip, n);
                    have += n;
                }
                const size_t n = ZSTD_compress2(codec.get(), out.data() + used + 8, bound, raw.data(), size);
                if (ZSTD_isError(n)) { ok = false; break; }
                const uint32_t record[2] = {uint32_t(size), uint32_t(n)};
                memcpy(out.data() + used, record, 8);
                used += 8 + n;
            }
            std::unique_lock<std::mutex> lk(mutex);
            turn.wait(lk, [&] { return written == from || !good; });
            good = good && ok && fwrite(out.data(), 1, used, file) == used;
            written = to;
            turn.notify_all();
            if (!good) return;
        }
    };
    on_cores(work);
    return good;
}
inline bool decode_block(const uint8_t* encoded, size_t n, uint8_t* raw, size_t size) {
    return n >= 5 && (encoded[4] & 0x3f) == 0x24 && ZSTD_getFrameContentSize(encoded, n) == size &&
           ZSTD_findFrameCompressedSize(encoded, n) == n && ZSTD_decompress(raw, size, encoded, n) == size;
}
class FullStateBlockReader {
    FILE* file;
    const FullStateHeader& header;
    std::array<uint8_t,kStreamBlock> raw{};
    std::vector<uint8_t> encoded;
    size_t pos=0;
    uint64_t total=0;
    uint32_t block=0;
    bool bad=false;
    std::vector<uint64_t> starts;
    bool next() {
        auto fail = [&] { bad = true; return false; };
        if (block>=header.blocks || total>=header.raw_size) return fail();
        uint32_t record[2]{};
        if (fread(record,sizeof record,1,file)!=1) return fail();
        const uint64_t rawLen=std::min<uint64_t>(kStreamBlock,header.raw_size-total);
        if (record[0]!=rawLen || !record[1] || record[1]>ZSTD_compressBound(size_t(rawLen))) return fail();
        encoded.resize(record[1]);
        if (fread(encoded.data(),1,record[1],file)!=record[1]) return fail();
        if (!decode_block(encoded.data(),record[1],raw.data(),size_t(rawLen))) return fail();
        starts.push_back(starts.back()+8+record[1]);
        pos=0;
        total+=rawLen;
        ++block;
        return true;
    }
public:
    FullStateBlockReader(FILE* f,const FullStateHeader& h):file(f),header(h),starts{h.header_size} {}
    const std::vector<uint64_t>& block_starts() const { return starts; }
    uint64_t at() const { return total-rawLenCurrent()+pos; }
    bool read(void* out,size_t size) {
        auto* dst=static_cast<uint8_t*>(out);
        while(size) {
            if (pos>=rawLenCurrent() && !next()) return false;
            const size_t current=rawLenCurrent();
            const size_t n=std::min(size,current-pos);
            if (dst) { memcpy(dst,raw.data()+pos,n); dst+=n; }
            pos+=n; size-=n;
        }
        return true;
    }
    bool finish(std::string& why) {
        if (bad || block!=header.blocks || total!=header.raw_size || pos!=rawLenCurrent()) { why="invalid state size"; return false; }
        if (fgetc(file)!=EOF || ferror(file)) { why="unexpected state data"; return false; }
        return true;
    }
private:
    size_t rawLenCurrent() const {
        if (!block) return 0;
        const uint64_t prev=uint64_t(block-1)*kStreamBlock;
        return size_t(std::min<uint64_t>(kStreamBlock,header.raw_size-prev));
    }
};
inline bool check_full_state_size(FILE* file,const FullStateHeader& h,std::string& why) {
    if (!h.raw_size || h.raw_size>kMaxStateBytes || h.blocks!=(h.raw_size+kStreamBlock-1)/kStreamBlock) { why="invalid state size"; return false; }
    const auto start=ftell(file);
    if (start<0 || fseek(file,0,SEEK_END)!=0) { why="cannot inspect state"; return false; }
    const auto end=ftell(file);
    if (end<start || uint64_t(end-start)<uint64_t(h.blocks)*8 || fseek(file,start,SEEK_SET)!=0) { why="file is truncated"; return false; }
    return true;
}
class FullStateFile {
    FILE* file;
    struct stat opened{};
    bool known;
    std::vector<uint64_t> starts;
    uint64_t raw_size = 0;
    std::vector<uint8_t> kept, encoded;
    uint64_t kept_at = ~0ull;
public:
    explicit FullStateFile(FILE* f) : file(f), known(fstat(fileno(f), &opened) == 0) {}
    ~FullStateFile() { fclose(file); }
    FullStateFile(const FullStateFile&) = delete;
    FullStateFile& operator=(const FullStateFile&) = delete;
    void checked(const FullStateHeader& h, const std::vector<uint64_t>& block_starts) {
        raw_size = h.raw_size;
        starts = block_starts;
    }
    uint64_t bytes() const { return starts.back(); }
    bool unchanged() const {
        struct stat now{};
        return known && fstat(fileno(file), &now) == 0 && now.st_size == opened.st_size && now.st_mtime == opened.st_mtime;
    }
    template <class F> bool blocks(uint32_t from, uint32_t to, std::vector<uint8_t>& in, std::vector<uint8_t>& raw, F&& use) const {
        in.resize(size_t(starts[to] - starts[from]));
        raw.resize(kStreamBlock);
        for (size_t have = 0; have < in.size();) {
            const auto n = pread(fileno(file), in.data() + have, in.size() - have, off_t(starts[from] + have));
            if (n <= 0) return false;
            have += size_t(n);
        }
        for (uint32_t b = from; b < to; b++) {
            const uint64_t at = uint64_t(b) * kStreamBlock;
            const size_t size = size_t(std::min<uint64_t>(kStreamBlock, raw_size - at));
            const uint8_t* record = in.data() + (starts[b] - starts[from]);
            if (!decode_block(record + 8, size_t(starts[b + 1] - starts[b] - 8), raw.data(), size)) return false;
            use(at, raw.data(), size);
        }
        return true;
    }
    bool read(uint64_t at, void* out, size_t size) {
        auto* dst = static_cast<uint8_t*>(out);
        if (at > raw_size || size > raw_size - at) return false;
        while (size) {
            const uint64_t block = at / kStreamBlock * kStreamBlock;
            if (kept_at != block) {
                kept_at = ~0ull;
                const uint32_t b = uint32_t(at / kStreamBlock);
                if (!blocks(b, b + 1, encoded, kept, [](uint64_t, const uint8_t*, size_t) {})) return false;
                kept_at = block;
            }
            const size_t n = size_t(std::min<uint64_t>(size, block + kStreamBlock - at));
            memcpy(dst, kept.data() + (at - block), n);
            dst += n;
            at += n;
            size -= n;
        }
        return true;
    }
};
}
