#pragma once
#include <llvm/Support/TargetSelect.h>

namespace recomp {

#if defined(PAINTSPLASH_TARGET_X86_64)
#ifdef _WIN32
constexpr const char* kTargetTriple = "x86_64-w64-windows-gnu";
#elif defined(PAINTSPLASH_TARGET_MACOS)
constexpr const char* kTargetTriple = "x86_64-apple-macosx" PAINTSPLASH_TARGET_MACOS;
#else
constexpr const char* kTargetTriple = "x86_64-unknown-linux-android30";
#endif
constexpr const char* kTargetCpu = "x86-64-v2";
static inline void init_target() {
    LLVMInitializeX86TargetInfo();
    LLVMInitializeX86Target();
    LLVMInitializeX86TargetMC();
}
static inline void init_asm_printer() { LLVMInitializeX86AsmPrinter(); }
#else
#ifdef _WIN32
constexpr const char* kTargetTriple = "aarch64-w64-windows-gnu";
#elif defined(PAINTSPLASH_TARGET_MACOS)
constexpr const char* kTargetTriple = "arm64-apple-macosx" PAINTSPLASH_TARGET_MACOS;
#else
constexpr const char* kTargetTriple = "aarch64-unknown-linux-android30";
#endif
constexpr const char* kTargetCpu = "generic";
static inline void init_target() {
    LLVMInitializeAArch64TargetInfo();
    LLVMInitializeAArch64Target();
    LLVMInitializeAArch64TargetMC();
}
static inline void init_asm_printer() { LLVMInitializeAArch64AsmPrinter(); }
#endif

}
