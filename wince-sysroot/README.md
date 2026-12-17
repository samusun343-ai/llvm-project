# WinCE sysroot layout

The clang driver (`clang/lib/Driver/ToolChains/CrossWindows.cpp`,
WinCE-gated) links a user program with no hand-written link line:

```
clang   --target=armv5te-unknown-wince --sysroot=<sysroot> hello.c   -o hello.exe
clang++ --target=armv5te-unknown-wince --sysroot=<sysroot> hello.cpp -o hello.exe
clang   --target=armv5te-unknown-wince --sysroot=<sysroot> -mwindows gui.c -o gui.exe
clang++ --target=armv5te-unknown-wince-msvc --sysroot=<msvc-sysroot> hello.cpp -o hello.exe
```

`-mwindows` selects `WinMainCRTStartup` (user defines `WinMain`);
the default and `-mconsole` select `mainCRTStartup` (user defines
`main`). The subsystem is `windowsce:6.0` either way.

`--sysroot` may be omitted when the sysroots are installed next
to the toolchain prefix, named by triple:
`<prefix>/bin/clang` + `<prefix>/armv5te-unknown-wince/…` and
`<prefix>/armv5te-unknown-wince-msvc/…`.  The two C++ ABI
flavours are root-separated (below), so `--sysroot` must name
the root matching the triple; the wrong root fails loudly with
the missing library path, never a silent wrong-ABI link.

Assemble a sysroot from build outputs with `package-sysroot.sh`
(see its header for inputs).  The C library is **LLVM libc**
(`libc.a` + real `libm.a` + hdrgen-generated headers + WinCE
extension headers from `ext-include/`); libc-min is removed.
Missing inputs are a hard error -- there is no silent fallback.
See design/libc-migration.md section 9.

`CXX_FLAVOR=msvc` (with `TRIPLE=armv5te-unknown-wince-msvc`)
assembles the Microsoft C++ ABI flavour's sysroot instead:
Microsoft-ABI libc++ (`LIBCXX_ABI_FORCE_MICROSOFT` +
`LIBCXX_NO_VCRUNTIME`) plus `libwince-msvc-rt.a`, no
libc++abi, LLVM libc only.  The flavours cannot share a root
because the generated libc++ `__config_site` differs per ABI;
the C archives are the same inputs packaged into both roots,
and `device/` is duplicated.  See
design/msvc-libcxx-sysroot.md section 3.2.

The packaging script validates all inputs before touching the
output directory, removes the previous sysroot's known subtrees
(`include/`, `lib/`, `device/`, `share/`) so a stale `device/`
cannot leak into a new sysroot, and verifies the assembled
layout before reporting success.  This sysroot is an internal
part of the dedicated WinCE toolchain, not a distribution
package.

## Layout

```
<sysroot>/
  include/                       public: libc headers
  include/c++/v1/                public: libc++ headers
  lib/armv5te-unknown-wince/     public: static libraries
    libwince-crt.a               crt0 (main/WinMain entries, argv, UTF conv)
    libc.a                       LLVM libc
    libm.a                       LLVM libc math
    libc++.a  libc++abi.a  libunwind.a
                                 (in the msvc root, under
                                 lib/armv5te-unknown-wince-msvc/:
                                 Microsoft-ABI libc++.a and
                                 libwince-msvc-rt.a -- type_info,
                                 RTTI helpers, exception
                                 personality, terminate/new
                                 registries, thread-safe
                                 statics (_Init_thread_*) --
                                 instead of libc++abi.a)
    libclang_rt.builtins.a       compiler-rt builtins (AEABI, emutls, atomics)
    libpthread.a libdl.a librt.a empty stubs; merged into libc.a
  include/wince/msvc_compat.h    MSVC CRT name declarations
                                 (pulled in by <io.h>)
  include/wince/msvc_type_info.h ::type_info declaration for the
                                 Microsoft C++ ABI flavour, for
                                 code without libc++ headers (the
                                 msvc root's libc++ <typeinfo>
                                 describes the same type)
  include/wince/msvc_exception.h std::exception hierarchy and
                                 the terminate/unexpected/
                                 new-handler declarations for
                                 that flavour, likewise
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
[libc++.a libc++abi.a]        C++ only (clang++ driver mode,
                              default Itanium triple)
[libc++.a libwince-msvc-rt.a] C++ only, Microsoft C++ ABI
                              flavour (its own libc++.a, the
                              runtime instead of libc++abi.a)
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
compiler-rt are the only C++ standard / runtime libraries for
the default triple; `-stdlib=libstdc++` and `--rtlib=libgcc`
are diagnosed.  The Microsoft C++ ABI flavour
(`--target=armv5te-unknown-wince-msvc`) has its own
root-separated sysroot (above) and links its Microsoft-ABI
libc++.a plus libwince-msvc-rt.a instead of libc++abi.a:
libc++ (containers, streams, filesystem, threads, locale),
RTTI (typeid/dynamic_cast) and C++ exceptions work there.
std::exception, type_info, the terminate/unexpected/
new-handler registries and operator new/delete are owned by
libwince-msvc-rt.a, not by libc++, so the hierarchy is the
same with or without libc++ headers; std::exception keeps
the Microsoft layout (message pointer + ownership flag).
exception_ptr/current_exception/make_exception_ptr/
nested_exception are implemented over the runtime's
reference-counted exception handle, not SEH.
Exceptions use the Microsoft type system over ARM EHABI
landingpads (__wince_msvc_personality_v0), not WinEH/SEH:
try/catch (including base, virtual-base and pointer
adjustment), cleanup, rethrow, function-try-blocks, nested
handlers, noexcept-to-terminate and DLL-crossing exceptions
between images built with this toolchain work, as do
std::exception/bad_alloc/bad_cast/bad_typeid,
set_terminate/set_unexpected/set_new_handler (operator new
retries through the new handler, then throws bad_alloc; a
failed reference dynamic_cast throws bad_cast and typeid of
a null pointer throws bad_typeid).  Hardware exceptions and
RaiseException cannot be caught, exceptions cannot cross
into device-side code, catch(T *) also catches a thrown
const T * (known deviation), and each image's statically
linked runtime keeps its own handler registries and
handled-exception stack.  The two flavours must not be mixed
in one process: types, exceptions and RTTI do not cross
between them, and std types do not match the device's
Microsoft-ABI C++ exports either (the boundary is the C ABI
and the device export classes used directly).

CeGCC migration compatibility: `-mwin32` (defines `WIN32`; the
Win32 surface is always on and there is no Unix surface to drop)
and `-mthreads` (pthread is merged into libc) are accepted as
no-ops beyond that define. There is no sysroot shim for
CeGCC-era code: the samusun343-ai/w32api fork headers are
self-contained for this toolchain (`tchar.h` and the
`UNICODE`/`_UNICODE`/`_WIN32_IE=0x0600` WinCE defaults live in
w32api itself, with no preinclude or include-order requirement).
The sysroot carries GNU-name import-library aliases in `device/lib/`
(`libcoredll.a`, `libws2.a`, `libws2_32.a`, `libuser32.a` /
`libgdi32.a` / `libkernel32.a` / `libadvapi32.a` -> coredll, and
`lib<module>.a` for every generated-kit library when packaged
with `DEVICE_LIB_DIR`), and optional w32api headers under
`<sysroot>/w32api/include` when packaged with `W32API_DIR`
(desktop-only GL/ddk/directx/gdiplus subtrees excluded; never
merged into `include/`, where `windows.h` would shadow the
minimal sysroot one). The convention is **w32api headers +
generated-kit import libraries only** -- generated-kit headers
must not enter the same compile. Tool-name aliases
(`arm-mingw32ce-gcc`/`-g++`/`-cpp`/`-ld`/`-ar`/`-ranlib`/`-nm`/
`-objdump`/`-objcopy`/`-strip`/`-dlltool`/`-windres`, plus the
old `arm-wince-mingw32ce-` spellings) dispatch to clang/LLD/
llvm-* with the WinCE target and sysroot preset
(`tools/arm-mingw32ce-dispatch`); the gcc forms also put
`w32api/include` first when present. `windres` is llvm-rc in GNU
windres mode with the WinCE triple preset, producing ARMNT
resource objects (COFF objects are ARMNT even though WinCE
images carry `IMAGE_FILE_MACHINE_THUMB`). gdb/gcov/gprof have
no counterpart and are not provided.

DLLs: `-shared` names `DllMainCRTStartup` as the entry, provided
by `crt/crt0_dll.c` in libwince-crt.a (libc init, `.CRT$XI/XC`
initialisers, weak user `DllMain`, atexit/`__cxa_atexit` on
detach).  Each image carries its own statically linked runtime;
exceptions unwind across images built with this crt via the
exe-hosted unwind hub, but malloc/free, fd/`FILE*` state,
`uncaught_exceptions()` and `typeid` pointer identity stay
per-image (design/dll.md, stage D2).  Delay-load is supported
(`-Wl,--delayload=<dll>`, design/delayload.md).  Resources are supported via
the `windres` alias above (`.rc` -> resource object -> `.rsrc`).

ARM/Thumb: the packaged archives are ARM mode (the default).
`-mthumb` user translation units form a mixed build against
them; the driver does not switch library directories on
`-mthumb`, so a whole-program Thumb build needs a separately
packaged Thumb sysroot (design/thumb.md).
