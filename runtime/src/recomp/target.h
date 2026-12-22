#pragma once
#include <llvm/Support/TargetSelect.h>

namespace recomp {

#if defined(PAINTSPLASH_TARGET_X86_64)
constexpr const char* kTargetTriple = "x86_64-unknown-linux-android30";
constexpr const char* kTargetCpu = "x86-64-v2";
static inline void init_target() {
    LLVMInitializeX86TargetInfo();
    LLVMInitializeX86Target();
    LLVMInitializeX86TargetMC();
}
static inline void init_asm_printer() { LLVMInitializeX86AsmPrinter(); }
#else
constexpr const char* kTargetTriple = "aarch64-unknown-linux-android30";
constexpr const char* kTargetCpu = "generic";
static inline void init_target() {
    LLVMInitializeAArch64TargetInfo();
    LLVMInitializeAArch64Target();
    LLVMInitializeAArch64TargetMC();
}
static inline void init_asm_printer() { LLVMInitializeAArch64AsmPrinter(); }
#endif

}
