#include "manual.h"

#include <archive.h>
#include <archive_entry.h>
#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
#else
#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>
#endif

#include <cstdint>
#include <cstdlib>
#include <fstream>
#include <map>
#include <string_view>
#include <thread>
#include <utility>

#include "../platform.h"
#include "../runtime.h"

namespace desktop::manual {
namespace {

constexpr uint32_t kSarc = 0x53415243, kNode = 16, kNodes = 0x20, kMaxTable = 1 << 20, kMaxBook = 64 << 20;
constexpr size_t kMaxRequest = 16 << 10;
constexpr std::string_view kFrame = R"(<!doctype html><meta charset="utf-8"><title>Paper Mario: Color Splash</title>
<style>body{margin:0;background:#000;overflow:hidden}iframe{position:absolute;top:0;border:0;transform-origin:0 0}</style>
<iframe></iframe><script>
const book = document.querySelector('iframe');
let width = 854;
function fit() {
  const scale = Math.min(innerWidth, innerHeight * 16 / 9) / width;
  book.style.width = width + 'px';
  book.style.transform = `scale(${scale})`;
  book.style.height = innerHeight / scale + 'px';
  book.style.left = (innerWidth - width * scale) / 2 + 'px';
}
addEventListener('resize', fit);
book.onload = () => {
  width += 854 - book.contentDocument.documentElement.clientWidth;
  fit();
};
fit();
book.src = location.hash.slice(1);
</script>)";

#ifdef _WIN32
using Socket = SOCKET;
constexpr int SOCK_CLOEXEC = 0, MSG_NOSIGNAL = 0;
bool start() {
    WSADATA data;
    return WSAStartup(MAKEWORD(2, 2), &data) == 0;
}
void set_wait(Socket s) {
    const DWORD wait = 10000;
    setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, (const char*)&wait, sizeof wait);
    setsockopt(s, SOL_SOCKET, SO_SNDTIMEO, (const char*)&wait, sizeof wait);
}
Socket accept4(Socket s, sockaddr*, socklen_t*, int) { return accept(s, nullptr, nullptr); }
void end(Socket s) { closesocket(s); }
bool good(Socket s) { return s != INVALID_SOCKET; }
#else
using Socket = int;
#ifdef __APPLE__
constexpr int SOCK_CLOEXEC = 0;
Socket accept4(Socket s, sockaddr* from, socklen_t* size, int) { return accept(s, from, size); }
#endif
bool start() { return true; }
void set_wait(Socket s) {
    const timeval wait{10, 0};
    setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, &wait, sizeof wait);
    setsockopt(s, SOL_SOCKET, SO_SNDTIMEO, &wait, sizeof wait);
}
void end(Socket s) { ::close(s); }
bool good(Socket s) { return s >= 0; }
#endif

std::map<std::string, std::string> g_files;
int g_port = 0;

uint32_t word(const std::string& b, size_t at) {
    return at + 4 > b.size() ? 0 : (uint32_t)(uint8_t)b[at] << 24 | (uint32_t)(uint8_t)b[at + 1] << 16 | (uint32_t)(uint8_t)b[at + 2] << 8 | (uint8_t)b[at + 3];
}

std::string read(std::ifstream& in, uint32_t from, uint32_t size) {
    std::string out(size, 0);
    in.clear();
    in.seekg(from);
    in.read(out.data(), size);
    return in ? out : "";
}

std::string book(const std::string& file, const std::string& language) {
    std::ifstream in(file, std::ios::binary);
    const std::string head = read(in, 0, kNodes);
    const uint32_t data = word(head, 0x0C), count = word(head, 0x18) & 0xFFFF, names = kNodes + count * kNode + 8;
    if (word(head, 0) != kSarc || data < names || data > kMaxTable) return "";
    const std::string table = read(in, 0, data);
    uint32_t best = 0;
    int rank = 0;
    for (uint32_t i = 0; i < count && !table.empty(); i++) {
        const uint32_t node = kNodes + i * kNode;
        const size_t at = names + (size_t)(word(table, node + 4) & 0xFFFFFF) * 4;
        if (at >= table.size()) return "";
        const std::string name = table.c_str() + at;
        const int r = !name.ends_with(".epub") ? 0 : name.find("_" + language + "_") != name.npos ? 3 : name.find("_en_") != name.npos ? 2 : 1;
        if (r <= rank) continue;
        rank = r;
        best = node;
    }
    const uint32_t from = word(table, best + 8), to = word(table, best + 12);
    return !rank || to < from || to - from > kMaxBook ? "" : read(in, data + from, to - from);
}

void unpack(const std::string& epub) {
    archive* a = archive_read_new();
    archive_read_support_format_zip(a);
    size_t room = kMaxBook;
    if (archive_read_open_memory(a, epub.data(), epub.size()) == ARCHIVE_OK) {
        for (archive_entry* e; archive_read_next_header(a, &e) == ARCHIVE_OK;) {
            const char* name = archive_entry_pathname(e);
            if (!name || archive_entry_filetype(e) != AE_IFREG) continue;
            std::string bytes;
            char part[1 << 16];
            for (la_ssize_t n; bytes.size() <= room && (n = archive_read_data(a, part, sizeof part)) > 0;) bytes.append(part, (size_t)n);
            if (bytes.size() > room) break;
            room -= bytes.size();
            g_files[name] = std::move(bytes);
        }
    }
    archive_read_free(a);
}

const char* type(const std::string& path) {
    static const std::pair<const char*, const char*> kTypes[] = {{".html", "text/html; charset=utf-8"}, {".css", "text/css; charset=utf-8"}, {".js", "text/javascript; charset=utf-8"},
                                                                 {".png", "image/png"}, {".jpg", "image/jpeg"}, {".gif", "image/gif"}};
    for (const auto& [end, t] : kTypes)
        if (path.ends_with(end)) return t;
    return "application/octet-stream";
}

void answer(Socket s) {
    set_wait(s);
    std::string request;
    char part[2048];
    while (request.find("\r\n\r\n") == request.npos && request.size() < kMaxRequest) {
        const ssize_t n = recv(s, part, sizeof part, 0);
        if (n <= 0) break;
        request.append(part, (size_t)n);
    }
    if (request.starts_with("GET /")) {
        const std::string path = request.substr(5, request.find_first_of(" ?\r", 5) - 5);
        const auto file = g_files.find(path);
        const std::string_view body = path.empty() ? kFrame : file == g_files.end() ? std::string_view() : std::string_view(file->second);
        std::string reply = body.empty() ? "HTTP/1.1 404 Not Found\r\n" : "HTTP/1.1 200 OK\r\nContent-Type: " + std::string(path.empty() ? type(".html") : type(path)) + "\r\n";
        reply += "Content-Length: " + std::to_string(body.size()) + "\r\nCache-Control: no-store\r\nConnection: close\r\n\r\n";
        reply += body;
        for (size_t at = 0; at < reply.size();) {
            const ssize_t n = send(s, reply.data() + at, reply.size() - at, MSG_NOSIGNAL);
            if (n <= 0) break;
            at += (size_t)n;
        }
    }
    end(s);
}

int serve() {
    if (!start()) return 0;
    const Socket s = socket(AF_INET, SOCK_STREAM | SOCK_CLOEXEC, 0);
    sockaddr_in at{};
    at.sin_family = AF_INET;
    at.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    socklen_t size = sizeof at;
    if (!good(s) || bind(s, (sockaddr*)&at, size) || listen(s, 16) || getsockname(s, (sockaddr*)&at, &size)) {
        if (good(s)) end(s);
        return 0;
    }
    std::thread([s] {
        platform::set_thread_name("manual");
        for (;;) {
            const Socket one = accept4(s, nullptr, nullptr, SOCK_CLOEXEC);
            if (good(one)) std::thread(answer, one).detach();
            else std::this_thread::sleep_for(std::chrono::milliseconds(100));
        }
    }).detach();
    return ntohs(at.sin_port);
}

}  // namespace

std::string open(const std::string& page) {
    if (g_files.empty()) {
        const char* language = getenv("PAINTSPLASH_LANGUAGE");
        unpack(book(config::game_dir + "/meta/Manual.bfma", language ? language : "en"));
    }
    if (!g_files.contains(page)) return "";
    if (!g_port) g_port = serve();
    return g_port ? "http://127.0.0.1:" + std::to_string(g_port) + "/#" + page : "";
}

}  // namespace desktop::manual
