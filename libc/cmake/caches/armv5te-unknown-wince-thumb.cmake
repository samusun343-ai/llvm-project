# Cache for building LLVM libc for armv5te-unknown-wince in
# Thumb-1 mode (whole-program -mthumb, design/thumb.md and
# design/libc-migration.md section 15): the same configuration
# as armv5te-unknown-wince.cmake, with -mthumb added to every
# language's flags so libc.a/libm.a carry odd (Thumb) symbol
# values and interwork with the Thumb builtins/libunwind/
# libc++abi archives CI already builds.
#
#   cmake -S runtimes -B build-llvm-libc-thumb -G Ninja \
#     -C libc/cmake/caches/armv5te-unknown-wince-thumb.cmake \
#     -DCMAKE_C_COMPILER=<build>/bin/clang \
#     -DCMAKE_CXX_COMPILER=<build>/bin/clang++ \
#     -DCMAKE_AR=<build>/bin/llvm-ar \
#     -DCMAKE_RANLIB=<build>/bin/llvm-ranlib
#   cmake --build build-llvm-libc-thumb --target libc libm
#
# Nothing else changes: the triple stays armv5te-unknown-wince
# (mode is a codegen flag, not a triple), soft-float and
# -funwind-tables stay, and the generated headers are identical
# to the ARM build's.  __builtin_clz and friends lower to
# compiler-rt libcalls (__clzsi2) in Thumb-1, which the Thumb
# builtins archive provides; the -U__ARM_FEATURE_CLZ the
# builtins Thumb build needs for its own asm is not needed here.

include("${CMAKE_CURRENT_LIST_DIR}/armv5te-unknown-wince.cmake")

foreach(lang C;CXX;ASM)
    set(CMAKE_${lang}_FLAGS
        "-march=armv5te -mthumb -mfloat-abi=soft -funwind-tables -fdeclspec -Wno-atomic-alignment"
        CACHE STRING "" FORCE)
endforeach()
