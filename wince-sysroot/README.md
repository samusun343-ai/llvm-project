# WinCE sysroot layout

The clang driver (`clang/lib/Driver/ToolChains/CrossWindows.cpp`,
WinCE-gated) links a user program with no hand-written link line:

```
clang   --target=armv5te-unknown-wince --sysroot=<sysroot> hello.c   -o hello.exe
clang++ --target=armv5te-unknown-wince --sysroot=<sysroot> hello.cpp -o hello.exe
clang   --target=armv5te-unknown-wince --sysroot=<sysroot> -mwindows gui.c -o gui.exe
```

`-mwindows` selects `WinMainCRTStartup` (user defines `WinMain`);
the default and `-mconsole` select `mainCRTStartup` (user defines
`main`). The subsystem is `windowsce:6.0` either way.

`--sysroot` may be omitted when the sysroot is installed next to
the toolchain prefix, named by triple:
`<prefix>/bin/clang` + `<prefix>/armv5te-unknown-wince/…`.

Assemble a sysroot from build outputs with `package-sysroot.sh`
(see its header for inputs).  **LLVM libc is the default flavor**
(`libc.a` + real `libm.a` + hdrgen-generated headers + WinCE
extension headers); `LIBC_FLAVOR=libc-min` selects the legacy
comparison/fallback sysroot explicitly, until its final removal.
Missing inputs for the selected flavor are a hard error -- there
is no silent fallback.  The layout below is identical either way.
See design/libc-migration.md section 9.

`USAGE.md` in this directory is the user guide; the packaging
script installs it as `<sysroot>/README.md` together with a
`MANIFEST.txt` (triple + flavor), validates all inputs before
touching the output directory, removes the previous package's
known subtrees (`include/`, `lib/`, `device/`, `share/`) so a
stale `device/` cannot leak into a new package, and verifies the
assembled layout before reporting success.

## Layout

```
<sysroot>/
  README.md  MANIFEST.txt        user guide (USAGE.md); triple+flavor
  include/                       public: libc headers
  include/c++/v1/                public: libc++ headers
  lib/armv5te-unknown-wince/     public: static libraries
    libwince-crt.a               crt0 (main/WinMain entries, argv, UTF conv)
    libc.a                       the selected libc (LLVM libc, or
                                 libc-min in the fallback flavor)
    libm.a                       LLVM libc math (empty stub in the
                                 libc-min flavor, where math is
                                 merged into libc.a)
    libc++.a  libc++abi.a  libunwind.a
    libclang_rt.builtins.a       compiler-rt builtins (AEABI, emutls, atomics)
    libpthread.a libdl.a librt.a empty stubs; merged into libc.a
  include/wince/msvc_compat.h    MSVC CRT name declarations
                                 (pulled in by <io.h>)
  share/zoneinfo/                public: tzfile database (optional;
                                 copy to \Storage Card\zoneinfo on
                                 device, or point TZDIR at it --
                                 see design/locale.md)
  device/                        DEVICE-SPECIFIC, not in the public package
    include/                     generated SDK headers for one device
    lib/coredll.lib  lib/ws2.lib ordinal import libraries for one device
    def/coredll.def  def/ws2.def the .def files they were generated from
```

The `device/` subtree is the only device-specific part. Generated
SDK headers and ordinal import libraries are per-device data and
must not be mixed into the public package; drop a different
`device/` in to target a different device image. A sysroot without
`device/` still compiles plain C/C++ (the include path is simply
empty), but linking fails naming the missing
`device/lib/coredll.lib`, because libc itself calls coredll.

## Driver default link line

In order, after the user's objects and libraries (all named by
full path under the sysroot, so they cannot be shadowed by a stray
`-L`; `-L<sysroot>/lib/<triple>` and `-L<sysroot>/device/lib` are
also added, after the user's `-L`, so `-lm`, `-lcoredll`, … work):

```
libwince-crt.a libc.a libm.a
[libc++.a libc++abi.a]        C++ only (clang++ driver mode)
libunwind.a                   always (EHABI .exidx references it)
libwince-crt.a libc.a libm.a  repeat: crt/libc reference each other
libclang_rt.builtins.a
device/lib/coredll.lib device/lib/ws2.lib
```

This is the order the `wince-smoke/build-*.sh` scripts proved on
device. `-Bstatic` is the default. Escape hatches keep their usual
meaning: `-nostdlib` (nothing added, no entry forced),
`-nodefaultlibs` (entry forced, no libraries), `-nostartfiles`
(no crt, no entry forced, libraries still added), `-nostdinc` /
`-nostdlibinc` / `-nostdinc++` (include paths). libc++ and
compiler-rt are the only C++ standard / runtime libraries;
`-stdlib=libstdc++` and `--rtlib=libgcc` are diagnosed.

DLLs: `-shared` names `DllMainCRTStartup` as the entry, provided
by `crt/crt0_dll.c` in libwince-crt.a (libc init, `.CRT$XI/XC`
initialisers, weak user `DllMain`, atexit/`__cxa_atexit` on
detach).  Each image carries its own statically linked runtime;
exceptions unwind across images built with this crt via the
exe-hosted unwind hub, but malloc/free, fd/`FILE*` state,
`uncaught_exceptions()` and `typeid` pointer identity stay
per-image (design/dll.md, stage D2).  Delay-load is supported
(`-Wl,--delayload=<dll>`, design/delayload.md).  Not yet
supported: resources.

ARM/Thumb: the packaged archives are ARM mode (the default).
`-mthumb` user translation units form a mixed build against
them; the driver does not switch library directories on
`-mthumb`, so a whole-program Thumb build needs a separately
packaged Thumb sysroot (design/thumb.md).
