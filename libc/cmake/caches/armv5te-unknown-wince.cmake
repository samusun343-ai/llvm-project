# Cache for building LLVM libc for armv5te-unknown-wince
# (ARM926EJ-S class, soft-float, COFF/PE) as a standalone runtimes
# build with a just-built clang:
#
#   cmake -S runtimes -B build-llvm-libc -G Ninja \
#     -C libc/cmake/caches/armv5te-unknown-wince.cmake \
#     -DCMAKE_C_COMPILER=<build>/bin/clang \
#     -DCMAKE_CXX_COMPILER=<build>/bin/clang++ \
#     -DCMAKE_AR=<build>/bin/llvm-ar \
#     -DCMAKE_RANLIB=<build>/bin/llvm-ranlib
#   cmake --build build-llvm-libc --target c m
#
# Modelled on baremetal_common.cmake, with two differences:
# CMAKE_SYSTEM_NAME is Windows (the object format is COFF and the
# driver/toolchain logic keys off it; the libc OS is still wince,
# derived from LIBC_TARGET_TRIPLE), and the target flags carry
# -funwind-tables so EHABI .exidx entries are emitted like the rest
# of the sysroot.

set(CMAKE_SYSTEM_NAME Windows CACHE STRING "")
set(CMAKE_SYSTEM_PROCESSOR arm CACHE STRING "")
set(CMAKE_TRY_COMPILE_TARGET_TYPE STATIC_LIBRARY CACHE STRING "")
set(LLVM_ENABLE_RUNTIMES "libc" CACHE STRING "")
set(LLVM_INCLUDE_TESTS OFF CACHE BOOL "")
set(LLVM_INCLUDE_BENCHMARKS OFF CACHE BOOL "")
set(LLVM_INCLUDE_DOCS OFF CACHE BOOL "")
set(LIBC_INCLUDE_DOCS OFF CACHE BOOL "")
set(CMAKE_C_COMPILER_WORKS ON CACHE BOOL "")
set(CMAKE_CXX_COMPILER_WORKS ON CACHE BOOL "")
set(CMAKE_SYSROOT "" CACHE STRING "")
set(CMAKE_FIND_ROOT_PATH_MODE_PROGRAM NEVER)
set(CMAKE_FIND_ROOT_PATH_MODE_LIBRARY ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_INCLUDE ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_PACKAGE ONLY)

set(RUNTIMES_TARGET_TRIPLE "armv5te-unknown-wince" CACHE STRING "")
set(CMAKE_C_COMPILER_TARGET ${RUNTIMES_TARGET_TRIPLE} CACHE STRING "")
set(CMAKE_CXX_COMPILER_TARGET ${RUNTIMES_TARGET_TRIPLE} CACHE STRING "")
set(CMAKE_ASM_COMPILER_TARGET ${RUNTIMES_TARGET_TRIPLE} CACHE STRING "")
set(LLVM_DEFAULT_TARGET_TRIPLE ${RUNTIMES_TARGET_TRIPLE} CACHE STRING "")
set(LIBC_TARGET_TRIPLE ${RUNTIMES_TARGET_TRIPLE} CACHE STRING "")

set(LLVM_LIBC_FULL_BUILD ON CACHE BOOL "")

foreach(lang C;CXX;ASM)
    set(CMAKE_${lang}_FLAGS
        "-march=armv5te -mfloat-abi=soft -funwind-tables -fdeclspec -Wno-atomic-alignment"
        CACHE STRING "")
endforeach()
