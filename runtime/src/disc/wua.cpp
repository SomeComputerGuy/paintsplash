// Cemu .wua archive reader and extractor (see wua.h).
#include "wua.h"

#include <fcntl.h>
#include <sys/stat.h>
#ifdef __linux__
#include <sys/syscall.h>
#endif
#include <unistd.h>

#include <algorithm>
#include <cerrno>
#include <chrono>
#include <cstring>
#include <future>
#include <memory>
#include <mutex>
#include <thread>
#include <unordered_set>

#include "zstd.h"

#include "../on_thread.h"
#include "../sha256.h"

namespace disc {
namespace {

constexpr uint64_t kBlock = 0x10000;  // uncompressed bytes per data block
constexpr uint32_t kBlocksPerRecord = 16, kRecordSize = 8 + 2 * kBlocksPerRecord;
constexpr uint32_t kFooterSize = 0x90, kMagic = 0x169F52D6, kVersion = 0x61BF3A01;
constexpr uint32_t kMostNames = 64u << 20;  // bytes, of all paths together
constexpr uint64_t kChunk = 4u << 20;
constexpr uint64_t kDropStride = 64u << 20;
constexpr uint64_t kPage = 4096;
constexpr uint64_t kSomeBytes = 128u << 20;
#ifdef __ANDROID__
constexpr double kReadBytesPerSecond = 40.0 * (1 << 20);
#endif
constexpr uint64_t kCheckpointStride = 512u << 20;

struct Checkpoint {
    uint64_t version, archiveSize;
    uint8_t archiveHash[32];
    uint64_t pos, nextBlock, nextFile, shaLen;
    uint32_t shaState[8];
    uint8_t shaBuffer[64];
};
constexpr uint64_t kCheckpointVersion = 1;

bool write_checkpoint(const std::string& path, const Checkpoint& c) {
    const std::string part = path + ".part";
    FILE* f = fopen(part.c_str(), "wb");
    if (!f) return false;
    bool ok = fwrite(&c, sizeof c, 1, f) == 1 && fflush(f) == 0 && fsync(fileno(f)) == 0;
    ok = fclose(f) == 0 && ok;
    return ok && rename(part.c_str(), path.c_str()) == 0;
}

bool read_checkpoint(const std::string& path, Checkpoint& c) {
    FILE* f = path.empty() ? nullptr : fopen(path.c_str(), "rb");
    if (!f) return false;
    const bool ok = fread(&c, sizeof c, 1, f) == 1;
    fclose(f);
    return ok;
}

uint64_t be64(const uint8_t* p) {
    uint64_t v = 0;
    for (int i = 0; i < 8; i++) v = v << 8 | p[i];
    return v;
}
uint32_t be32(const uint8_t* p) { return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3]; }
uint16_t be16(const uint8_t* p) { return (uint16_t)(p[0] << 8 | p[1]); }

bool mkdirs(const std::string& path, std::vector<std::string>& made) {
    for (size_t i = 1; i <= path.size(); i++)
        if (i == path.size() || path[i] == '/') {
            std::string d = path.substr(0, i);
            if (mkdir(d.c_str(), 0755) == 0) made.push_back(d);
            else if (errno != EEXIST) return false;
        }
    return true;
}

void pace(size_t n) {
#ifdef __ANDROID__
    using clock = std::chrono::steady_clock;
    static std::mutex mu;
    static clock::time_point next;
    clock::time_point start;
    {
        std::lock_guard<std::mutex> lk(mu);
        start = std::max(next, clock::now());
        next = start + std::chrono::duration_cast<clock::duration>(std::chrono::duration<double>(n / kReadBytesPerSecond));
    }
    std::this_thread::sleep_until(start);
#endif
}

void drop_cache(int fd, uint64_t offset, uint64_t size, bool written) {
    if (size == 0) return;
#ifdef _WIN32
    if (written) fsync_later(fd);
#elif defined(__linux__)
    if (written) syscall(SYS_sync_file_range, fd, (off_t)offset, (off_t)size, SYNC_FILE_RANGE_WRITE | SYNC_FILE_RANGE_WAIT_AFTER);
    posix_fadvise(fd, (off_t)offset, (off_t)size, POSIX_FADV_DONTNEED);
#endif
}

void settle([[maybe_unused]] const std::string& folder) {
#ifdef __APPLE__
    // sync() doesn't wait there
    if (sync_volume_np(folder.c_str(), SYNC_VOLUME_FULLSYNC | SYNC_VOLUME_WAIT) == 0) return;
#endif
    sync();
}

bool read_at(int fd, uint64_t offset, void* out, size_t n) {
    pace(n);
    auto* o = (uint8_t*)out;
    while (n > 0) {
        ssize_t r = pread(fd, o, n, (off_t)offset);
        if (r < 0 && errno == EINTR) continue;
        if (r <= 0) return false;
        o += r;
        offset += (uint64_t)r;
        n -= (size_t)r;
    }
    return true;
}

using Bytes = std::vector<uint8_t>;

// Reads that can be left: the drive of the archive may go away and never end one
class Reader {
public:
    explicit Reader(int fd) : fd_(new int(dup(fd)), [](const int* own) {
        close_later(*own);
        delete own;
    }) {}
    std::future<Bytes> begin(uint64_t at, Bytes to) const {
        return on_thread([fd = fd_, at, to = std::move(to)]() mutable {
            if (!read_at(*fd, at, to.data(), to.size())) to.clear();
            return std::move(to);
        });
    }
    static bool end(std::future<Bytes>& read, Bytes& out, const std::function<bool()>& stop) {
        while (read.wait_for(std::chrono::milliseconds(100)) != std::future_status::ready)
            if (stop()) return false;
        out = read.get();
        return !out.empty();
    }

private:
    std::shared_ptr<const int> fd_;
};

}  // namespace

bool Archive::read(uint64_t offset, void* out, size_t n) const { return read_at(fd_, offset, out, n); }

bool Archive::block_at(uint64_t i, uint64_t& pos, uint32_t& size) const {
    uint64_t rec = i / kBlocksPerRecord;
    if ((rec + 1) * kRecordSize > records_.size()) return false;
    const uint8_t* r = records_.data() + rec * kRecordSize;
    pos = be64(r);
    for (uint32_t j = 0; j < i % kBlocksPerRecord; j++) pos += be16(r + 8 + 2 * j) + 1u;
    size = be16(r + 8 + 2 * (i % kBlocksPerRecord)) + 1u;
    return pos <= dataSize_ && size <= dataSize_ - pos;
}

bool Archive::collect(const std::vector<Node>& tree, uint32_t dir, const std::string& prefix, int depth, Visited& visited) {
    if (depth > 32) return true;
    const Node& d = tree[dir];
    for (uint64_t c = d.a; c < d.a + d.b && c < tree.size(); c++) {
        const Node& n = tree[c];
        std::string path = prefix + n.name;
        if (visited.nodes[c] || path.size() > visited.left) return false;
        visited.nodes[c] = true;
        visited.left -= path.size();
        if (n.file) files_.push_back({path, n.a, n.b});
        else if (!collect(tree, (uint32_t)c, path + "/", depth + 1, visited)) return false;
    }
    return true;
}

bool Archive::open(int fd, std::string& err) {
    fd_ = fd;
    struct stat st{};
    if (fstat(fd, &st) != 0 || (uint64_t)st.st_size < kFooterSize) return err = "the archive can't be read", false;
    uint64_t fileSize = (uint64_t)st.st_size;
    uint8_t f[kFooterSize];
    if (!read(fileSize - kFooterSize, f, sizeof f)) return err = "the archive can't be read", false;
    if (be32(f + 0x8C) != kMagic || be32(f + 0x88) != kVersion) return err = "not a Cemu .wua archive (or an unknown version)", false;
    if (be64(f + 0x80) != fileSize) return err = "the archive is incomplete", false;
    fileSize_ = fileSize;
    memcpy(hash_, f + 96, 32);
    uint64_t sec[6][2];
    for (int i = 0; i < 6; i++) {
        sec[i][0] = be64(f + i * 16);
        sec[i][1] = be64(f + i * 16 + 8);
        if (sec[i][0] > fileSize || sec[i][1] > fileSize - sec[i][0]) return err = "the archive is damaged", false;
    }
    dataOffset_ = sec[0][0];
    dataSize_ = sec[0][1];
    // offset records, names and file tree: small (tens of KiB)
    if (sec[1][1] > (64u << 20) || sec[2][1] > (64u << 20) || sec[3][1] > (64u << 20)) return err = "the archive is damaged", false;
    records_.resize(sec[1][1]);
    std::vector<uint8_t> names(sec[2][1]), raw(sec[3][1]);
    if (!read(sec[1][0], records_.data(), records_.size()) || !read(sec[2][0], names.data(), names.size()) ||
        !read(sec[3][0], raw.data(), raw.size()))
        return err = "the archive can't be read", false;

    auto name_at = [&](uint32_t o, std::string& out) {
        if (o == 0x7FFFFFFF) return out.clear(), true;  // the root
        if (o >= names.size()) return false;
        uint32_t len = names[o++];
        if (len & 0x80) {
            if (o >= names.size()) return false;
            len = (len & 0x7F) | (uint32_t)names[o++] << 7;
        }
        if (len > names.size() - o) return false;
        out.assign((const char*)names.data() + o, len);
        // only plain names: the extracted paths must stay inside the output folder
        return !out.empty() && out != "." && out != ".." && out.find('/') == std::string::npos && out.find('\\') == std::string::npos &&
               out.find('\0') == std::string::npos;
    };
    std::vector<Node> tree(raw.size() / 16);
    Visited visited{std::vector<bool>(tree.size()), kMostNames};
    size_t letters = 0;
    for (size_t i = 0; i < tree.size(); i++) {
        const uint8_t* e = raw.data() + i * 16;
        uint32_t tn = be32(e);
        Node& n = tree[i];
        n.file = tn >> 31;
        if (!name_at(tn & 0x7FFFFFFF, n.name) && i != 0) return err = "the archive's file names are damaged", false;
        if ((letters += n.name.size()) > kMostNames) return err = "the archive is damaged", false;
        if (n.file) {
            n.a = be32(e + 4) | (uint64_t)be16(e + 14) << 32;  // offset
            n.b = be32(e + 8) | (uint64_t)be16(e + 12) << 32;  // size
            uint64_t cap = (uint64_t)records_.size() / kRecordSize * kBlocksPerRecord * kBlock;  // uncompressed bytes
            if (n.a > cap || n.b > cap - n.a) return err = "the archive is damaged", false;
        } else {
            n.a = be32(e + 4);
            n.b = be32(e + 8);
        }
    }
    if (tree.empty() || tree[0].file) return err = "the archive is empty", false;

    auto is_rpx_path = [](const std::string& p) {
        if (p.compare(0, 5, "code/") != 0) return false;
        std::string name = p.substr(5);
        return name.find('/') == std::string::npos && name.size() > 4 && name.compare(name.size() - 4, 4, ".rpx") == 0;
    };
    auto rpx_rank = [&](const std::string& p) {
        if (p == "code/main.rpx") return 0;
        return 1;
    };
    auto title_version = [](const std::string& name) {
        size_t v = name.rfind("_v");
        if (v == std::string::npos || v + 2 >= name.size()) return -1L;
        long n = 0;
        for (size_t i = v + 2; i < name.size(); i++) {
            if (name[i] < '0' || name[i] > '9') return -1L;
            if (n < 100000000L) n = n * 10 + (name[i] - '0');
        }
        return n;
    };
    const Node& root = tree[0];
    visited.nodes[0] = true;
    const Node* bestTitle = nullptr;
    std::vector<File> bestFiles;
    for (int pass = 0; pass < 2 && !bestTitle; pass++) {
        int bestRank = 3;
        long bestVersion = -1;
        std::string bestId;
        for (uint64_t c = root.a; c < root.a + root.b && c < tree.size(); c++) {
            const Node& t = tree[c];
            if (t.file || t.name.size() < 16) continue;
            bool zeroTitle = t.name.compare(0, 16, "0000000000000000") == 0;
            if (zeroTitle != (pass == 1)) continue;
            if (!zeroTitle && t.name.compare(0, 8, "00050000") != 0) continue;
            files_.clear();
            if (!collect(tree, (uint32_t)c, "", 0, visited)) return files_.clear(), err = "the archive is damaged", false;
            int rank = 3;
            for (auto& f : files_)
                if (is_rpx_path(f.path)) rank = rank < rpx_rank(f.path) ? rank : rpx_rank(f.path);
            if (rank == 3) continue;
            long version = title_version(t.name);
            std::string id = t.name.substr(0, 16);
            if (!bestTitle || rank < bestRank || (rank == bestRank && id == bestId && version > bestVersion)) {
                bestTitle = &t;
                bestRank = rank;
                bestVersion = version;
                bestId = id;
                bestFiles = files_;
            }
        }
    }
    if (!bestTitle) {
        files_.clear();
        err = "the archive holds no game (no code/*.rpx)";
        return false;
    }
    files_.clear();
    std::unordered_set<std::string> seen;
    for (auto& f : bestFiles)
        if (seen.insert(f.path).second) files_.push_back(f);
    std::stable_sort(files_.begin(), files_.end(), [](const File& a, const File& b) { return a.offset < b.offset; });
    blocks_.clear();
    uint64_t storedEnd = 0;
    for (auto& f : files_) {
        if (f.size == 0) continue;
        uint64_t b = f.offset / kBlock;
        if (!blocks_.empty() && b <= blocks_.back()) b = blocks_.back() + 1;
        for (; b <= (f.offset + f.size - 1) / kBlock; b++) {
            uint64_t at;
            uint32_t stored;
            if (!block_at(b, at, stored) || at < storedEnd) return files_.clear(), err = "the archive is damaged", false;
            storedEnd = at + stored;
            blocks_.push_back(b);
        }
    }
    titleId_.clear();
    const std::string& picked = bestTitle->name;
    if (picked.size() >= 16) {
        std::string id = picked.substr(0, 16);
        bool hex = true, zero = true;
        for (char ch : id) {
            if (!((ch >= '0' && ch <= '9') || (ch >= 'a' && ch <= 'f') || (ch >= 'A' && ch <= 'F'))) hex = false;
            if (ch != '0') zero = false;
        }
        if (hex && !zero) titleId_ = id;
    }
    return true;
}

uint64_t Archive::space() const {
    uint64_t n = 0;
    for (const File& f : files_) n += (f.size + kPage - 1) / kPage * kPage + kPage;
    return n;
}

bool Archive::matches(const std::string& checkpoint) const {
    Checkpoint c{};
    return read_checkpoint(checkpoint, c) && c.version == kCheckpointVersion && c.archiveSize == fileSize_ && memcmp(c.archiveHash, hash_, 32) == 0;
}

bool Archive::extract(const std::string& outDir, const std::function<bool(uint64_t, uint64_t)>& progress, std::string& err, const std::string& checkpoint) {
    struct Out {
        const File* f;
        FILE* file;
        uint64_t pos, kept;
    };
    std::vector<Out> active;
    std::vector<std::string> made, parts;
    std::string ferr;
    bool damaged = false;
    size_t nextFile = 0, nextBlock = 0;
    auto flush = [&](Out& o) {
        fflush(o.file);
        drop_cache(fileno(o.file), o.kept - o.f->offset, o.pos - o.kept, true);
        o.kept = o.pos;
    };
    auto close_done = [&] {
        for (size_t k = 0; k < active.size();) {
            Out& o = active[k];
            if (o.pos < o.f->offset + o.f->size) {
                k++;
                continue;
            }
            flush(o);
            bool ok = fclose(o.file) == 0;
            std::string path = o.f->path;
            active.erase(active.begin() + (ptrdiff_t)k);
            if (!ok) return ferr = "cannot write " + path + " (storage full?)", false;
        }
        return true;
    };
    auto start_files = [&](uint64_t before) {
        for (; nextFile < files_.size() && files_[nextFile].offset < before; nextFile++) {
            const File& f = files_[nextFile];
            std::string dst = outDir + "/" + f.path;
            if (!mkdirs(dst.substr(0, dst.find_last_of('/')), made)) return ferr = "cannot create a folder for " + f.path, false;
            FILE* file = fopen((dst + ".part").c_str(), "wb");
            if (!file) return ferr = "cannot write " + f.path, false;
            parts.push_back(dst);
            active.push_back({&f, file, f.offset, f.offset});
        }
        return close_done();
    };
    auto put = [&](uint64_t b, const uint8_t* src, size_t have) {
        uint64_t lo = b * kBlock, hi = lo + kBlock;
        if (!start_files(hi)) return false;
        for (Out& o : active) {
            uint64_t to = std::min(o.f->offset + o.f->size, hi);
            if (o.pos >= to) continue;
            if (o.pos < lo || to - lo > have) return damaged = true, false;
            size_t n = (size_t)(to - o.pos);
            if (fwrite(src + (o.pos - lo), 1, n, o.file) != n) return ferr = "cannot write " + o.f->path + " (storage full?)", false;
            o.pos = to;
            if (o.pos - o.kept >= kDropStride) flush(o);
        }
        return close_done();
    };
    auto stored_at = [&](size_t j) {
        uint64_t at;
        uint32_t stored;
        block_at(blocks_[j], at, stored);
        return std::make_pair(dataOffset_ + at, stored);
    };

    std::unique_ptr<ZSTD_DCtx, size_t (*)(ZSTD_DCtx*)> dctx(ZSTD_createDCtx(), ZSTD_freeDCtx);
    shasum::Sha256 sha;
    Bytes cur, next, win, block(kBlock);
    const Reader reader(fd_);
    uint64_t hashAt = fileSize_ - kFooterSize + 96, winAt = 0;
    auto chunk = [&](uint64_t pos) { return (size_t)std::min<uint64_t>(kChunk, fileSize_ - pos); };
    auto read_ahead = [&](uint64_t pos) {
        next.resize(chunk(pos));
        return reader.begin(pos, std::move(next));
    };
    auto save = [&](uint64_t pos) {
        for (Out& o : active)
            if (fflush(o.file) != 0) return;
        settle(outDir);
        Checkpoint c{kCheckpointVersion, fileSize_, {}, pos, nextBlock, nextFile, sha.len, {}, {}};
        memcpy(c.archiveHash, hash_, sizeof c.archiveHash);
        memcpy(c.shaState, sha.h, sizeof c.shaState);
        memcpy(c.shaBuffer, sha.buf, sizeof c.shaBuffer);
        write_checkpoint(checkpoint, c);
    };
    auto go_on = [&](const Checkpoint& c) {
        if (c.pos == 0 || c.pos > fileSize_ || c.nextBlock == 0 || c.nextBlock > blocks_.size() || c.nextFile > files_.size()) return false;
        const uint64_t done = (blocks_[c.nextBlock - 1] + 1) * kBlock;
        for (size_t i = 0; i < c.nextFile; i++) {
            const File& f = files_[i];
            const std::string dst = outDir + "/" + f.path, part = dst + ".part";
            const uint64_t have = std::min(f.size, done - std::min(done, f.offset));
            struct stat st{};
            if (stat(part.c_str(), &st) != 0 || (uint64_t)st.st_size < have || truncate(part.c_str(), (off_t)have) != 0) return false;
            parts.push_back(dst);
            if (have == f.size) continue;
            FILE* file = fopen(part.c_str(), "ab");
            if (!file) return false;
            active.push_back({&f, file, f.offset + have, f.offset + have});
        }
        nextFile = c.nextFile;
        nextBlock = c.nextBlock;
        winAt = nextBlock < blocks_.size() ? std::min(stored_at(nextBlock).first, c.pos) : c.pos;
        if (winAt < c.pos) {
            std::future<Bytes> before = reader.begin(winAt, Bytes(c.pos - winAt));
            if (!Reader::end(before, win, [&] { return progress && !progress(c.pos, fileSize_); })) return false;
        }
        sha.len = c.shaLen;
        memcpy(sha.h, c.shaState, sizeof sha.h);
        memcpy(sha.buf, c.shaBuffer, sizeof sha.buf);
        return true;
    };
    uint64_t from = 0, saved = 0;
    if (Checkpoint c{}; matches(checkpoint) && read_checkpoint(checkpoint, c)) {
        if (go_on(c)) {
            from = saved = c.pos;
        } else {
            for (Out& o : active) fclose(o.file);
            active.clear();
            parts.clear();
            win.clear();
            nextFile = nextBlock = winAt = 0;
        }
    }
    if (progress) progress(from, fileSize_);
    std::future<Bytes> ahead = read_ahead(from);
    for (uint64_t pos = from; pos < fileSize_ && ferr.empty();) {
        size_t n = chunk(pos);
        bool left = false;
        if (!Reader::end(ahead, next, [&] { return left = progress && !progress(pos, fileSize_); })) {
            ferr = left ? "cancelled" : "the archive can't be read";
            if (left && pos > saved && !checkpoint.empty() && !damaged && nextBlock > 0) save(pos);
            break;
        }
        cur.swap(next);
        if (pos + n < fileSize_) ahead = read_ahead(pos + n);
        if (!damaged) {
            win.insert(win.end(), cur.begin(), cur.begin() + (ptrdiff_t)n);
            for (; nextBlock < blocks_.size(); nextBlock++) {
                auto [at, stored] = stored_at(nextBlock);
                if (at + stored > pos + n) break;
                const uint8_t* src = win.data() + (at - winAt);
                size_t have = kBlock;
                if (stored < kBlock) {
                    have = ZSTD_decompressDCtx(dctx.get(), block.data(), kBlock, src, stored);
                    src = block.data();
                }
                if (ZSTD_isError(have)) {
                    damaged = true;
                    break;
                }
                if (!put(blocks_[nextBlock], src, have)) break;
            }
            uint64_t keep = nextBlock < blocks_.size() ? std::min(stored_at(nextBlock).first, pos + n) : pos + n;
            win.erase(win.begin(), win.begin() + (ptrdiff_t)(keep - winAt));
            winAt = keep;
        }
        for (uint64_t i = std::max(pos, hashAt); i < std::min(pos + n, hashAt + 32); i++) cur[i - pos] = 0;
        sha.update(cur.data(), n);
        drop_cache(fd_, pos, n, false);
        pos += n;
        if (progress && !progress(pos, fileSize_)) ferr = "cancelled";
        const bool stopped = ferr == "cancelled", due = ferr.empty() && pos - saved >= kCheckpointStride;
        if (!checkpoint.empty() && !damaged && nextBlock > 0 && (stopped || due)) {
            save(pos);
            saved = pos;
        }
    }
    if (ferr.empty() && !damaged && start_files(UINT64_MAX) && (nextBlock < blocks_.size() || !active.empty()))
        ferr = "the archive is damaged";
    if (ferr.empty()) {
        uint8_t d[32];
        sha.final(d);
        if (memcmp(d, hash_, 32) != 0)
            ferr = "the archive is damaged: its SHA-256 does not match (incomplete download or copy, or a disk error)";
        else if (damaged)
            ferr = "the archive is damaged";
    }
    size_t renamed = 0;
    while (ferr.empty() && renamed < parts.size())
        if (rename((parts[renamed] + ".part").c_str(), parts[renamed].c_str()) == 0) renamed++;
        else ferr = "cannot write " + parts[renamed];
    if (ferr.empty()) settle(outDir);
    drop_cache(fd_, 0, fileSize_, false);
    if (ferr.empty()) return true;
    for (Out& o : active) fclose(o.file);
    if (!checkpoint.empty()) return err = ferr, false;
    for (size_t k = 0; k < parts.size(); k++) remove((parts[k] + (k < renamed ? "" : ".part")).c_str());
    for (auto d = made.rbegin(); d != made.rend(); ++d) rmdir(d->c_str());
    err = ferr;
    return false;
}

bool Archive::extract_some(const std::string& outDir, const std::function<bool(const std::string&)>& want, const std::function<bool()>& stop) const {
    std::vector<const File*> wanted;
    std::vector<uint64_t> needed;
    uint64_t left = kSomeBytes;
    for (const File& f : files_) {
        if (!want(f.path)) continue;
        if (f.size > left) return false;
        left -= f.size;
        wanted.push_back(&f);
        if (f.size == 0) continue;
        uint64_t b = f.offset / kBlock;
        if (!needed.empty() && b <= needed.back()) b = needed.back() + 1;
        for (; b <= (f.offset + f.size - 1) / kBlock; b++) needed.push_back(b);
    }
    std::unique_ptr<ZSTD_DCtx, size_t (*)(ZSTD_DCtx*)> dctx(ZSTD_createDCtx(), ZSTD_freeDCtx);
    Bytes win, block(kBlock);
    const Reader reader(fd_);
    std::vector<std::string> made;
    uint64_t winAt = 0, cachedIdx = UINT64_MAX;
    size_t cachedHave = 0, ni = 0;
    for (const File* fp : wanted) {
        const File& f = *fp;
        std::string dst = outDir + "/" + f.path;
        if (!mkdirs(dst.substr(0, dst.find_last_of('/')), made)) return false;
        std::unique_ptr<FILE, int (*)(FILE*)> out(fopen(dst.c_str(), "wb"), fclose);
        if (!out) return false;
        for (uint64_t pos = f.offset, end = f.offset + f.size; pos < end;) {
            if (stop()) return false;
            const uint64_t idx = pos / kBlock;
            if (idx != cachedIdx) {
                while (ni < needed.size() && needed[ni] < idx) ni++;
                uint64_t at;
                uint32_t stored;
                if (!block_at(idx, at, stored)) return false;
                const uint64_t absAt = dataOffset_ + at;
                if (absAt < winAt || absAt + stored > winAt + win.size()) {
                    if (!win.empty()) drop_cache(fd_, winAt, win.size(), false);
                    uint64_t readEnd = absAt + stored;
                    for (size_t nj = ni + 1; nj < needed.size(); nj++) {
                        uint64_t nextAt;
                        uint32_t nextStored;
                        if (!block_at(needed[nj], nextAt, nextStored)) return false;
                        const uint64_t nextAbs = dataOffset_ + nextAt;
                        if (nextAbs != readEnd || nextAbs + nextStored - absAt > kChunk) break;
                        readEnd = nextAbs + nextStored;
                    }
                    win.resize((size_t)(readEnd - absAt));
                    std::future<Bytes> read = reader.begin(absAt, std::move(win));
                    if (!Reader::end(read, win, stop)) return false;
                    winAt = absAt;
                }
                const uint8_t* src = win.data() + (absAt - winAt);
                if (stored < kBlock) {
                    cachedHave = ZSTD_decompressDCtx(dctx.get(), block.data(), kBlock, src, stored);
                    if (ZSTD_isError(cachedHave)) return false;
                } else {
                    memcpy(block.data(), src, kBlock);
                    cachedHave = kBlock;
                }
                cachedIdx = idx;
            }
            const size_t from = pos % kBlock, n = (size_t)std::min<uint64_t>(kBlock - from, end - pos);
            if (from + n > cachedHave) return false;
            if (fwrite(block.data() + from, 1, n, out.get()) != n) return false;
            pos += n;
        }
        if (fclose(out.release()) != 0) return false;
    }
    if (!win.empty()) drop_cache(fd_, winAt, win.size(), false);
    return true;
}

}  // namespace disc
