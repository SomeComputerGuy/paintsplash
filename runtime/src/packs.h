// Our patches of the game's code (in the patch syntax of Cemu's graphic packs, paintsplash/gpack.h).
//
// The patches that match the executable (moduleMatches) change the game code before it is recompiled
// (recomp::CodePatch, part of the code cache key: a change recompiles), new code goes to code caves from
// 0x01800000 on (as Cemu), and all patched bytes are written into guest memory at boot.
#pragma once
#include <cstdint>
#include <string>

namespace packs {

constexpr uint32_t kImports = 0x01400000;
constexpr uint32_t kCodeCave = 0x01800000, kCodeCaveEnd = 0x01C00000;  // Cemu's code cave area (4 MiB)

// builds the patch for the game in game_dir (once; later calls with the same folder and switches
// return at once) and hands it to the recompiler (recomp::set_code_patch)
void init(const std::string& gameDir);

void apply_memory();

std::string state_key();
uint32_t cave_end();  // end of the code caves in use (kCodeCave if none): save states keep [kCodeCave, end)

}  // namespace packs
