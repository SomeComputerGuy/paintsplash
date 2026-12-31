// After runtime/src/platform/windows_hdr.cpp of Recolored (https://github.com/Flunnk/Recolored). This Source Code Form is subject to the
// terms of the Mozilla Public License, v. 2.0. If a copy of the MPL was not distributed with this file, You can obtain one at
// https://mozilla.org/MPL/2.0/.
#include "windows_hdr.h"

#ifdef _WIN32
#include <windows.h>
#include <dxgi1_6.h>

#include <cwchar>
#include <vector>

namespace desktop::windows_hdr {
namespace {

constexpr ULONGLONG kLookAgain = 1000;

template <class T> struct Com {
    T* p = nullptr;
    ~Com() { reset(); }
    void reset() {
        if (p) p->Release();
        p = nullptr;
    }
    T** put() {
        reset();
        return &p;
    }
    T* operator->() const { return p; }
};

IDXGIFactory1* new_factory() {
    using Create = HRESULT(WINAPI*)(REFIID, void**);
    static const Create create = [] {
        const HMODULE dxgi = LoadLibraryW(L"dxgi.dll");
        return dxgi ? (Create)(void*)GetProcAddress(dxgi, "CreateDXGIFactory1") : nullptr;
    }();
    IDXGIFactory1* made = nullptr;
    return create && SUCCEEDED(create(__uuidof(IDXGIFactory1), (void**)&made)) ? made : nullptr;
}

bool read_colours(IDXGIFactory1* factory, HMONITOR monitor, bool& on, float& peak) {
    Com<IDXGIAdapter1> adapter;
    for (UINT a = 0; factory->EnumAdapters1(a, adapter.put()) == S_OK; a++) {
        Com<IDXGIOutput> output;
        for (UINT o = 0; adapter->EnumOutputs(o, output.put()) == S_OK; o++) {
            DXGI_OUTPUT_DESC desc{};
            if (FAILED(output->GetDesc(&desc)) || desc.Monitor != monitor) continue;
            Com<IDXGIOutput6> output6;
            DXGI_OUTPUT_DESC1 more{};
            if (FAILED(output->QueryInterface(__uuidof(IDXGIOutput6), (void**)output6.put())) || FAILED(output6->GetDesc1(&more))) return false;
            on = more.ColorSpace == DXGI_COLOR_SPACE_RGB_FULL_G2084_NONE_P2020;
            peak = more.MaxLuminance;
            return true;
        }
    }
    return false;
}

bool read_white(HMONITOR monitor, float& white) {
    MONITORINFOEXW info{};
    info.cbSize = sizeof info;
    if (!GetMonitorInfoW(monitor, &info)) return false;
    std::vector<DISPLAYCONFIG_PATH_INFO> paths;
    std::vector<DISPLAYCONFIG_MODE_INFO> modes;
    LONG result;
    do {
        UINT32 p = 0, m = 0;
        if (GetDisplayConfigBufferSizes(QDC_ONLY_ACTIVE_PATHS, &p, &m) != ERROR_SUCCESS) return false;
        paths.resize(p), modes.resize(m);
        result = QueryDisplayConfig(QDC_ONLY_ACTIVE_PATHS, &p, paths.data(), &m, modes.data(), nullptr);
        paths.resize(p);
    } while (result == ERROR_INSUFFICIENT_BUFFER);
    if (result != ERROR_SUCCESS) return false;
    for (const auto& path : paths) {
        DISPLAYCONFIG_SOURCE_DEVICE_NAME source{};
        source.header = {DISPLAYCONFIG_DEVICE_INFO_GET_SOURCE_NAME, sizeof source, path.sourceInfo.adapterId, path.sourceInfo.id};
        if (DisplayConfigGetDeviceInfo(&source.header) != ERROR_SUCCESS || wcscmp(source.viewGdiDeviceName, info.szDevice) != 0) continue;
        struct {
            DISPLAYCONFIG_DEVICE_INFO_HEADER header;
            ULONG level;  // 1000 is 80 cd/m2
        } sdr{};
        sdr.header = {(DISPLAYCONFIG_DEVICE_INFO_TYPE)11, sizeof sdr, path.targetInfo.adapterId, path.targetInfo.id};  // ..._GET_SDR_WHITE_LEVEL
        if (DisplayConfigGetDeviceInfo(&sdr.header) != ERROR_SUCCESS || !sdr.level) return false;
        white = (float)sdr.level * 80 / 1000;
        return true;
    }
    return false;
}

}  // namespace

void read(void* window, bool second, bool& on, float& white, float& peak) {
    struct Known {
        HMONITOR monitor = nullptr;
        bool colours = false, on = false, level = false;
        float white = 0, peak = 0;
        ULONGLONG next = 0;
    };
    static IDXGIFactory1* factory = nullptr;
    static Known windows[2];
    if (!window) return;
    const HMONITOR monitor = MonitorFromWindow((HWND)window, MONITOR_DEFAULTTONEAREST);
    // a factory shows the monitors as they were when it was made
    if (!factory || !factory->IsCurrent()) {
        if (factory) factory->Release();
        factory = new_factory();
        for (Known& k : windows) k = {};
    }
    Known& known = windows[second];
    if (monitor != known.monitor) {
        known = {};
        known.monitor = monitor;
        known.colours = factory && read_colours(factory, monitor, known.on, known.peak);
    }
    if (known.colours) on = known.on, peak = known.peak;
    if (!on) return;
    if (const ULONGLONG now = GetTickCount64(); now >= known.next) {
        known.level = read_white(monitor, known.white);
        known.next = now + kLookAgain;
    }
    if (known.level) white = known.white;
}

}  // namespace desktop::windows_hdr
#endif
