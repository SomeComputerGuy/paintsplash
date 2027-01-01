// Our patches of the game's code, written in the patch syntax of Cemu's graphic packs. Adapted from Cemu's
// Cafe/GraphicPack/GraphicPack2Patches*.cpp (MPL-2.0, see ../LICENSE-MPL-2.0.txt) and assembled with
// Cemu's own PPC assembler. Instead of writing into a running emulator's memory, the result is a list of
// byte writes (game code, data, code caves) that the runtime applies before the game code is recompiled
// and loaded.
#pragma once
#include <cstdint>
#include <map>
#include <string>
#include <utility>
#include <vector>

namespace gpack {

struct Module {
    uint32_t crc = 0;                                     // Cemu's module checksum (moduleMatches)
    std::vector<std::pair<uint32_t, uint32_t>> sections;  // address, size
    std::map<std::string, uint32_t> imports;
};
Module module_info(const std::vector<uint8_t>& rpxFile);

struct Write {
    uint32_t addr;
    std::vector<uint8_t> bytes;
};
struct PatchResult {
    std::vector<Write> writes;
    uint32_t caveEnd = 0;                // the code caves used: [caveBase, caveEnd)
    std::vector<uint32_t> codePointers;  // code whose address is taken (function entries for the recompiler)
    int groups = 0;                      // groups applied
    std::vector<std::string> errors;
};

// one patch (its name for errors, its text) for the executable; code caves are placed from caveBase on
// (256-byte aligned, one per group as Cemu). false: errors in out.errors
bool apply_patches(const std::string& name, const std::string& text, const Module& m, uint32_t caveBase, PatchResult& out);

}  // namespace gpack
