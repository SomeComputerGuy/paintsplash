// SPDX-License-Identifier: MPL-2.0
#pragma once
#include "full_state_header.h"
#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <memory>
#include <string>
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
class FullStateStreamWriter {
    FILE* file;
    FullStateHeader header;
    std::array<uint8_t,kStreamBlock> raw{};
    std::vector<uint8_t> compressed;
    std::unique_ptr<ZSTD_CCtx,decltype(&ZSTD_freeCCtx)> codec{ZSTD_createCCtx(), ZSTD_freeCCtx};
    size_t used=0;
    bool good=true;
    bool flush() {
        if (!used || !good) return good;
        const auto n=ZSTD_compress2(codec.get(),compressed.data(),compressed.size(),raw.data(),used);
        if (ZSTD_isError(n)) return good=false;
        const uint32_t record[2]={uint32_t(used),uint32_t(n)};
        good=fwrite(record,sizeof record,1,file)==1 && fwrite(compressed.data(),1,n,file)==n;
        header.raw_size+=used; ++header.blocks; used=0;
        return good;
    }
public:
    FullStateStreamWriter(FILE* f,const FullStateHeader& h):file(f),header(h),compressed(ZSTD_compressBound(kStreamBlock)) {
        header.version=kStreamVersion; header.header_size=sizeof header; header.raw_size=0;header.blocks=0;
        good=codec && !ZSTD_isError(ZSTD_CCtx_setParameter(codec.get(),ZSTD_c_compressionLevel,1)) &&
             !ZSTD_isError(ZSTD_CCtx_setParameter(codec.get(),ZSTD_c_checksumFlag,1)) &&
             fwrite(&header,sizeof header,1,file)==1;
    }
    bool bytes(const void* data,size_t size) {
        if (!good || uint64_t(size)+header.raw_size+used>kMaxStateBytes) return good=false;
        auto* p=static_cast<const uint8_t*>(data);
        while(size) {
            const size_t n=std::min(size,raw.size()-used);
            memcpy(raw.data()+used,p,n);used+=n;p+=n;size-=n;
            if (used==raw.size() && !flush())return false;
        }
        return true;
    }
    bool finish() {
        return flush() && good && fseek(file,0,SEEK_SET)==0 && fwrite(&header,sizeof header,1,file)==1 && fflush(file)==0 && fsync(fileno(file))==0;
    }
};
class FullStateBlockReader {
    FILE* file;
    const FullStateHeader& header;
    std::array<uint8_t,kStreamBlock> raw{};
    std::vector<uint8_t> encoded;
    size_t pos=0;
    uint64_t total=0;
    uint32_t block=0;
    bool bad=false;
    bool next() {
        auto fail = [&] { bad = true; return false; };
        if (block>=header.blocks || total>=header.raw_size) return fail();
        uint32_t record[2]{};
        if (fread(record,sizeof record,1,file)!=1) return fail();
        const uint64_t rawLen=std::min<uint64_t>(kStreamBlock,header.raw_size-total);
        if (record[0]!=rawLen || !record[1] || record[1]>ZSTD_compressBound(size_t(rawLen))) return fail();
        encoded.resize(record[1]);
        if (fread(encoded.data(),1,record[1],file)!=record[1]) return fail();
        const size_t n=record[1];
        if (n<5 || (encoded[4]&0x3f)!=0x24 ||
            ZSTD_getFrameContentSize(encoded.data(),n)!=rawLen ||
            ZSTD_findFrameCompressedSize(encoded.data(),n)!=n) return fail();
        const auto decoded=ZSTD_decompress(raw.data(),size_t(rawLen),encoded.data(),n);
        if (ZSTD_isError(decoded) || decoded!=rawLen) return fail();
        pos=0;
        total+=rawLen;
        ++block;
        return true;
    }
public:
    FullStateBlockReader(FILE* f,const FullStateHeader& h):file(f),header(h) {}
    bool read(void* out,size_t size) {
        auto* dst=static_cast<uint8_t*>(out);
        while(size) {
            if (pos>=rawLenCurrent() && !next()) return false;
            const size_t current=rawLenCurrent();
            const size_t n=std::min(size,current-pos);
            memcpy(dst,raw.data()+pos,n); dst+=n;
            pos+=n; size-=n;
        }
        return true;
    }
    bool finish(std::string& why) {
        if (bad || block!=header.blocks || total!=header.raw_size || pos!=rawLenCurrent()) { why="invalid state size"; return false; }
        if (fgetc(file)!=EOF || ferror(file)) { why="unexpected state data"; return false; }
        return true;
    }
    bool failed() const { return bad; }
private:
    size_t rawLenCurrent() const {
        if (!block) return 0;
        const uint64_t prev=uint64_t(block-1)*kStreamBlock;
        return size_t(std::min<uint64_t>(kStreamBlock,header.raw_size-prev));
    }
};
inline bool validate_full_state_stream(FILE* file,const FullStateHeader& h,std::string& why) {
    if (!full_state_version_supported(h.version)) { why="saved by another version"; return false; }
    if (!h.raw_size || h.raw_size>kMaxStateBytes || h.blocks!=(h.raw_size+kStreamBlock-1)/kStreamBlock) { why="invalid state size"; return false; }
    const auto start=ftell(file);
    if (start<0 || fseek(file,0,SEEK_END)!=0) { why="cannot inspect state"; return false; }
    const auto end=ftell(file);
    if (end<start || uint64_t(end-start)<uint64_t(h.blocks)*8 || fseek(file,start,SEEK_SET)!=0) { why="file is truncated"; return false; }
    FullStateBlockReader reader(file,h);
    std::array<uint8_t,kStreamBlock> scratch;
    uint64_t left=h.raw_size;
    while (left) {
        const size_t n=size_t(std::min<uint64_t>(kStreamBlock,left));
        if (!reader.read(scratch.data(),n)) { why=reader.failed()?"file is corrupt":"file is truncated"; return false; }
        left-=n;
    }
    return reader.finish(why);
}
}
