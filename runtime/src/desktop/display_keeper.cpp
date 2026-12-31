#ifdef __linux__
#include "display_keeper.h"

#include <X11/Xlib.h>
#include <X11/extensions/Xrandr.h>
#include <dlfcn.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <sys/wait.h>
#include <unistd.h>

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <utility>
#include <vector>

namespace desktop::display_keeper {
namespace {

constexpr const char* kName = "--keep-display";
constexpr int kReadyWithin = 3000;
int g_tell = -1;

struct Size {
    int width = 0, height = 0;
};

#define X11_FUNCTIONS(F) F(XOpenDisplay) F(XSync) F(XGrabServer) F(XUngrabServer) F(XSetErrorHandler)
#define XRANDR_FUNCTIONS(F) \
    F(XRRGetScreenResourcesCurrent) F(XRRFreeScreenResources) F(XRRGetCrtcInfo) F(XRRFreeCrtcInfo) F(XRRSetCrtcConfig) F(XRRSetScreenSize)

struct Library {
#define DECLARE(name) decltype(&::name) name = nullptr;
    X11_FUNCTIONS(DECLARE)
    XRANDR_FUNCTIONS(DECLARE)
#undef DECLARE
    bool load() {
        void* const x11 = dlopen("libX11.so.6", RTLD_NOW);
        void* const randr = dlopen("libXrandr.so.2", RTLD_NOW);
        if (!x11 || !randr) return false;
#define FIND(name) (name = (decltype(name))dlsym(from, #name)) &&
        void* from = x11;
        const bool one = X11_FUNCTIONS(FIND) true;
        from = randr;
        return one && XRANDR_FUNCTIONS(FIND) true;
#undef FIND
    }
};

struct Output {
    RRCrtc id;
    int x, y;
    Size size;
    RRMode mode;
    Rotation rotation;
    std::vector<RROutput> outputs;
};

struct Displays {
    int width = 0, height = 0, mm_width = 0, mm_height = 0;
    std::vector<Output> all;
};

Displays look(const Library& x, Display* d) {
    Displays now;
    const Window root = DefaultRootWindow(d);
    XRRScreenResources* const r = x.XRRGetScreenResourcesCurrent(d, root);
    if (!r) return now;
    for (int i = 0; i < r->ncrtc; i++) {
        XRRCrtcInfo* const c = x.XRRGetCrtcInfo(d, r, r->crtcs[i]);
        if (!c) continue;
        if (c->mode) now.all.push_back({r->crtcs[i], c->x, c->y, {(int)c->width, (int)c->height}, c->mode, c->rotation, {c->outputs, c->outputs + c->noutput}});
        x.XRRFreeCrtcInfo(c);
    }
    x.XRRFreeScreenResources(r);
    return now;
}

// a display with another size than the game's was set by the player meanwhile and stays
void put_back(const Library& x, Display* d, const Displays& before, Size game) {
    const Window root = DefaultRootWindow(d);
    const Displays now = look(x, d);
    std::vector<const Output*> changed;
    for (const Output& o : before.all)
        for (const Output& n : now.all)
            if (n.id == o.id && n.mode != o.mode && n.size.width == game.width && n.size.height == game.height) changed.push_back(&o);
    XRRScreenResources* const r = changed.empty() ? nullptr : x.XRRGetScreenResourcesCurrent(d, root);
    if (!r) return;
    x.XGrabServer(d);
    for (const Output* o : changed) x.XRRSetCrtcConfig(d, r, o->id, CurrentTime, 0, 0, None, RR_Rotate_0, nullptr, 0);
    x.XRRSetScreenSize(d, root, before.width, before.height, before.mm_width, before.mm_height);
    for (const Output* o : changed) x.XRRSetCrtcConfig(d, r, o->id, CurrentTime, o->x, o->y, o->mode, o->rotation, const_cast<RROutput*>(o->outputs.data()), (int)o->outputs.size());
    x.XUngrabServer(d);
    x.XSync(d, False);
    x.XRRFreeScreenResources(r);
}

}  // namespace

void start(int width, int height) {
    const Size game{width, height};
    if (g_tell >= 0) {
        (void)!write(g_tell, &game, sizeof game);
        return;
    }
    int orders[2], ready[2];
    if (pipe2(orders, O_CLOEXEC) != 0) return;
    if (pipe2(ready, O_CLOEXEC) != 0) {
        close(orders[0]);
        close(orders[1]);
        return;
    }
    const std::string in = std::to_string(orders[0]), out = std::to_string(ready[1]);
    char* const args[] = {const_cast<char*>("paintsplash"), const_cast<char*>(kName), const_cast<char*>(in.c_str()), const_cast<char*>(out.c_str()), nullptr};
    const pid_t child = fork();
    if (child == 0) {
        setsid();
        if (fork() != 0) _exit(0);  // nobody has to wait for it
        fcntl(orders[0], F_SETFD, 0);
        fcntl(ready[1], F_SETFD, 0);
        execv("/proc/self/exe", args);
        _exit(1);
    }
    close(orders[0]);
    close(ready[1]);
    if (child > 0) waitpid(child, nullptr, 0);
    pollfd p{ready[0], POLLIN, 0};
    char yes = 0;
    const bool there = child > 0 && poll(&p, 1, kReadyWithin) == 1 && read(ready[0], &yes, 1) == 1;
    close(ready[0]);
    if (!there) {
        close(orders[1]);
        return;
    }
    g_tell = orders[1];
    (void)!write(g_tell, &game, sizeof game);
}

void stop() {
    if (g_tell < 0) return;
    const Size none;
    (void)!write(g_tell, &none, sizeof none);
    close(std::exchange(g_tell, -1));
}

int run(int argc, char** argv) {
    if (argc != 4 || strcmp(argv[1], kName)) return -1;
    for (const int s : {SIGINT, SIGTERM, SIGHUP, SIGPIPE}) signal(s, SIG_IGN);
    const int in = atoi(argv[2]), out = atoi(argv[3]);
    Library x;
    Display* const d = x.load() ? x.XOpenDisplay(nullptr) : nullptr;
    if (!d) return 1;
    x.XSetErrorHandler([](Display*, XErrorEvent*) { return 0; });
    Displays before = look(x, d);
    before.width = DisplayWidth(d, DefaultScreen(d));
    before.height = DisplayHeight(d, DefaultScreen(d));
    before.mm_width = DisplayWidthMM(d, DefaultScreen(d));
    before.mm_height = DisplayHeightMM(d, DefaultScreen(d));
    (void)!write(out, "1", 1);
    close(out);
    Size game;
    while (read(in, &game, sizeof game) == sizeof game) {}
    if (game.width) put_back(x, d, before, game);
    return 0;
}

}  // namespace desktop::display_keeper
#endif
