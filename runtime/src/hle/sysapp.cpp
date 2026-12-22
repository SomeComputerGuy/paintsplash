#include <string>

#include "../android/jni_bridge.h"
#include "../runtime.h"

HLE(sysapp, SYSSwitchToBrowserForViewer) {
    uint32_t args = arg(c, 0), url = ld32(args + 8), size = ld32(args + 12);
    std::string link;
    while (link.size() < size && link.size() < 256) {
        char ch = (char)ld8(url + (uint32_t)link.size());
        if (ch < ' ' || ch > '~') break;
        link += ch;
    }
    LOG("[sysapp] manual %s", link.c_str());
    jni::open_manual(link);
    ret(c, 0);
}
