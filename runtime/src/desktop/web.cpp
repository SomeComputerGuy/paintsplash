#include "web.h"

#include <algorithm>
#include <cctype>
#include <cstdlib>

#ifdef _WIN32
#include <windows.h>
#include <winhttp.h>

#include <memory>
#include <vector>
#else
#include <dlfcn.h>
#endif

namespace desktop::web {
namespace {

constexpr const char* kAgent = "PaintSplash";
constexpr long kConnectSeconds = 10, kQuietSeconds = 10;

void header(Answer& a, std::string name, const std::string& value) {
    for (char& c : name) c = (char)tolower((unsigned char)c);
    if (name == "location") a.location = value;
    else if (name == "content-length") a.length = atoll(value.c_str());
    else if (name == "retry-after") a.retry_after = atoll(value.c_str());
    else if (name == "x-ratelimit-remaining") a.remaining = atoll(value.c_str());
    else if (name == "x-ratelimit-reset") a.reset = atoll(value.c_str());
}

}  // namespace

#ifdef _WIN32

namespace {

struct Closed {
    void operator()(void* h) const { WinHttpCloseHandle(h); }
};
using Handle = std::unique_ptr<void, Closed>;

std::wstring wide(const std::string& s) { return std::wstring(s.begin(), s.end()); }

}  // namespace

bool available() { return true; }

bool get(const std::string& url, Answer& answer, const std::function<bool(const char*, size_t)>& body, const std::atomic<bool>& stop) {
    answer = {};
    const std::wstring address = wide(url);
    URL_COMPONENTS parts{};
    parts.dwStructSize = sizeof parts;
    parts.dwHostNameLength = parts.dwUrlPathLength = parts.dwExtraInfoLength = (DWORD)-1;
    if (!WinHttpCrackUrl(address.c_str(), 0, 0, &parts) || parts.nScheme != INTERNET_SCHEME_HTTPS) return false;
    const std::wstring host(parts.lpszHostName, parts.dwHostNameLength), path = std::wstring(parts.lpszUrlPath, parts.dwUrlPathLength) + std::wstring(parts.lpszExtraInfo, parts.dwExtraInfoLength);
    const Handle session(WinHttpOpen(wide(kAgent).c_str(), WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0));
    if (!session || !WinHttpSetTimeouts(session.get(), kConnectSeconds * 1000, kConnectSeconds * 1000, kQuietSeconds * 1000, kQuietSeconds * 1000)) return false;
    const Handle connection(WinHttpConnect(session.get(), host.c_str(), parts.nPort, 0));
    const Handle request(connection ? WinHttpOpenRequest(connection.get(), L"GET", path.c_str(), nullptr, WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, WINHTTP_FLAG_SECURE) : nullptr);
    DWORD never = WINHTTP_OPTION_REDIRECT_POLICY_NEVER;
    if (!request || !WinHttpSetOption(request.get(), WINHTTP_OPTION_REDIRECT_POLICY, &never, sizeof never)) return false;
    if (stop || !WinHttpSendRequest(request.get(), WINHTTP_NO_ADDITIONAL_HEADERS, 0, WINHTTP_NO_REQUEST_DATA, 0, 0, 0) || !WinHttpReceiveResponse(request.get(), nullptr)) return false;
    DWORD status = 0, size = sizeof status;
    if (!WinHttpQueryHeaders(request.get(), WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, WINHTTP_HEADER_NAME_BY_INDEX, &status, &size, WINHTTP_NO_HEADER_INDEX)) return false;
    answer.status = (int)status;
    for (const char* name : {"Location", "Content-Length", "Retry-After", "X-RateLimit-Remaining", "X-RateLimit-Reset"}) {
        DWORD bytes = 0;
        WinHttpQueryHeaders(request.get(), WINHTTP_QUERY_CUSTOM, wide(name).c_str(), nullptr, &bytes, WINHTTP_NO_HEADER_INDEX);
        std::wstring value(bytes / sizeof(wchar_t), 0);
        if (!bytes || !WinHttpQueryHeaders(request.get(), WINHTTP_QUERY_CUSTOM, wide(name).c_str(), value.data(), &bytes, WINHTTP_NO_HEADER_INDEX)) continue;
        value.resize(bytes / sizeof(wchar_t));
        std::string plain;
        for (const wchar_t c : value) plain += (char)c;
        header(answer, name, plain);
    }
    std::vector<char> part(1 << 16);
    for (;;) {
        DWORD n = 0;
        if (stop || !WinHttpReadData(request.get(), part.data(), (DWORD)part.size(), &n)) return false;
        if (!n) return true;
        if (answer.status == 200 && !body(part.data(), n)) return false;
    }
}

#else

namespace {

struct Curl {
    void* (*init)() = nullptr;
    int (*set)(void*, int, ...) = nullptr;
    int (*perform)(void*) = nullptr;
    int (*info)(void*, int, ...) = nullptr;
    void (*cleanup)(void*) = nullptr;
    bool ok = false;
};

const Curl& curl() {
    static const Curl loaded = [] {
        Curl c;
        void* lib = nullptr;
#ifdef __APPLE__
        for (const char* name : {"/usr/lib/libcurl.4.dylib"})
#else
        for (const char* name : {"libcurl.so.4", "libcurl-gnutls.so.4", "libcurl-nss.so.4"})
#endif
            if (!lib) lib = dlopen(name, RTLD_NOW | RTLD_LOCAL);
        if (!lib) return c;
        const auto start = (int (*)(long))dlsym(lib, "curl_global_init");
        c.init = (void* (*)())dlsym(lib, "curl_easy_init");
        c.set = (int (*)(void*, int, ...))dlsym(lib, "curl_easy_setopt");
        c.perform = (int (*)(void*))dlsym(lib, "curl_easy_perform");
        c.info = (int (*)(void*, int, ...))dlsym(lib, "curl_easy_getinfo");
        c.cleanup = (void (*)(void*))dlsym(lib, "curl_easy_cleanup");
        c.ok = start && c.init && c.set && c.perform && c.info && c.cleanup && start(3) == 0;
        return c;
    }();
    return loaded;
}

struct Call {
    void* handle;
    Answer& answer;
    const std::function<bool(const char*, size_t)>& body;
    const std::atomic<bool>& stop;
};

size_t on_header(char* data, size_t size, size_t n, void* user) {
    const std::string line(data, size * n);
    Answer& a = ((Call*)user)->answer;
    if (line.starts_with("HTTP/")) a = {};
    const size_t colon = line.find(':');
    if (colon == line.npos) return size * n;
    const size_t from = line.find_first_not_of(" \t", colon + 1), to = line.find_last_not_of(" \t\r\n");
    if (from != line.npos && to >= from) header(a, line.substr(0, colon), line.substr(from, to - from + 1));
    return size * n;
}

size_t on_body(char* data, size_t size, size_t n, void* user) {
    constexpr int kStatus = 0x200002;
    const Call& c = *(Call*)user;
    long status = 0;
    curl().info(c.handle, kStatus, &status);
    return !c.stop && (status != 200 || c.body(data, size * n)) ? size * n : 0;
}

int on_progress(void* user, int64_t, int64_t, int64_t, int64_t) { return ((Call*)user)->stop ? 1 : 0; }

}  // namespace

bool available() { return curl().ok; }

bool get(const std::string& url, Answer& answer, const std::function<bool(const char*, size_t)>& body, const std::atomic<bool>& stop) {
    enum { Url = 10002, Agent = 10018, OnBody = 20011, BodyUser = 10001, OnHeader = 20079, HeaderUser = 10029, OnProgress = 20219, ProgressUser = 10057, NoProgress = 43,
           ConnectSeconds = 78, SlowBytes = 19, SlowSeconds = 20, NoSignal = 99, TlsVersion = 32 };
    constexpr long kTls12 = 6;
    constexpr int kStatus = 0x200002;
    const Curl& c = curl();
    answer = {};
    void* h = c.ok ? c.init() : nullptr;
    if (!h) return false;
    Call call{h, answer, body, stop};
    c.set(h, Url, url.c_str());
    c.set(h, Agent, kAgent);
    c.set(h, OnBody, on_body);
    c.set(h, BodyUser, &call);
    c.set(h, OnHeader, on_header);
    c.set(h, HeaderUser, &call);
    c.set(h, OnProgress, on_progress);
    c.set(h, ProgressUser, &call);
    c.set(h, NoProgress, 0L);
    c.set(h, ConnectSeconds, kConnectSeconds);
    c.set(h, SlowBytes, 1L);
    c.set(h, SlowSeconds, kQuietSeconds);
    c.set(h, NoSignal, 1L);
    c.set(h, TlsVersion, kTls12);
    const bool done = c.perform(h) == 0;
    long status = 0;
    c.info(h, kStatus, &status);
    answer.status = (int)status;
    c.cleanup(h);
    return done && !stop;
}

#endif

}  // namespace desktop::web
