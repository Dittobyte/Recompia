// SPDX-License-Identifier: GPL-3.0-or-later
// pkp.exe of release model (b): built on the player's PC (tools/build/pkp_build.py, bundled Zig) from this file and the four libraries
// lifted out of their own dump. All it does is hand the lifted module tables to the runtime in pkp_rt.dll (pkp_rt_api.h).
#include <stdint.h>
#include "pkp_rt_api.h"
#include "nx_modules.gen.h"     // NX_MODULES: the module list of the game config (nxrecomp modheader.py), written by pkp_build.py

extern "C" {
#define NX_MODULE_DECL(name, file, base) extern const struct NxModule nxmod_##name; extern const uint32_t nxmod_##name##_abi;
NX_MODULES(NX_MODULE_DECL)
#undef NX_MODULE_DECL
}

// The API this exe was linked for, exported so the launcher can read it from the file (pkp_rt_api.h).
extern "C" __declspec(dllexport) const uint32_t pkp_rt_api = PKP_RT_API;

// The CPU level of the lifted libraries. pkp_build.py compiles them for the build PC's CPU when its level is above the baseline
// (recomp compile_flags.py ZIG_CPU_LEVELS) and then defines PKP_CPU (the level's name) and PKP_CPU_NEEDS (its features, named as
// the compiler's __X__ macros) for this file, which itself is always baseline code. A folder copied to a PC without one of the
// features would stop with an illegal instruction somewhere in the game; main() tests for them first and says what to do.
#ifdef PKP_CPU_NEEDS
#include <cpuid.h>
#include <stdio.h>
#include <windows.h>

namespace {
// where CPUID reports a feature (reg: 0..3 = eax ebx ecx edx), and whether using it needs the OS to keep the YMM registers
struct CpuFeature { uint32_t leaf, reg, bit; bool ymm; };
constexpr CpuFeature kAVX2{7, 1, 5, true}, kBMI{7, 1, 3, false}, kBMI2{7, 1, 8, false}, kF16C{1, 2, 29, true}, kFMA{1, 2, 12, true},
                     kLZCNT{0x80000001u, 2, 5, false}, kMOVBE{1, 2, 22, false};

bool cpu_has(const CpuFeature& f) {
    uint32_t r[4] = {};
    __cpuid_count(f.leaf & 0x80000000u, 0, r[0], r[1], r[2], r[3]);
    if (r[0] < f.leaf) return false;
    __cpuid_count(f.leaf, 0, r[0], r[1], r[2], r[3]);
    if (!((r[f.reg] >> f.bit) & 1)) return false;
    if (!f.ymm) return true;
    __cpuid_count(1, 0, r[0], r[1], r[2], r[3]);
    if (!((r[2] >> 27) & 1)) return false;                                    // OSXSAVE: XGETBV exists
    uint32_t lo, hi;
    __asm__ volatile(".byte 0x0f, 0x01, 0xd0" : "=a"(lo), "=d"(hi) : "c"(0));   // xgetbv
    return (lo & 6) == 6;                                                      // XCR0: the OS saves XMM and YMM
}

// The first feature of the libraries' level this CPU lacks, or null.
const char* cpu_missing() {
#define PKP_CPU_TEST(name) if (!cpu_has(k##name)) return #name;
    PKP_CPU_NEEDS(PKP_CPU_TEST)
#undef PKP_CPU_TEST
    return nullptr;
}
#define PKP_STR2(x) #x
#define PKP_STR(x) PKP_STR2(x)
}  // namespace
#endif

// The manifest (res/pkp.manifest) sets the UTF-8 code page, so argv is UTF-8 like the runtime expects.
int main(int argc, char** argv) {
#ifdef PKP_CPU_NEEDS
    if (const char* missing = cpu_missing()) {
        char text[400];
        snprintf(text, sizeof text, "The game was set up on a PC with a newer processor (built for " PKP_STR(PKP_CPU) "; this one has no %s).\n\n"
                 "Open the launcher and choose Set up again. Your saves and shaders are kept.", missing);
        fprintf(stderr, "pkp: %s\n", text);
        MessageBoxA(nullptr, text, "pkp.exe", MB_OK | MB_ICONERROR);
        return 1;
    }
#endif
    static const struct NxModule* const nx[] = {
#define NX_MODULE_NX(name, file, base) &nxmod_##name,
        NX_MODULES(NX_MODULE_NX)
#undef NX_MODULE_NX
    };
    static const uint32_t* const abi[] = {
#define NX_MODULE_ABI(name, file, base) &nxmod_##name##_abi,
        NX_MODULES(NX_MODULE_ABI)
#undef NX_MODULE_ABI
    };
    static const PkpRtModules mods = {sizeof(PkpRtModules), PKP_RT_API, sizeof nx / sizeof nx[0], nx, abi};
    return pkp_rt_main(argc, argv, &mods);
}
