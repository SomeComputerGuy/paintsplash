#include "wayland_startup.h"

#include <SDL3/SDL.h>

#include <cstdint>
#include <cstdlib>
#include <cstring>

#include "../runtime.h"

namespace desktop::wayland_startup {
#if defined(__linux__) && !defined(__ANDROID__)
namespace {

struct wl_proxy;
struct wl_display;
struct wl_event_queue;
struct wl_interface;
using MarshalFlags = wl_proxy* (*)(wl_proxy*, uint32_t, const wl_interface*, uint32_t, uint32_t, ...);

struct WaylandClient {
    MarshalFlags marshal_flags;
    uint32_t (*get_version)(wl_proxy*);
    int (*add_listener)(wl_proxy*, void (**)(void), void*);
    void (*destroy)(wl_proxy*);
    void (*set_queue)(wl_proxy*, wl_event_queue*);
    wl_event_queue* (*create_queue)(wl_display*);
    void (*queue_destroy)(wl_event_queue*);
    int (*roundtrip_queue)(wl_display*, wl_event_queue*);
    const wl_interface* registry_interface;
};

bool load(WaylandClient& c) {
    SDL_SharedObject* lib = SDL_LoadObject("libwayland-client.so.0");
    if (!lib) return false;
    auto sym = [&](const char* name) { return reinterpret_cast<void*>(SDL_LoadFunction(lib, name)); };
    c.marshal_flags = reinterpret_cast<MarshalFlags>(sym("wl_proxy_marshal_flags"));
    c.get_version = reinterpret_cast<uint32_t (*)(wl_proxy*)>(sym("wl_proxy_get_version"));
    c.add_listener = reinterpret_cast<int (*)(wl_proxy*, void (**)(void), void*)>(sym("wl_proxy_add_listener"));
    c.destroy = reinterpret_cast<void (*)(wl_proxy*)>(sym("wl_proxy_destroy"));
    c.set_queue = reinterpret_cast<void (*)(wl_proxy*, wl_event_queue*)>(sym("wl_proxy_set_queue"));
    c.create_queue = reinterpret_cast<wl_event_queue* (*)(wl_display*)>(sym("wl_display_create_queue"));
    c.queue_destroy = reinterpret_cast<void (*)(wl_event_queue*)>(sym("wl_event_queue_destroy"));
    c.roundtrip_queue = reinterpret_cast<int (*)(wl_display*, wl_event_queue*)>(sym("wl_display_roundtrip_queue"));
    c.registry_interface = static_cast<const wl_interface*>(sym("wl_registry_interface"));
    return c.marshal_flags && c.get_version && c.add_listener && c.destroy && c.set_queue &&
           c.create_queue && c.queue_destroy && c.roundtrip_queue && c.registry_interface;
}

struct RegistryInfo {
    bool syncobj = false;
};

void global(void* data, wl_proxy*, uint32_t, const char* interface, uint32_t) {
    if (std::strcmp(interface, "wp_linux_drm_syncobj_manager_v1") == 0)
        static_cast<RegistryInfo*>(data)->syncobj = true;
}

void removed(void*, wl_proxy*, uint32_t) {}

struct RegistryListener {
    void (*global)(void*, wl_proxy*, uint32_t, const char*, uint32_t);
    void (*global_remove)(void*, wl_proxy*, uint32_t);
};

const RegistryListener kListener{global, removed};

const char* syncobj_support() {
    auto* display = static_cast<wl_display*>(SDL_GetPointerProperty(
        SDL_GetGlobalProperties(), SDL_PROP_GLOBAL_VIDEO_WAYLAND_WL_DISPLAY_POINTER, nullptr));
    if (!display) return "unknown";
    WaylandClient c{};
    if (!load(c)) return "unknown";
    auto* queue = c.create_queue(display);
    if (!queue) return "unknown";
    auto* display_proxy = reinterpret_cast<wl_proxy*>(display);
    wl_proxy* registry = c.marshal_flags(display_proxy, 1, c.registry_interface,
                                         c.get_version(display_proxy), 0, nullptr);
    if (!registry) {
        c.queue_destroy(queue);
        return "unknown";
    }
    c.set_queue(registry, queue);
    RegistryInfo info;
    c.add_listener(registry, reinterpret_cast<void (**)(void)>(const_cast<RegistryListener*>(&kListener)), &info);
    const int result = c.roundtrip_queue(display, queue);
    c.destroy(registry);
    c.queue_destroy(queue);
    return result < 0 ? "unknown" : info.syncobj ? "yes" : "no";
}

}  // namespace
#endif

bool only_there_hdr() {
#if defined(__linux__) && !defined(__ANDROID__)
    const char* driver = SDL_GetCurrentVideoDriver();
    const char* there = std::getenv("WAYLAND_DISPLAY");
    return driver && std::strcmp(driver, "x11") == 0 && there && *there && !std::getenv("SDL_VIDEO_DRIVER") && !std::getenv("SDL_VIDEODRIVER") && !std::getenv("GAMESCOPE_WAYLAND_DISPLAY");
#else
    return false;
#endif
}

void configure() {
    const char* driver = SDL_GetCurrentVideoDriver();
    const bool wayland = driver && std::strcmp(driver, "wayland") == 0;
    const char* syncobj = "not applicable";
#if defined(__linux__) && !defined(__ANDROID__)
    if (wayland) syncobj = syncobj_support();
#endif
    LOG("[display] SDL %d.%d.%d video driver=%s; wp_linux_drm_syncobj_manager_v1=%s",
        SDL_VERSIONNUM_MAJOR(SDL_GetVersion()), SDL_VERSIONNUM_MINOR(SDL_GetVersion()),
        SDL_VERSIONNUM_MICRO(SDL_GetVersion()), driver ? driver : "unknown", syncobj);
#if defined(__linux__) && !defined(__ANDROID__)
    if (wayland && !std::getenv("__NV_DISABLE_EXPLICIT_SYNC")) {
        if (SDL_setenv_unsafe("__NV_DISABLE_EXPLICIT_SYNC", "1", 0) == 0)
            LOG("[display] Wayland: set __NV_DISABLE_EXPLICIT_SYNC=1 before Vulkan load");
        else
            LOG("[display] Wayland: could not set __NV_DISABLE_EXPLICIT_SYNC=1");
    } else if (wayland) {
        LOG("[display] Wayland: keeping __NV_DISABLE_EXPLICIT_SYNC=%s", std::getenv("__NV_DISABLE_EXPLICIT_SYNC"));
    }
#endif
}

}  // namespace desktop::wayland_startup
