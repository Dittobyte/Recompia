# SPDX-License-Identifier: GPL-3.0-or-later
"""Compile flags of the lifted code: the one table for every build of it.

    cmake/NxRecomp.cmake (developer build, clang-cl)   CLANG_CL_OPT + CLANG_CL     (NX_OPT replaces CLANG_CL_OPT)
    cmake/NxRecomp.cmake with a non-MSVC compiler       CLANG
    game-build/release_b/pkp_build.py (player build)    zig_mingw(cpu)              (zig c++, x86_64-windows-gnu)

CMake reads them through `python -m nxrecomp build-info`. The lists are not identical, and the differences are kept as they
were when the tables were merged (the player build and the developer build each produce working objects with their own):
  * optimisation: clang-cl /O1 is clang's -Os (size); the player build passes ZIG_OPT, see there for what Zig makes of it;
  * the player build adds -fno-threadsafe-statics (clang-cl keeps the MSVC thread-safe local statics);
  * target: the developer build is the MSVC ABI (static CRT /MT from cmake/clang-cl.cmake), the player build mingw;
    -mcx16 and -mcpu=x86_64+cx16 both turn on cmpxchg16b on the x86-64 baseline.
Changing what zig_mingw() returns changes the players' build stamp and object cache keys (every unit compiles again).
"""

# what the generated code's meaning depends on: guest memory is untyped (no type-based alias analysis), and lifted FP must
# not be fused or reordered (smo-recomp's flags)
SEMANTIC = ['-fno-strict-aliasing', '-ffp-contract=off']

CLANG_CL_OPT = '/O1'
CLANG_CL = ['/w', '/EHs-c-', '/GR-'] + SEMANTIC + ['-mcx16']
CLANG = ['-O1', '-w', '-fno-exceptions', '-fno-rtti'] + SEMANTIC + ['-mcx16']

# ---- player build (zig c++): the two tunables of the machine code -----------------------------------------------------------
# Optimisation level. Zig does not hand this to clang as written: -O1, -O2 and -O3 all select its ReleaseFast mode, which runs
# clang at -O2 (the cc1 line in an object's debug info shows it), so these three give the same machine code. -Os / -Oz are
# ReleaseSmall, -O0 / -Og are Debug.
ZIG_OPT = '-O1'
# Instruction set. ZIG_CPU_BASELINE (2003 x86-64 plus cmpxchg16b, which the 128-bit exclusives need) runs on every x64 PC.
# ZIG_CPU_LEVELS are the levels above it, best first: zig -mcpu name -> the features it adds, named as the compiler's
# predefined macros (__AVX2__ ...); the list is what the build PC's CPU is tested for and what pkp.exe tests again at start.
ZIG_CPU_BASELINE = 'x86_64+cx16'
ZIG_CPU_LEVELS = {
    'x86_64_v3': ('AVX2', 'BMI', 'BMI2', 'F16C', 'FMA', 'LZCNT', 'MOVBE'),
}
# Which of them the player build uses: 'baseline', or 'host' = the best level the PC that builds has every feature of
# (pkp_build.py host_cpu(); an install copied to a PC with another level is then built again there).
ZIG_CPU = 'baseline'


def zig_mingw(cpu=ZIG_CPU_BASELINE):
    """The player build's flags for the lifted code, for the instruction set `cpu` (ZIG_CPU_BASELINE or a ZIG_CPU_LEVELS name)."""
    return (['-target', 'x86_64-windows-gnu', '-mcpu=' + cpu, '-std=c++20', ZIG_OPT, '-w', '-fno-exceptions', '-fno-rtti']
            + SEMANTIC + ['-fno-threadsafe-statics'])
