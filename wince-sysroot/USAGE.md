# Building WinCE programs with this sysroot

This sysroot is the user-facing half of the LLVM WinCE target:
clang/LLD from this fork plus the headers and static libraries
assembled here. The C library is **LLVM libc** (with a WinCE OS
layer over `coredll.dll`/`ws2.dll`); C++ is libc++/libc++abi with
ARM EHABI exceptions via libunwind; compiler-rt provides the AEABI
libcalls, emutls and atomics. `MANIFEST.txt` next to this file
records the triple and libc flavor of the package.

You need `clang`, `clang++` and `ld.lld` built from this fork.
No hand-written link line and no `-I`/`-L` flags are needed: the
driver knows the layout below.

## Quick start

```sh
# C (defines main)
clang   --target=armv5te-unknown-wince --sysroot=<sysroot> \
        -fuse-ld=lld hello.c -o hello.exe

# C++ (defines main; libc++/libc++abi are added automatically)
clang++ --target=armv5te-unknown-wince --sysroot=<sysroot> \
        -fuse-ld=lld -std=c++20 hello.cpp -o hello.exe

# GUI entry point (defines WinMain instead of main)
clang   --target=armv5te-unknown-wince --sysroot=<sysroot> \
        -fuse-ld=lld -mwindows gui.c -o gui.exe

# DLL (defines DllMain; an import library is produced alongside)
clang++ --target=armv5te-unknown-wince --sysroot=<sysroot> \
        -fuse-ld=lld -shared mylib.cpp -o mylib.dll
```

`-fuse-ld=lld` is shown because that is the proven configuration;
omit it if your clang already defaults to LLD.

If the sysroot is installed next to the toolchain prefix, named
by triple (`<prefix>/bin/clang` + `<prefix>/armv5te-unknown-wince/`),
`--sysroot` may be omitted.

Defaults the driver applies for this target (no flags needed):
ARM mode, soft-float ABI, 2-byte `wchar_t`, `-fdeclspec`,
synchronous EHABI unwind tables, static linking (`-Bstatic`),
subsystem `windowsce:6.0`, libc++ as the C++ standard library and
compiler-rt as the runtime library. `-stdlib=libstdc++` and
`--rtlib=libgcc` are diagnosed: those libraries do not exist for
this target.

## Entry points: `main` vs `WinMain`

- Default and `-mconsole`: entry `mainCRTStartup`; define
  `int main(int argc, char **argv)`. `argv` is UTF-8 (converted
  from the device command line); `argv[0]` is the module path.
- `-mwindows`: entry `WinMainCRTStartup`; define
  `int WinMain(HINSTANCE, HINSTANCE, LPWSTR, int)` (the command
  line is the raw UTF-16 `GetCommandLineW()` string; there is no
  `wWinMain`/`wmain`, and the UTF-8 `argv` conversion is only
  done on the `main` path).
  If both flags appear, the last one wins.
- The subsystem is `windowsce:6.0` either way (WinCE has no
  console subsystem). There is no console on device: `stdout`/
  `stderr` go to `OutputDebugStringW` by default and can be
  redirected to a file by the runtime; `stdin` reads as EOF
  unless redirected. For visible results, write a file (the
  samples under `wince-smoke/` write `RESULT-*.TXT`).

## ARM and Thumb

- The packaged archives are **ARM mode**, and ARM is the default
  code generation mode. This is the recommended configuration.
- `-mthumb` on your own translation units works as a **mixed**
  build: Thumb user code interworks with the ARM archives
  (entry mode follows the entry symbol, so the process still
  starts in ARM mode). ARM/Thumb interworking, including
  function pointers across modes, is supported.
- A whole-program Thumb build needs Thumb-built archives
  (crt/libc/libc++abi/libunwind/builtins). The driver does not
  switch sysroot library directories on `-mthumb`, so do not
  expect `-mthumb` alone to produce an all-Thumb program from
  this sysroot; that requires a separately packaged Thumb
  sysroot. Even then, linker-generated import/delay-load thunks
  and parts of libunwind's register save/restore remain ARM
  islands that interwork transparently.

## Delay-load

```sh
clang --target=armv5te-unknown-wince --sysroot=<sysroot> \
      -fuse-ld=lld -Wl,--delayload=ws2.dll app.c -o app.exe
```

The named DLL is loaded on first call through the delay-load
thunk; the helper lives in the crt. There is no driver
`-delayload` flag (that is MSVC `cl` syntax); forward it with
`-Wl,` as shown.

## Layout and the `device/` subtree

```
<sysroot>/
  README.md  MANIFEST.txt        this file; triple + libc flavor
  include/                       libc headers (LLVM libc generated
                                 + WinCE extension headers:
                                 windows.h, io.h, direct.h,
                                 process.h, intrin.h, sal.h,
                                 uuid/uuid.h, wince/msvc_compat.h)
  include/c++/v1/                libc++ headers
  lib/armv5te-unknown-wince/     libwince-crt.a, libc.a, libm.a,
                                 libc++.a, libc++abi.a, libunwind.a,
                                 libclang_rt.builtins.a, and empty
                                 libpthread/libdl/librt stubs (the
                                 real code is merged into libc.a,
                                 so -lpthread/-ldl/-lrt/-lm work)
  share/zoneinfo/                optional tzfile database (see
                                 its README.txt)
  device/                        DEVICE-SPECIFIC (see below)
    include/                     generated SDK headers for one device
    lib/coredll.lib  lib/ws2.lib ordinal import libraries
    def/coredll.def  def/ws2.def the .def files they came from
```

Everything outside `device/` is device-independent. The
`device/` subtree is the only per-device part: ordinal import
libraries (and any generated SDK headers) differ between device
images. **To target a different device, replace `device/`
wholesale** — regenerate `coredll.lib`/`ws2.lib` from that
device's `.def` files with `llvm-dlltool -m arm` and drop its
generated headers into `device/include/`; the public part does
not change. `device/include` is searched after the libc headers,
so a same-named generated header never shadows the libc one.

A sysroot without `device/` still compiles plain C/C++, but
linking fails naming the missing `device/lib/coredll.lib`,
because libc itself calls coredll. That error means the device
subtree is absent or incomplete, not that your program is wrong.

The default link line (after your objects/libraries, by full
path so a stray `-L` cannot shadow it) is:

```
libwince-crt.a libc.a libm.a
[libc++.a libc++abi.a]        C++ only
libunwind.a                   always (EHABI .exidx references it)
libwince-crt.a libc.a libm.a  repeat (crt/libc reference each other)
libclang_rt.builtins.a
device/lib/coredll.lib device/lib/ws2.lib
```

`-L<sysroot>/lib/armv5te-unknown-wince` and
`-L<sysroot>/device/lib` are also added (after your `-L`), so
`-lm`, `-lcoredll`, … resolve. Escape hatches keep their usual
meaning: `-nostdlib` (nothing added, no entry forced),
`-nodefaultlibs` (entry only), `-nostartfiles` (no crt/entry,
libraries still added), `-nostdinc`/`-nostdlibinc`/`-nostdinc++`.

## What is in the libraries

- C: LLVM libc — stdio/stdlib/string/math (real `libm.a`),
  POSIX file/directory/stat/mmap/dlopen surface, pthread,
  BSD sockets over `ws2.dll`, locale/timezone, wide characters
  with 2-byte `wchar_t` (internal UTF-8, UTF-16 at the OS
  boundary), MSVC CRT compatibility names (`_stricmp`, `_open`,
  …; declared via `<io.h>` / `<wince/msvc_compat.h>`).
- C++: libc++ with exceptions (EHABI), RTTI, threads,
  filesystem, locale, chrono, random. Statically linked.
- Each executable/DLL carries its own statically linked runtime.

## Limitations

- **Resources (`.rc`) are not supported** yet.
- **Cross-image runtime state is per-image**: each DLL has its
  own libc (fd table, malloc arena, errno/emutls context).
  Do not free memory allocated in another image and do not pass
  `FILE*`/fds between images. Exceptions can unwind across
  images built with this crt (the exe-hosted unwind hub shares
  `.exidx` discovery and exception-object allocation), but
  `uncaught_exceptions()` accounting and `typeid` pointer
  identity do not cross the boundary, and a DLL loaded by a
  foreign exe falls back to in-image exceptions only. Within
  one image everything is consistent.
- DLL initialisers/`DllMain` run in loader context: do not call
  `LoadLibrary`, create-and-wait on threads, or make the first
  delay-load call from an initialiser.
- Signals are synchronous only (`raise`/handler semantics); there
  is no asynchronous signal delivery, `sigaltstack`, or
  `setitimer`-style timers.
- `RTLD_DEFAULT` searches coredll only; `RTLD_NEXT` is an error.
- MSVC inline assembly (`__asm {}`) is not supported on ARM;
  use GNU-style asm. `__declspec(naked)` works.
- Soft-float only (ARM926EJ-S class, ARMv5TE): no VFP/NEON, no
  Thumb-2. Code is generated for `armv5te` unless you pass a
  different `-march`, which the packaged archives do not follow.
- The generated device SDK surface is only as complete as the
  `device/` subtree you supply; APIs absent from its `.def`
  files cannot be linked by name/ordinal.

## Packaging a sysroot (maintainers)

`wince-sysroot/package-sysroot.sh` in the source tree assembles
this layout from build outputs; see its header for inputs.
LLVM libc is the default flavor; `LIBC_FLAVOR=libc-min` selects
the legacy comparison sysroot explicitly. The script validates
its inputs before touching the output directory, removes the
previous package's known subtrees (so a stale `device/` cannot
leak into a new package), and verifies the assembled layout
before reporting success.
