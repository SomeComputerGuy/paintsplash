// coreinit FS and nn_save: map Wii U volume paths onto host directories.
//   /vol/content/...  -> <game>/content/...
//   /vol/code/...     -> <game>/code/...
//   /vol/meta/...     -> <game>/meta/...
//   /vol/save/...     -> <save dir>/...
// Mod packs (packs.h) replace and add files below /vol/content: their files come first, and folder
// listings include what the packs add.
#include <dirent.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

#include <cstdio>
#include <cstring>
#include <strings.h>
#include <atomic>
#include <chrono>
#include <filesystem>
#include <memory>
#include <mutex>
#include <string>
#include <unordered_map>

#include "../fast_scene.h"
#include "../kept_saves.h"
#include "../mem_writes.h"
#include "../one_picture.h"
#include "../packs.h"
#include "../platform.h"
#include "../runtime.h"
#include "../savestate.h"
#include "os_time.h"

namespace {

enum FSStatus : int32_t {
    FS_OK = 0,
    FS_END = -2,
    FS_EXISTS = -5,
    FS_NOT_FOUND = -6,
    FS_NOT_FILE = -7,
    FS_NOT_DIR = -8,
    FS_ACCESS_ERROR = -10,
    FS_MEDIA_ERROR = -17,
};

struct OpenFile {
    FILE* f = nullptr;
    std::string path;
    std::string mode;
    std::string final_host, part;
    bool failed = false;
    std::mutex io_mu;
    ~OpenFile() {
        if (f) fclose(f);
    }
};
std::atomic<uint32_t> g_parts{0};
std::atomic<int> g_save_failures{0};

void note_save_failure(const std::string& final_host) {
    if (final_host.size() >= 11 && final_host.compare(final_host.size() - 11, 11, "/data00.bin") == 0) g_save_failures++;
}

bool hidden(const std::string& n) {
    size_t d = n.find_last_not_of("0123456789") + 1;
    return n == "." || n == ".." || (n.size() >= 4 && n.compare(n.size() - 4, 4, ".own") == 0) ||
           (d < n.size() && d >= 5 && n.compare(d - 5, 5, ".part") == 0);
}

std::string prepare_temp(const std::string& final_host, bool keep_contents) {
    std::error_code ec;
    std::string tmp = final_host + ".part" + std::to_string(++g_parts);
    unlink(tmp.c_str());
    if (keep_contents && std::filesystem::exists(final_host, ec)) {
        if (!std::filesystem::copy_file(final_host, tmp, ec)) {
            unlink(tmp.c_str());
            tmp.clear();
        } else chmod(tmp.c_str(), 0664);
    }
    return tmp;
}

struct OpenDir {
    DIR* d = nullptr;
    std::string path;
    std::string gpath;
    uint32_t read = 0;
    std::vector<packs::DirEntry> extra;
    size_t extraPos = 0;
    std::vector<std::string> seen;
    std::mutex io_mu;
    ~OpenDir() {
        if (d) closedir(d);
    }
};

std::mutex g_fs_mutex;
std::unordered_map<uint32_t, std::shared_ptr<OpenFile>> g_files;
std::unordered_map<uint32_t, std::shared_ptr<OpenDir>> g_dirs;
uint32_t g_next_handle = 1;
int g_committing = 0;
std::chrono::steady_clock::time_point g_last_commit;

struct ClientState {
    bool registered = false;
    std::string cwd = "/";
};
std::unordered_map<uint32_t, ClientState> g_clients;

std::string client_cwd(uint32_t client) {
    std::lock_guard<std::mutex> lk(g_fs_mutex);
    auto it = g_clients.find(client);
    return it == g_clients.end() ? std::string("/") : it->second.cwd;
}

std::string normalize_guest(const std::string& path) {
    std::vector<std::string> parts;
    size_t i = 0;
    while (i < path.size()) {
        size_t j = path.find('/', i);
        if (j == std::string::npos) j = path.size();
        std::string part = path.substr(i, j - i);
        if (part == "..") {
            if (!parts.empty()) parts.pop_back();
        } else if (!part.empty() && part != ".") {
            parts.push_back(part);
        }
        i = j + 1;
    }
    std::string out = "/";
    for (size_t k = 0; k < parts.size(); k++) {
        if (k) out += "/";
        out += parts[k];
    }
    return out;
}

std::string resolve_guest(uint32_t client, const std::string& path) {
    if (!path.empty() && path[0] == '/') return normalize_guest(path);
    std::string cwd = client_cwd(client);
    if (path.empty()) return normalize_guest(cwd);
    return normalize_guest(cwd + "/" + path);
}

std::string host_path_exact(const std::string& guest);

// The Wii U's file system ignores case and the game relies on it (it opens
// "Common/Audiores/c_king.bfsar"; the disc has "AudioRes"). Android's shared storage ignores case
// on most devices but not on all (seen on an older device with Android 16), so a game data path
// that doesn't exist as spelled is looked up folder by folder ignoring case; results are kept.
std::string case_insensitive(const std::string& root, const std::string& path) {
    struct stat st;
    if (stat(path.c_str(), &st) == 0 || path.size() <= root.size()) return path;
    static std::mutex m;
    static std::unordered_map<std::string, std::string> cache;
    std::lock_guard<std::mutex> lk(m);
    auto it = cache.find(path);
    if (it != cache.end()) return it->second;
    std::string out = root;
    size_t i = root.size();
    while (i < path.size()) {
        size_t j = path.find('/', i + 1);
        if (j == std::string::npos) j = path.size();
        std::string part = path.substr(i + 1, j - i - 1);  // path[i] is '/'
        std::string next = out + "/" + part;
        if (!part.empty() && stat(next.c_str(), &st) != 0)
            if (DIR* d = opendir(out.c_str())) {
                while (dirent* e = readdir(d))
                    if (!strcasecmp(e->d_name, part.c_str())) {
                        next = out + "/" + e->d_name;
                        break;
                    }
                closedir(d);
            }
        out = next;
        i = j;
    }
    cache[path] = out;
    return out;
}

// the path below /vol/content ("" for other volumes)
std::string content_rel(const std::string& guest) {
    if (guest.compare(0, 13, "/vol/content/") == 0) return guest.substr(13);
    if (!guest.empty() && guest[0] != '/') return guest;  // relative to the cwd (/vol/content)
    return "";
}

std::string host_path(const std::string& guest) {
    std::string rel = content_rel(guest);
    if (!rel.empty()) {
        std::string f = packs::content_file(rel);
        if (!f.empty()) return f;
    }
    std::string r = host_path_exact(guest);
    const std::string& g = config::game_dir;
    if (r.compare(0, g.size(), g) == 0 && guest.compare(0, 9, "/vol/save") != 0) r = case_insensitive(g, r);
    struct stat st;
    if (!rel.empty() && stat(r.c_str(), &st) != 0) {  // a folder only mod packs have
        std::string d = packs::content_dir(rel);
        if (!d.empty()) return d;
    }
    return r;
}

std::string host_path_exact(const std::string& guest) {
    std::string p = guest;
    auto map = [&](const char* prefix, const std::string& root) -> bool {
        size_t n = strlen(prefix);
        if (p.compare(0, n, prefix) == 0) {
            p = root + p.substr(n);
            return true;
        }
        return false;
    };
    if (map("/vol/content", config::game_dir + "/content")) return p;
    if (map("/vol/code", config::game_dir + "/code")) return p;
    if (map("/vol/meta", config::game_dir + "/meta")) return p;
    if (map("/vol/save", config::save_dir)) return p;
    if (map("/vol/storage_mlc01", config::save_dir + "/mlc")) return p;
    if (!p.empty() && p[0] != '/') return config::game_dir + "/content/" + p;  // relative to cwd (/vol/content)
    return config::game_dir + p;
}

// 0777 under the umask (Android: 0770 + the folder's setgid group), like the app's Java side: another app holding
// the storage group (a sync tool, issue #70) can write into the save folders
void make_parent_dirs(const std::string& path) {
    for (size_t i = 1; i < path.size(); i++)
        if (path[i] == '/') mkdir(path.substr(0, i).c_str(), 0777);
}

void own_file_for_writing(const std::string& hp) {
    if (access(hp.c_str(), F_OK) != 0 || access(hp.c_str(), W_OK) == 0) return;
    std::string bytes;
    FILE* in = fopen(hp.c_str(), "rb");
    if (!in) {  // not even readable: never swap it for an empty file
        LOG("[fs] %s is another app's file this app can neither read nor write", hp.c_str());
        return;
    }
    char buf[65536];
    for (size_t n; (n = fread(buf, 1, sizeof buf, in)) > 0;) bytes.append(buf, n);
    bool read_ok = !ferror(in);
    fclose(in);
    if (!read_ok) return;
    std::string tmp = hp + ".own";
    FILE* out = fopen(tmp.c_str(), "wb");
    if (!out) return;
    bool ok = fwrite(bytes.data(), 1, bytes.size(), out) == bytes.size() && fflush(out) == 0 && fsync(fileno(out)) == 0;
    ok = fclose(out) == 0 && ok && rename(tmp.c_str(), hp.c_str()) == 0;
    if (ok) {
        if (size_t slash = hp.rfind('/'); slash != std::string::npos)
            if (int d = open(hp.substr(0, slash).c_str(), O_RDONLY | O_DIRECTORY); d >= 0) { fsync(d); close(d); }
    } else unlink(tmp.c_str());
    LOG("[fs] %s was not writable (another app's file): %s", hp.c_str(), ok ? "replaced by an own copy" : "could not replace it");
}

void fill_stat(uint32_t out, const struct stat& st) {
    memset(mem::ptr(out), 0, 0x64);
    bool dir = S_ISDIR(st.st_mode);
    st32(out + 0x00, dir ? 0x80000000u : 0x01000000u);
    st32(out + 0x04, 0x666);
    st32(out + 0x10, dir ? 0 : (uint32_t)st.st_size);
    st32(out + 0x14, dir ? 0 : (uint32_t)st.st_size);
}

int32_t open_file(const std::string& gpath, const std::string& mode, uint32_t out_handle) {
    std::string final_host, part, m = mode;
    if (m.find('b') == std::string::npos) m += "b";
    FILE* f = nullptr;
    int32_t err = FS_OK;
    {
        BlockingScope b;
        std::string hp = host_path(gpath);
        struct stat st;
        if (stat(hp.c_str(), &st) == 0 && S_ISDIR(st.st_mode)) return FS_NOT_FILE;
        const bool writable = mode.find_first_of("wa+") != std::string::npos;
        const bool save = gpath.rfind("/vol/save/", 0) == 0;
        if (writable) {
            make_parent_dirs(hp);
            if (!save) own_file_for_writing(hp);
        }
        if (writable && save) {
            fast_scene::stop();
            unlink((hp + ".own").c_str());
            if ((part = prepare_temp(final_host = hp, mode[0] != 'w')).empty()) {
                note_save_failure(final_host);
                return FS_ACCESS_ERROR;
            }
            hp = part;
        }
        if (save && !writable && gpath.ends_with("/data00.bin")) kept_saves::reads_save();
        f = fopen(hp.c_str(), m.c_str());
        TRACE("[fs] open %s (%s) -> %s", gpath.c_str(), mode.c_str(), f ? "ok" : "not found");
        if (!f) { unlink(part.c_str()); note_save_failure(final_host); err = FS_NOT_FOUND; }
        // a written file (the saves): group read/write plus read for others, so a sync tool's copy of it stays readable
        // for this app (issue #70; no other app can enter files/ anyway)
        else if (writable && fstat(fileno(f), &st) == 0 && st.st_uid == getuid() && (st.st_mode & 0664) != 0664)
            fchmod(fileno(f), (st.st_mode & 07777) | 0664);
    }
    if (err != FS_OK) return err;
    std::lock_guard<std::mutex> lk(g_fs_mutex);
    uint32_t h = g_next_handle++;
    auto of = std::make_shared<OpenFile>();
    of->f = f;
    of->path = gpath;
    of->mode = m;
    of->final_host = final_host;
    of->part = part;
    g_files[h] = std::move(of);
    st32(out_handle, h);
    return FS_OK;
}

std::shared_ptr<OpenFile> file_entry(uint32_t h) {
    std::lock_guard<std::mutex> lk(g_fs_mutex);
    auto it = g_files.find(h);
    return it == g_files.end() ? nullptr : it->second;
}

std::shared_ptr<OpenDir> dir_entry(uint32_t h) {
    std::lock_guard<std::mutex> lk(g_fs_mutex);
    auto it = g_dirs.find(h);
    return it == g_dirs.end() ? nullptr : it->second;
}

int32_t stat_path(const std::string& gpath, uint32_t out) {
    struct stat st;
    int rc;
    {
        BlockingScope b;
        std::string hp = host_path(gpath);
        rc = stat(hp.c_str(), &st);
    }
    if (rc != 0) return FS_NOT_FOUND;
    fill_stat(out, st);
    return FS_OK;
}

int32_t open_dir(const std::string& gpath, uint32_t out_handle) {
    std::string hp;
    std::vector<packs::DirEntry> extra;
    DIR* d = nullptr;
    int32_t err = FS_OK;
    {
        BlockingScope b;
        hp = host_path(gpath);
        std::string rel = content_rel(gpath);
        while (!rel.empty() && rel.back() == '/') rel.pop_back();
        extra = gpath == "/vol/content" || gpath == "/vol/content/" ? packs::content_entries("")
              : rel.empty() ? std::vector<packs::DirEntry>{} : packs::content_entries(rel);
        d = opendir(hp.c_str());
        TRACE("[fs] opendir %s -> %s", gpath.c_str(), d ? "ok" : extra.empty() ? "not found" : "mod packs only");
        struct stat st;
        if (!d && extra.empty()) err = stat(hp.c_str(), &st) == 0 && !S_ISDIR(st.st_mode) ? FS_NOT_DIR : FS_NOT_FOUND;
    }
    if (err != FS_OK) return err;
    std::lock_guard<std::mutex> lk(g_fs_mutex);
    uint32_t h = g_next_handle++;
    auto od = std::make_shared<OpenDir>();
    od->d = d;
    od->path = hp;
    od->gpath = gpath;
    od->extra = std::move(extra);
    g_dirs[h] = std::move(od);
    st32(out_handle, h);
    return FS_OK;
}

int32_t do_make_dir(uint32_t client, const std::string& path) {
    std::string resolved = resolve_guest(client, path);
    BlockingScope b;
    std::string hp = host_path(resolved);
    while (hp.size() > 1 && hp.back() == '/') hp.pop_back();
    struct stat st;
    if (stat(hp.c_str(), &st) == 0) return FS_EXISTS;
    if (mkdir(hp.c_str(), 0777) == 0) return FS_OK;
    return errno == EEXIST ? FS_EXISTS : errno == ENOENT ? FS_NOT_FOUND : errno == ENOTDIR ? FS_NOT_DIR : FS_ACCESS_ERROR;
}

int32_t do_change_dir(uint32_t client, const std::string& path) {
    std::string resolved = resolve_guest(client, path);
    {
        std::lock_guard<std::mutex> lk(g_fs_mutex);
        g_clients[client].cwd = resolved;
    }
    return FS_OK;
}

int32_t do_get_cwd(uint32_t client, uint32_t out, int32_t maxLen) {
    if (!out || maxLen < 0) return FS_ACCESS_ERROR;
    std::string cwd = client_cwd(client);
    if (cwd.back() != '/') cwd += '/';
    memset(mem::ptr(out), 0, (size_t)maxLen);
    memcpy(mem::ptr(out), cwd.data(), cwd.size() < (size_t)maxLen ? cwd.size() : (size_t)maxLen);
    return FS_OK;
}

}  // namespace

extern "C" void imp_coreinit_OSSendMessage(Cpu* c);

bool cmd_ok(uint32_t cmdBlock) {
    if (!cmdBlock) return false;
    uint32_t status = ld32(((cmdBlock + 0x3F) & ~0x3Fu) + 0x93C);
    return status == 0x0D900A21 || status == 0x0D900A24;
}

void ret_cmd(Cpu* c, uint32_t cmdBlock, uint32_t v) {
    st32(((cmdBlock + 0x3F) & ~0x3Fu) + 0x93C, 0x0D900A24);
    ret(c, v);
}

bool async_delivery_ok(uint32_t client, uint32_t cmdBlock, uint32_t params) {
    if (!client || !cmdBlock || !params) return false;
    if (!cmd_ok(cmdBlock)) return false;
    uint32_t callback = ld32(params);
    uint32_t queue = ld32(params + 8);
    return (callback != 0) != (queue != 0);
}

int32_t complete_async(Cpu* c, uint32_t client, uint32_t cmdBlock, uint32_t params, int32_t status) {
    uint32_t callback = ld32(params);
    uint32_t context = ld32(params + 4);
    uint32_t queue = ld32(params + 8);
    uint32_t ar = ((cmdBlock + 0x3F) & ~0x3Fu) + 0x96C;
    st32(ar, callback);
    st32(ar + 4, context);
    st32(ar + 8, queue);
    st32(ar + 0xC, ar);
    st32(ar + 0x10, client);
    st32(ar + 0x14, cmdBlock);
    st32(ar + 0x18, 8);
    st32(ar + 0x1C, client);
    st32(ar + 0x20, cmdBlock);
    st32(ar + 0x24, (uint32_t)status);
    st32(((cmdBlock + 0x3F) & ~0x3Fu) + 0x93C, 0x0D900A24);
    if (queue) {
        uint32_t s3 = c->r[3], s4 = c->r[4], s5 = c->r[5];
        c->r[3] = queue;
        c->r[4] = ar + 0xC;
        c->r[5] = 1;
        imp_coreinit_OSSendMessage(c);
        c->r[3] = s3;
        c->r[4] = s4;
        c->r[5] = s5;
    } else if (callback) {
        guest_call(c, callback, {client, cmdBlock, (uint32_t)status, context});
    }
    return 0;
}

int32_t do_get_pos_file(uint32_t, uint32_t handle, uint32_t out) {
    auto of = file_entry(handle);
    if (!of) return -0x400;
    if (!out) return FS_ACCESS_ERROR;
    std::lock_guard<std::mutex> lk(of->io_mu);
    if (!of->f) return -0x400;
    long pos = ftello(of->f);
    if (pos < 0) return FS_ACCESS_ERROR;
    st32(out, (uint32_t)pos);
    return FS_OK;
}

int32_t do_rewind_dir(uint32_t, uint32_t handle) {
    auto od = dir_entry(handle);
    if (!od) return -0x400;
    std::lock_guard<std::mutex> lk(od->io_mu);
    if (od->d) rewinddir(od->d);
    od->read = 0;
    od->extraPos = 0;
    od->seen.clear();
    return FS_OK;
}

// ---------------------------------------------------------------- FS
HLE(coreinit, FSInit) {
    static std::once_flag once;
    std::call_once(once, [] {
        std::error_code ec;
        for (auto it = std::filesystem::recursive_directory_iterator(config::save_dir, ec); it != std::filesystem::recursive_directory_iterator(); it.increment(ec))
            if (hidden(it->path().filename().string())) std::filesystem::remove(it->path(), ec);
        static const std::string languages = "\"ja\",\r\n\"en\",\r\n\"fr\",\r\n\"de\",\r\n\"it\",\r\n\"es\",\r\n\"zh\",\r\n\"ko\",\r\n\"nl\",\r\n\"pt\",\r\n\"ru\",\r\n\"zh\",\r\n";
        std::string lang = host_path("/vol/storage_mlc01/sys/title/0005001b/1005c000/content/language.txt");
        std::string have;
        if (FILE* f = fopen(lang.c_str(), "rb")) {
            char buf[256];
            for (size_t n; (n = fread(buf, 1, sizeof(buf), f)) > 0 && have.size() <= languages.size();) have.append(buf, n);
            fclose(f);
        }
        if (have != languages) {
            make_parent_dirs(lang);
            if (FILE* f = fopen(lang.c_str(), "wb")) {
                fwrite(languages.data(), 1, languages.size(), f);
                fclose(f);
            }
        }
    });
}
HLE(coreinit, FSShutdown) {}
HLE(coreinit, FSAddClient) {
    uint32_t client = arg(c, 0);
    if (!client) { ret(c, (uint32_t)-0x400); return; }
    std::lock_guard<std::mutex> lk(g_fs_mutex);
    ClientState& st = g_clients[client];
    if (st.registered) { ret(c, (uint32_t)-0x400); return; }
    st = ClientState{};
    st.registered = true;
    ret(c, 0);
}
HLE(coreinit, FSDelClient) {
    if (!arg(c, 0)) { ret(c, (uint32_t)-0x400); return; }
    std::lock_guard<std::mutex> lk(g_fs_mutex);
    g_clients.erase(arg(c, 0));
    ret(c, 0);
}
HLE(coreinit, FSInitCmdBlock) {
    if (!arg(c, 0)) return;
    memset(mem::ptr(arg(c, 0)), 0, 0xA80);
    st32(((arg(c, 0) + 0x3F) & ~0x3Fu) + 0x93C, 0x0D900A21);
    st8(((arg(c, 0) + 0x3F) & ~0x3Fu) + 0x9E8, 0x10);
    st32(((arg(c, 0) + 0x3F) & ~0x3Fu) + 0x9F8, arg(c, 0));
}
HLE(coreinit, FSSetCmdPriority) {
    if (!cmd_ok(arg(c, 0)) || arg(c, 1) >= 0x20) { ret(c, (uint32_t)-0x400); return; }
    st8(((arg(c, 0) + 0x3F) & ~0x3Fu) + 0x9E8, (uint8_t)arg(c, 1));
    ret(c, 0);
}
HLE(coreinit, FSSetStateChangeNotification) {}
HLE(coreinit, FSGetVolumeState) { ret(c, 1); }  // FS_VOLSTATE_READY
HLE(coreinit, FSGetLastError) { ret(c, 0); }
HLE(coreinit, FSGetLastErrorCodeForViewer) { ret(c, 0); }
HLE(coreinit, FSUnmount) { if (!arg(c, 0) || !cmd_ok(arg(c, 1))) { ret(c, 0); return; } ret_cmd(c, arg(c, 1), 0); }
HLE(coreinit, FSGetCwd) { if (!arg(c, 0) || !cmd_ok(arg(c, 1))) { ret(c, 0); return; } ret_cmd(c, arg(c, 1), (uint32_t)do_get_cwd(arg(c, 0), arg(c, 2), (int32_t)arg(c, 3))); }
HLE(coreinit, FSGetCwdAsync) {
    if (!async_delivery_ok(arg(c, 0), arg(c, 1), arg(c, 5))) { ret(c, (uint32_t)-0x400); return; }
    int32_t s = do_get_cwd(arg(c, 0), arg(c, 2), (int32_t)arg(c, 3));
    ret(c, (uint32_t)complete_async(c, arg(c, 0), arg(c, 1), arg(c, 5), s));
}
HLE(coreinit, FSChangeDir) { if (!arg(c, 0) || !cmd_ok(arg(c, 1)) || !arg(c, 2)) { ret(c, 0); return; } ret_cmd(c, arg(c, 1), (uint32_t)do_change_dir(arg(c, 0), mem::read_cstr(arg(c, 2)))); }
HLE(coreinit, FSChangeDirAsync) {
    if (!async_delivery_ok(arg(c, 0), arg(c, 1), arg(c, 4)) || !arg(c, 2)) { ret(c, (uint32_t)-0x400); return; }
    int32_t s = do_change_dir(arg(c, 0), mem::read_cstr(arg(c, 2)));
    ret(c, (uint32_t)complete_async(c, arg(c, 0), arg(c, 1), arg(c, 4), s));
}
HLE(coreinit, FSMakeDir) { if (!arg(c, 0) || !cmd_ok(arg(c, 1)) || !arg(c, 2)) { ret(c, 0); return; } ret_cmd(c, arg(c, 1), (uint32_t)do_make_dir(arg(c, 0), mem::read_cstr(arg(c, 2)))); }
HLE(coreinit, FSMakeDirAsync) {
    if (!async_delivery_ok(arg(c, 0), arg(c, 1), arg(c, 4)) || !arg(c, 2)) { ret(c, (uint32_t)-0x400); return; }
    int32_t s = do_make_dir(arg(c, 0), mem::read_cstr(arg(c, 2)));
    ret(c, (uint32_t)complete_async(c, arg(c, 0), arg(c, 1), arg(c, 4), s));
}
HLE(coreinit, FSGetPosFile) { if (!arg(c, 0) || !cmd_ok(arg(c, 1))) { ret(c, 0); return; } ret_cmd(c, arg(c, 1), (uint32_t)do_get_pos_file(arg(c, 0), arg(c, 2), arg(c, 3))); }
HLE(coreinit, FSGetPosFileAsync) {
    if (!async_delivery_ok(arg(c, 0), arg(c, 1), arg(c, 5))) { ret(c, (uint32_t)-0x400); return; }
    int32_t s = do_get_pos_file(arg(c, 0), arg(c, 2), arg(c, 3));
    ret(c, (uint32_t)complete_async(c, arg(c, 0), arg(c, 1), arg(c, 5), s));
}
HLE(coreinit, FSRewindDir) { if (!arg(c, 0) || !cmd_ok(arg(c, 1))) { ret(c, 0); return; } ret_cmd(c, arg(c, 1), (uint32_t)do_rewind_dir(arg(c, 0), arg(c, 2))); }
HLE(coreinit, FSRewindDirAsync) {
    if (!async_delivery_ok(arg(c, 0), arg(c, 1), arg(c, 4))) { ret(c, (uint32_t)-0x400); return; }
    int32_t s = do_rewind_dir(arg(c, 0), arg(c, 2));
    ret(c, (uint32_t)complete_async(c, arg(c, 0), arg(c, 1), arg(c, 4), s));
}

HLE(coreinit, FSOpenFile) {
    if (!arg(c, 0) || !cmd_ok(arg(c, 1)) || !arg(c, 2) || !arg(c, 3) || !arg(c, 4)) { ret(c, 0); return; }
    uint32_t client = arg(c, 0);
    int32_t s = open_file(resolve_guest(client, mem::read_cstr(arg(c, 2))), mem::read_cstr(arg(c, 3)), arg(c, 4));
    ret_cmd(c, arg(c, 1), (uint32_t)s);
}

HLE(coreinit, FSCloseFile) {
    if (!arg(c, 0) || !cmd_ok(arg(c, 1))) { ret(c, 0); return; }
    std::shared_ptr<OpenFile> of;
    int32_t status = -0x400;
    {
        std::lock_guard<std::mutex> lk(g_fs_mutex);
        auto it = g_files.find(arg(c, 2));
        if (it != g_files.end()) { of = std::move(it->second); g_files.erase(it); status = FS_OK; g_committing += !of->final_host.empty(); }
    }
    if (status == FS_OK) {
        BlockingScope b;
        bool ok = false;
        {
            std::lock_guard<std::mutex> flk(of->io_mu);
            FILE* f = of->f;
            of->f = nullptr;
            ok = !of->failed && f && (of->final_host.empty() || (fflush(f) == 0 && fsync(fileno(f)) == 0));
            ok = f && fclose(f) == 0 && ok;
        }
        if (!of->final_host.empty() && ok && rename(of->part.c_str(), of->final_host.c_str()) == 0) {
            if (int d = open(of->final_host.substr(0, of->final_host.rfind('/')).c_str(), O_RDONLY | O_DIRECTORY); d >= 0) { fsync(d); close(d); }
            kept_saves::written();
        } else if (!of->final_host.empty()) {
            unlink(of->part.c_str());
            LOG("[fs] writing %s failed; the save is unchanged", of->final_host.c_str());
            note_save_failure(of->final_host);
            status = FS_MEDIA_ERROR;
        }
        if (!of->final_host.empty()) {
            std::lock_guard<std::mutex> lk(g_fs_mutex);
            g_committing--;
            g_last_commit = std::chrono::steady_clock::now();
        }
    }
    ret_cmd(c, arg(c, 1), (uint32_t)status);
}

uint32_t do_read_into(uint32_t handle, uint32_t dst, size_t bytes) {
    if (dst && ((uint64_t)bytes > 0x100000000ull || (uint64_t)dst > 0x100000000ull - bytes)) return 0;
    auto of = file_entry(handle);
    if (!of) return 0;
    size_t n = 0;
    {
        BlockingScope b;
        std::lock_guard<std::mutex> flk(of->io_mu);
        if (!of->f) return 0;
        if (!dst) {
            char buf[8192];
            for (size_t got; n < bytes && (got = fread(buf, 1, bytes - n < sizeof buf ? bytes - n : sizeof buf, of->f)) > 0;) n += got;
            return (uint32_t)n;
        }
        platform::touch(mem::ptr(dst), bytes);
        n = fread(mem::ptr(dst), 1, bytes, of->f);
        one_picture::after_read(of->path, mem::ptr(dst), n);
        memw::mark(dst, (uint32_t)n);
    }
    return (uint32_t)n;
}

int32_t do_read_with_pos(uint32_t, uint32_t handle, uint32_t dst, size_t bytes, uint32_t pos, uint32_t size) {
    if (dst && ((uint64_t)bytes > 0x100000000ull || (uint64_t)dst > 0x100000000ull - bytes)) return -0x400;
    auto of = file_entry(handle);
    if (!of) return -0x400; if (!size) return 0;
    size_t done = 0;
    {
        BlockingScope b;
        std::lock_guard<std::mutex> flk(of->io_mu);
        if (!of->f) return -0x400;
        int fd = fileno(of->f);
        while (done < bytes) {
            char buf[8192]; void* out = dst ? (void*)(mem::ptr(dst) + done) : (void*)buf;
            size_t want = dst ? bytes - done : bytes - done < sizeof buf ? bytes - done : sizeof buf;
            ssize_t n;
            do n = pread(fd, out, want, (off_t)(pos + done)); while (n < 0 && errno == EINTR);
            if (n <= 0) break; done += (size_t)n;
        }
        if (dst && done && !pos) one_picture::after_read(of->path, mem::ptr(dst), done);
        if (dst && done) memw::mark(dst, (uint32_t)done);
        fseeko(of->f, (off_t)(pos + done), SEEK_SET);
    }
    return (int32_t)(done / size);
}

HLE(coreinit, FSReadFile) {
    if (!arg(c, 0) || !cmd_ok(arg(c, 1))) { ret(c, 0); return; }
    uint32_t dst = arg(c, 2), size = arg(c, 3), count = arg(c, 4);
    if ((uint64_t)size * count >= 0x80000000 || ((dst & 63) && size && count)) { ret(c, 0); return; }
    if (!file_entry(arg(c, 5))) { ret_cmd(c, arg(c, 1), (uint32_t)-0x400); return; }
    if (!size) { ret_cmd(c, arg(c, 1), 0); return; }
    ret_cmd(c, arg(c, 1), do_read_into(arg(c, 5), dst, (size_t)size * count) / size);
}

HLE(coreinit, FSReadFileWithPos) {
    if (!arg(c, 0) || !cmd_ok(arg(c, 1))) { ret(c, 0); return; }
    uint32_t dst = arg(c, 2), size = arg(c, 3), count = arg(c, 4), pos = arg(c, 5), handle = arg(c, 6);
    if ((uint64_t)size * count >= 0x80000000 || ((dst & 63) && size && count)) { ret(c, 0); return; }
    ret_cmd(c, arg(c, 1), (uint32_t)do_read_with_pos(arg(c, 0), handle, dst, (size_t)size * count, pos, size));
}

HLE(coreinit, FSReadFileWithPosAsync) {
    uint32_t params = ld32(c->r[1] + 12);
    if (!async_delivery_ok(arg(c, 0), arg(c, 1), params)) { ret(c, (uint32_t)-0x400); return; }
    uint32_t dst = arg(c, 2), size = arg(c, 3), count = arg(c, 4), pos = arg(c, 5), handle = arg(c, 6);
    if ((uint64_t)size * count >= 0x80000000 || ((dst & 63) && size && count)) { ret(c, (uint32_t)-0x400); return; }
    int32_t s = do_read_with_pos(arg(c, 0), handle, dst, (size_t)size * count, pos, size);
    ret(c, (uint32_t)complete_async(c, arg(c, 0), arg(c, 1), params, s));
}

HLE(coreinit, FSWriteFile) {
    if (!arg(c, 0) || !cmd_ok(arg(c, 1))) { ret(c, 0); return; }
    uint32_t src = arg(c, 2), size = arg(c, 3), count = arg(c, 4);
    uint64_t total64 = (uint64_t)size * count;
    if (total64 >= 0x80000000 || ((src & 63) && size && count) || (src && (uint64_t)src > 0x100000000ull - total64)) { ret(c, 0); return; }
    auto of = file_entry(arg(c, 5));
    if (!of) { ret_cmd(c, arg(c, 1), (uint32_t)-0x400); return; }
    size_t total = (size_t)size * count;
    size_t n = 0;
    int32_t err = 0;
    {
        BlockingScope b;
        std::lock_guard<std::mutex> flk(of->io_mu);
        if (!of->f) err = -0x400;
        else if ((fcntl(fileno(of->f), F_GETFL) & O_ACCMODE) == O_RDONLY) err = FS_ACCESS_ERROR;
        else if (size) {
            if (src) {
                std::vector<uint8_t> own = one_picture::for_file(of->path, mem::ptr(src), total);
                platform::touch(mem::ptr(src), total);
                n = fwrite(own.empty() ? mem::ptr(src) : own.data(), 1, total, of->f);
            } else {
                static const char zeros[8192] = {};
                while (n < total) {
                    size_t w = fwrite(zeros, 1, total - n < sizeof zeros ? total - n : sizeof zeros, of->f);
                    if (!w) break;
                    n += w;
                }
            }
            bool flushed = fflush(of->f) == 0;
            if (n != total || !flushed) of->failed = true;
        }
    }
    if (err) { ret_cmd(c, arg(c, 1), (uint32_t)err); return; }
    if (!size) { ret_cmd(c, arg(c, 1), 0); return; }
    ret_cmd(c, arg(c, 1), (uint32_t)(n / size));
}

HLE(coreinit, FSSetPosFile) {
    if (!arg(c, 0) || !cmd_ok(arg(c, 1))) { ret(c, 0); return; }
    auto of = file_entry(arg(c, 2));
    if (!of) { ret_cmd(c, arg(c, 1), (uint32_t)-0x400); return; }
    std::lock_guard<std::mutex> flk(of->io_mu);
    if (!of->f) { ret_cmd(c, arg(c, 1), (uint32_t)-0x400); return; }
    int32_t s = fseek(of->f, arg(c, 3), SEEK_SET) == 0 ? FS_OK : FS_ACCESS_ERROR;
    ret_cmd(c, arg(c, 1), (uint32_t)s);
}

HLE(coreinit, FSGetStat) {
    if (!arg(c, 0) || !cmd_ok(arg(c, 1))) { ret(c, 0); return; }
    uint32_t client = arg(c, 0);
    int32_t s = stat_path(resolve_guest(client, mem::read_cstr(arg(c, 2))), arg(c, 3));
    ret_cmd(c, arg(c, 1), (uint32_t)s);
}

HLE(coreinit, FSGetStatFile) {
    if (!arg(c, 0) || !cmd_ok(arg(c, 1))) { ret(c, 0); return; }
    auto of = file_entry(arg(c, 2));
    struct stat st;
    int rc = -1;
    if (of) {
        BlockingScope b;
        std::lock_guard<std::mutex> flk(of->io_mu);
        if (of->f) rc = fstat(fileno(of->f), &st);
    }
    if (rc != 0) {
        ret_cmd(c, arg(c, 1), (uint32_t)FS_NOT_FOUND);
        return;
    }
    fill_stat(arg(c, 3), st);
    ret_cmd(c, arg(c, 1), FS_OK);
}

HLE(coreinit, FSOpenDir) {
    if (!arg(c, 0) || !cmd_ok(arg(c, 1)) || !arg(c, 2) || !arg(c, 3)) { ret(c, 0); return; }
    uint32_t client = arg(c, 0);
    int32_t s = open_dir(resolve_guest(client, mem::read_cstr(arg(c, 2))), arg(c, 3));
    ret_cmd(c, arg(c, 1), (uint32_t)s);
}

HLE(coreinit, FSReadDir) {
    if (!arg(c, 0) || !cmd_ok(arg(c, 1))) { ret(c, 0); return; }
    uint32_t out = arg(c, 3);
    struct stat st{};
    std::string name;
    int32_t status = FS_END;
    auto od = dir_entry(arg(c, 2));
    if (!od) {
        status = -0x400;
    } else {
        BlockingScope b;
        std::lock_guard<std::mutex> dlk(od->io_mu);
        auto lower = [](std::string s) {
            for (char& ch : s) ch = (char)tolower((unsigned char)ch);
            return s;
        };
        struct dirent* de;
        while (od->d && (de = readdir(od->d))) {
            if (hidden(de->d_name)) continue;
            if (stat((od->path + "/" + de->d_name).c_str(), &st) != 0) continue;
            if (!od->extra.empty()) {
                od->seen.push_back(lower(de->d_name));
                for (auto& e : od->extra)
                    if (lower(e.name) == od->seen.back()) stat(e.host.c_str(), &st);
            }
            name = de->d_name;
            od->read++;
            status = FS_OK;
            break;
        }
        while (status != FS_OK && od->extraPos < od->extra.size()) {
            const packs::DirEntry& e = od->extra[od->extraPos++];
            if (std::find(od->seen.begin(), od->seen.end(), lower(e.name)) != od->seen.end()) continue;
            if (stat(e.host.c_str(), &st) != 0) continue;
            name = e.name;
            od->read++;
            status = FS_OK;
            break;
        }
    }
    if (status == FS_OK) {
        fill_stat(out, st);
        mem::write_cstr(out + 0x64, name.c_str(), 256);
    }
    ret_cmd(c, arg(c, 1), (uint32_t)status);
}

HLE(coreinit, FSCloseDir) {
    if (!arg(c, 0) || !cmd_ok(arg(c, 1))) { ret(c, 0); return; }
    std::shared_ptr<OpenDir> od;
    {
        std::lock_guard<std::mutex> lk(g_fs_mutex);
        auto it = g_dirs.find(arg(c, 2));
        if (it != g_dirs.end()) {
            od = std::move(it->second);
            g_dirs.erase(it);
        }
    }
    if (od) {
        BlockingScope b;
        std::lock_guard<std::mutex> dlk(od->io_mu);
        if (od->d) {
            closedir(od->d);
            od->d = nullptr;
        }
    }
    ret_cmd(c, arg(c, 1), od ? FS_OK : (uint32_t)-0x400);
}

// ---------------------------------------------------------------- nn_save
// Saves live in <save dir>/<account slot or "common">/<path>
static std::string save_path(uint32_t slot, const std::string& p) {
    std::string base = slot == 0xFF ? "/vol/save/common" : "/vol/save/user";
    return base + (p.empty() || p[0] == '/' ? "" : "/") + p;
}

static bool g_save_initialized = false;

static bool save_slot_arg(Cpu* c, int idx, uint32_t& slot) {
    slot = arg(c, idx) & 0xFF;
    std::lock_guard<std::mutex> lk(g_fs_mutex);
    if (slot == 0xFF || (slot == 1 && g_save_initialized)) return true;
    ret(c, FS_NOT_FOUND);
    return false;
}
static void save_flush_files(const std::string& prefix) {
    std::vector<std::shared_ptr<OpenFile>> list;
    {
        std::lock_guard<std::mutex> lk(g_fs_mutex);
        for (auto& kv : g_files)
            if (kv.second->path.rfind(prefix, 0) == 0) list.push_back(kv.second);
    }
    for (auto& of : list) {
        std::lock_guard<std::mutex> flk(of->io_mu);
        if (of->f) fflush(of->f);
    }
}

HLE(nn_save, SAVEInit) {
    std::lock_guard<std::mutex> lk(g_fs_mutex);
    make_parent_dirs(host_path("/vol/save/common/x"));
    make_parent_dirs(host_path("/vol/save/user/x"));
    g_save_initialized = true;
    ret(c, 0);
}
HLE(nn_save, SAVEShutdown) {
    save_flush_files("/vol/save");
    std::lock_guard<std::mutex> lk(g_fs_mutex);
    g_save_initialized = false;
    ret(c, 0);
}
HLE(nn_save, SAVEInitSaveDir) {
    uint32_t slot;
    if (!save_slot_arg(c, 0, slot)) return;
    make_parent_dirs(host_path(save_path(slot, "x")));
    ret(c, 0);
}
HLE(nn_save, SAVEFlushQuota) {
    uint32_t slot;
    if (!save_slot_arg(c, 2, slot)) return;
    save_flush_files(slot == 0xFF ? "/vol/save/common" : "/vol/save/user");
    ret(c, 0);
}
HLE(nn_save, SAVEOpenFile) {
    uint32_t slot;
    if (!save_slot_arg(c, 2, slot)) return;
    ret(c, open_file(save_path(slot, mem::read_cstr(arg(c, 3))), mem::read_cstr(arg(c, 4)), arg(c, 5)));
}
HLE(nn_save, SAVEGetStat) {
    uint32_t slot;
    if (!save_slot_arg(c, 2, slot)) return;
    ret(c, stat_path(save_path(slot, mem::read_cstr(arg(c, 3))), arg(c, 4)));
}
HLE(nn_save, SAVEOpenDir) {
    uint32_t slot;
    if (!save_slot_arg(c, 2, slot)) return;
    std::string gp = save_path(slot, mem::read_cstr(arg(c, 3)));
    make_parent_dirs(host_path(gp) + "/");
    ret(c, open_dir(gp, arg(c, 4)));
}

static int save_writes_locked() {
    int n = g_committing;
    for (auto& [h, f] : g_files) n += !f->final_host.empty();
    return n;
}

static bool save_busy_locked(std::chrono::steady_clock::time_point now) {
    if (save_writes_locked() > 0) return true;
    return g_last_commit.time_since_epoch().count() && now - g_last_commit < std::chrono::milliseconds(500);
}

int fs_save_failures() { return g_save_failures; }

bool fs_save_busy(std::chrono::steady_clock::time_point now) {
    std::lock_guard<std::mutex> lk(g_fs_mutex);
    return save_busy_locked(now);
}

bool fs_save_write_holds(std::chrono::steady_clock::time_point now) {
    static std::chrono::steady_clock::time_point since, seen;
    static bool open = false;
    std::lock_guard<std::mutex> lk(g_fs_mutex);
    if (!save_busy_locked(now)) {
        open = false;
        return false;
    }
    if (!open || now - seen > std::chrono::seconds(1)) {
        open = true;
        since = now;
    }
    seen = now;
    return now - since < std::chrono::seconds(10);
}

// ---------------------------------------------------------------- save states: open files
#include <algorithm>
#include <vector>

void fs_ss_save(ss::Writer& w) {
    std::lock_guard<std::mutex> lk(g_fs_mutex);
    w.u32(g_next_handle);
    std::vector<uint32_t> keys;
    for (auto& [h, f] : g_files) keys.push_back(h);
    std::sort(keys.begin(), keys.end());
    w.u32((uint32_t)keys.size());
    for (uint32_t h : keys) {
        OpenFile& f = *g_files[h];
        w.u32(h);
        w.str(f.path);
        w.str(f.mode);
        w.u64((uint64_t)ftello(f.f));
    }
    keys.clear();
    for (auto& [h, d] : g_dirs) keys.push_back(h);
    std::sort(keys.begin(), keys.end());
    w.u32((uint32_t)keys.size());
    for (uint32_t h : keys) {
        w.u32(h);
        w.str(g_dirs[h]->gpath);
        w.u32(g_dirs[h]->read);
    }
    keys.clear();
    for (auto& [cl, st] : g_clients) keys.push_back(cl);
    std::sort(keys.begin(), keys.end());
    w.u32((uint32_t)keys.size());
    for (uint32_t cl : keys) {
        w.u32(cl);
        w.u32(g_clients[cl].registered ? 1 : 0);
        w.str(g_clients[cl].cwd);
    }
    w.u32(g_save_initialized ? 1 : 0);
}

void fs_ss_load(ss::Reader& r) {
    std::lock_guard<std::mutex> lk(g_fs_mutex);
    uint32_t next = r.u32();
    for (auto& [h, f] : g_files) {
        if (f->f) { fclose(f->f); f->f = nullptr; }
        unlink(f->part.c_str());
    }
    g_files.clear();
    for (auto& [h, d] : g_dirs)
        if (d->d) { closedir(d->d); d->d = nullptr; }
    g_dirs.clear();
    uint32_t n = r.u32();
    for (uint32_t i = 0; i < n && r.ok; i++) {
        uint32_t h = r.u32();
        std::string gp = r.str(), mode = r.str();
        uint64_t pos = r.u64();
        std::string host = host_path(gp), final_host, part;
        bool writer = mode.find_first_of("wa+") != std::string::npos;
        FILE* f = nullptr;
        if (writer && gp.rfind("/vol/save/", 0) == 0) {
            final_host = host;
            if (!(part = prepare_temp(host, false)).empty()) f = fopen(part.c_str(), "w+b");
            LOG("[savestate] %s was being written when the state was taken: the save on disk stays as it is", gp.c_str());
        } else {
            f = fopen(host.c_str(), writer ? "r+b" : "rb");
        }
        if (!f) { LOG("[savestate] cannot reopen %s", gp.c_str()); continue; }
        fseeko(f, (off_t)pos, SEEK_SET);
        auto of = std::make_shared<OpenFile>();
        of->f = f; of->path = gp; of->mode = mode; of->final_host = final_host; of->part = part; of->failed = !final_host.empty();
        g_files[h] = std::move(of);
    }
    n = r.u32();
    for (uint32_t i = 0; i < n && r.ok; i++) {
        uint32_t h = r.u32();
        std::string gp = r.str();
        uint32_t read = r.u32();
        std::string hp = host_path(gp), rel = content_rel(gp);
        while (!rel.empty() && rel.back() == '/') rel.pop_back();
        std::vector<packs::DirEntry> extra = gp == "/vol/content" || gp == "/vol/content/" ? packs::content_entries("")
                                           : rel.empty() ? std::vector<packs::DirEntry>{} : packs::content_entries(rel);
        DIR* d = opendir(hp.c_str());
        if (!d && extra.empty()) continue;
        auto od = std::make_shared<OpenDir>();
        od->d = d; od->path = hp; od->gpath = gp; od->extra = std::move(extra);
        auto lower = [](std::string s) {
            for (char& ch : s) ch = (char)tolower((unsigned char)ch);
            return s;
        };
        struct stat st;
        for (struct dirent* de; d && od->read < read && (de = readdir(d));) {
            if (hidden(de->d_name) || stat((hp + "/" + de->d_name).c_str(), &st) != 0) continue;
            if (!od->extra.empty()) od->seen.push_back(lower(de->d_name));
            od->read++;
        }
        while (od->read < read && od->extraPos < od->extra.size()) {
            const packs::DirEntry& e = od->extra[od->extraPos++];
            if (std::find(od->seen.begin(), od->seen.end(), lower(e.name)) != od->seen.end() || stat(e.host.c_str(), &st) != 0) continue;
            od->read++;
        }
        g_dirs[h] = std::move(od);
    }
    g_clients.clear();
    uint32_t nc = r.u32();
    for (uint32_t i = 0; i < nc && r.ok; i++) {
        uint32_t cl = r.u32();
        uint32_t reg = r.u32();
        std::string cwd = r.str();
        if (r.ok) g_clients[cl] = {reg != 0, cwd};
    }
    uint32_t save_init = r.u32();
    if (r.ok) g_save_initialized = save_init != 0;
    g_next_handle = std::max(g_next_handle, next);
}
