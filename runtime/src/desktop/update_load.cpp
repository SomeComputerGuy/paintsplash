#include "update_load.h"

#include <fcntl.h>
#include <unistd.h>

#include <ctime>
#include <functional>

#include "../sha256.h"
#include "web.h"

namespace desktop::update_load {
namespace {

constexpr int kRedirects = 5;
constexpr size_t kMostText = 8 << 20;

class Digest {
public:
    void add(const void* data, size_t n) { sha_.update(data, n); }
    std::string hex() {
        uint8_t out[32];
        sha_.final(out);
        std::string s;
        for (const uint8_t b : out)
            for (const int v : {b >> 4, b & 15}) s += "0123456789abcdef"[v];
        return s;
    }

private:
    shasum::Sha256 sha_;
};

bool redirect(int status) { return status == 301 || status == 302 || status == 303 || status == 307 || status == 308; }

enum class Way { Reached, Lost, Forbidden };

Way follow(std::string url, web::Answer& answer, const std::function<bool(const char*, size_t)>& body, const std::atomic<bool>& stop) {
    for (int i = 0; i <= kRedirects; i++) {
        if (!update::allowed(url)) return Way::Forbidden;
        if (!web::get(url, answer, body, stop)) return Way::Lost;
        if (!redirect(answer.status)) return Way::Reached;
        if (answer.location.empty()) return Way::Lost;
        url = answer.location.starts_with("/") ? url.substr(0, url.find('/', 8)) + answer.location : answer.location;
    }
    return Way::Lost;
}

}  // namespace

Check check(const std::string& own, const update::Package& package, bool pre, int64_t not_before, const std::atomic<bool>& stop) {
    Check c;
    web::Answer a;
    const auto nothing = [](const char*, size_t) { return true; };
    if (!pre) {
        if (!web::get(update::kLatestPage, a, nothing, stop) || !redirect(a.status)) return c;
        const std::string newest = update::tag_of(a.location);
        if (newest.empty()) return c;
        if (!update::newer(newest, own)) return c.seen = Seen::Nothing, c;
    }
    const int64_t now = time(nullptr);
    if (now < not_before && not_before <= now + 3600) return c.seen = Seen::Limited, c.again = not_before, c;
    std::string text;
    const Way way = follow(pre ? update::kAll : update::kLatest, a, [&](const char* data, size_t n) {
        text.append(data, n);
        return text.size() <= kMostText;
    }, stop);
    if (a.status == 403 || a.status == 429) return c.seen = Seen::Limited, c.again = update::again_at(now, a.retry_after, a.remaining, a.reset), c;
    if (way != Way::Reached || a.status != 200) return c;
    switch (update::find(text, own, package, pre, c.release)) {
    case update::Found::Nothing: c.seen = Seen::Nothing; break;
    case update::Found::Newer: c.seen = Seen::Newer; break;
    case update::Found::NoFile: c.seen = Seen::NoFile; break;
    case update::Found::Unreadable: break;
    }
    return c;
}

bool holds(const std::filesystem::path& file, const update::Release& release) {
    std::error_code e;
    if (std::filesystem::file_size(file, e) != release.size || e) return false;
    const int fd = open(file.string().c_str(), O_RDONLY | O_CLOEXEC);
    if (fd < 0) return false;
    Digest d;
    std::string part(1 << 16, 0);
    ssize_t n;
    while ((n = read(fd, part.data(), (unsigned)part.size())) > 0) d.add(part.data(), (size_t)n);
    close(fd);
    return n == 0 && d.hex() == release.sha256;
}

Result load(const update::Release& release, const std::filesystem::path& to, std::atomic<uint64_t>& done, const std::atomic<bool>& stop) {
    done = 0;
    if (release.size > update::kMost) return Result::Damaged;
    const int fd = open(to.string().c_str(), O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644);
    if (fd < 0) return Result::NotWritten;
    Digest d;
    bool written = true, longer = false;
    web::Answer a;
    const Way way = follow(release.url, a, [&](const char* data, size_t n) {
        if ((longer = done + n > release.size)) return false;
        for (size_t at = 0; at < n && written;) {
            const ssize_t out = write(fd, data + at, (unsigned)(n - at));
            written = out > 0;
            if (written) at += (size_t)out;
        }
        d.add(data, n);
        done += n;
        return written;
    }, stop);
    written = fsync(fd) == 0 && written;
    written = close(fd) == 0 && written;
    if (longer || way == Way::Forbidden || (a.status == 200 && a.length >= 0 && (uint64_t)a.length != release.size)) return Result::Damaged;
    if (!written) return Result::NotWritten;
    if (way != Way::Reached || a.status != 200 || done != release.size) return Result::Lost;
    return d.hex() == release.sha256 ? Result::Done : Result::Damaged;
}

}  // namespace desktop::update_load
