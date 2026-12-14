// WinCE sysroot + driver default link line (see
// wince-sysroot/README.md for the layout contract).
//
// UNSUPPORTED: system-windows

// C: crt + libc + libunwind + builtins + coredll/ws2 import
// libraries, mainCRTStartup entry, windowsce subsystem, static.
// RUN: %clang -### --target=armv5te-unknown-wince --sysroot=/wince-sysroot \
// RUN:   -fuse-ld=lld -o hello.exe %s 2>&1 \
// RUN:   | FileCheck %s --check-prefix=CHECK-C \
// RUN:       --implicit-check-not="libc\+\+\.a" \
// RUN:       --implicit-check-not="msvcrt"
// CHECK-C: "-internal-externc-isystem" "/wince-sysroot/include"
// CHECK-C: "-internal-externc-isystem" "/wince-sysroot/device/include"
// CHECK-C: "--sysroot=/wince-sysroot" "-m" "thumb2pe" "-Bstatic" "--entry" "mainCRTStartup" "--subsystem" "windowsce:6.0"
// CHECK-C-SAME: "-L/wince-sysroot/lib/armv5te-unknown-wince" "-L/wince-sysroot/device/lib"
// CHECK-C-SAME: "{{[^"]*}}.o" "/wince-sysroot/lib/armv5te-unknown-wince/libwince-crt.a" "/wince-sysroot/lib/armv5te-unknown-wince/libc.a" "/wince-sysroot/lib/armv5te-unknown-wince/libm.a" "/wince-sysroot/lib/armv5te-unknown-wince/libunwind.a" "/wince-sysroot/lib/armv5te-unknown-wince/libwince-crt.a" "/wince-sysroot/lib/armv5te-unknown-wince/libc.a" "/wince-sysroot/lib/armv5te-unknown-wince/libm.a" "/wince-sysroot/lib/armv5te-unknown-wince/libclang_rt.builtins.a" "/wince-sysroot/device/lib/coredll.lib" "/wince-sysroot/device/lib/ws2.lib"

// C++: libc++ headers and libc++/libc++abi in the default sequence.
// RUN: %clangxx -### --target=armv5te-unknown-wince --sysroot=/wince-sysroot \
// RUN:   -fuse-ld=lld -o hello.exe -x c++ %s 2>&1 \
// RUN:   | FileCheck %s --check-prefix=CHECK-CXX
// CHECK-CXX: "-internal-isystem" "/wince-sysroot/include/c++/v1"
// CHECK-CXX: "--entry" "mainCRTStartup"
// CHECK-CXX-SAME: "/wince-sysroot/lib/armv5te-unknown-wince/libwince-crt.a" "/wince-sysroot/lib/armv5te-unknown-wince/libc.a" "/wince-sysroot/lib/armv5te-unknown-wince/libm.a" "/wince-sysroot/lib/armv5te-unknown-wince/libc++.a" "/wince-sysroot/lib/armv5te-unknown-wince/libc++abi.a" "/wince-sysroot/lib/armv5te-unknown-wince/libunwind.a"

// Microsoft C++ ABI flavour C++: root-separated sysroot
// (its libc++ is built for the Microsoft ABI and its
// __config_site differs, so the flavours cannot share a
// root), library directory named after the full triple, and
// libwince-msvc-rt.a instead of libc++abi.a.  (No
// implicit-check-not for libc++.a: the Microsoft-ABI
// libc++.a is on this link line; libc++abi.a must not be.)
// RUN: %clangxx -### --target=armv5te-unknown-wince-msvc \
// RUN:   --sysroot=/wince-msvc-sysroot -fuse-ld=lld -o hello.exe -x c++ %s 2>&1 \
// RUN:   | FileCheck %s --check-prefix=CHECK-MSVC-LINK \
// RUN:       --implicit-check-not="libc\+\+abi\.a" \
// RUN:       --implicit-check-not="lib/armv5te-unknown-wince/"
// CHECK-MSVC-LINK: "-internal-isystem" "/wince-msvc-sysroot/include/c++/v1"
// CHECK-MSVC-LINK: "--entry" "mainCRTStartup"
// CHECK-MSVC-LINK-SAME: "-L/wince-msvc-sysroot/lib/armv5te-unknown-wince-msvc"
// CHECK-MSVC-LINK-SAME: "/wince-msvc-sysroot/lib/armv5te-unknown-wince-msvc/libwince-crt.a" "/wince-msvc-sysroot/lib/armv5te-unknown-wince-msvc/libc.a" "/wince-msvc-sysroot/lib/armv5te-unknown-wince-msvc/libm.a" "/wince-msvc-sysroot/lib/armv5te-unknown-wince-msvc/libc++.a" "/wince-msvc-sysroot/lib/armv5te-unknown-wince-msvc/libwince-msvc-rt.a" "/wince-msvc-sysroot/lib/armv5te-unknown-wince-msvc/libunwind.a"

// -mwindows selects the WinMain entry; the last of
// -mwindows/-mconsole wins.  Subsystem stays windowsce.
// RUN: %clang -### --target=armv5te-unknown-wince --sysroot=/wince-sysroot \
// RUN:   -mwindows -fuse-ld=lld -o gui.exe %s 2>&1 \
// RUN:   | FileCheck %s --check-prefix=CHECK-WINMAIN
// CHECK-WINMAIN: "--entry" "WinMainCRTStartup" "--subsystem" "windowsce:6.0"
// RUN: %clang -### --target=armv5te-unknown-wince --sysroot=/wince-sysroot \
// RUN:   -mwindows -mconsole -fuse-ld=lld -o hello.exe %s 2>&1 \
// RUN:   | FileCheck %s --check-prefix=CHECK-CONSOLE
// CHECK-CONSOLE: "--entry" "mainCRTStartup" "--subsystem" "windowsce:6.0"

// Escape hatches: -nostdlib -nostartfiles (the hand-written
// build-*.sh scripts) adds no entry and no default libraries.
// RUN: %clang -### --target=armv5te-unknown-wince --sysroot=/wince-sysroot \
// RUN:   -nostdlib -nostartfiles -fuse-ld=lld -o hello.exe %s 2>&1 \
// RUN:   | FileCheck %s --check-prefix=CHECK-NOSTDLIB \
// RUN:       --implicit-check-not="mainCRTStartup" \
// RUN:       --implicit-check-not="libwince-crt.a" \
// RUN:       --implicit-check-not="coredll.lib"
// CHECK-NOSTDLIB: "--subsystem" "windowsce:6.0"

// -nodefaultlibs keeps the entry but drops the libraries.
// RUN: %clang -### --target=armv5te-unknown-wince --sysroot=/wince-sysroot \
// RUN:   -nodefaultlibs -fuse-ld=lld -o hello.exe %s 2>&1 \
// RUN:   | FileCheck %s --check-prefix=CHECK-NODEFAULTLIBS \
// RUN:       --implicit-check-not="libwince-crt.a"
// CHECK-NODEFAULTLIBS: "--entry" "mainCRTStartup"

// -nostdlibinc drops the sysroot include paths (the runtimes and
// smoke builds pass their own -I paths).
// RUN: %clang -### -c --target=armv5te-unknown-wince \
// RUN:   --sysroot=/wince-sysroot -nostdlibinc %s 2>&1 \
// RUN:   | FileCheck %s --check-prefix=CHECK-NOSTDLIBINC \
// RUN:       --implicit-check-not="/wince-sysroot/include"
// CHECK-NOSTDLIBINC: "-cc1"

// Only libc++ / compiler-rt exist for WinCE.
// RUN: not %clangxx -### --target=armv5te-unknown-wince \
// RUN:   --sysroot=/wince-sysroot -stdlib=libstdc++ -fuse-ld=lld \
// RUN:   -o hello.exe -x c++ %s 2>&1 \
// RUN:   | FileCheck %s --check-prefix=CHECK-BAD-STDLIB
// CHECK-BAD-STDLIB: unsupported C++ standard library 'libstdc++' for platform 'WinCE'
// RUN: not %clang -### --target=armv5te-unknown-wince \
// RUN:   --sysroot=/wince-sysroot --rtlib=libgcc -fuse-ld=lld \
// RUN:   -o hello.exe %s 2>&1 \
// RUN:   | FileCheck %s --check-prefix=CHECK-BAD-RTLIB
// CHECK-BAD-RTLIB: unsupported runtime library 'libgcc' for platform 'WinCE'

// Non-WinCE CrossWindows targets are unchanged (msvcrt, no sysroot
// default libraries).
// RUN: %clang -### -target armv7-windows-itanium \
// RUN:   --sysroot %S/Inputs/Windows/ARM/8.1 \
// RUN:   -B %S/Inputs/Windows/ARM/8.1/usr/bin -fuse-ld=ld \
// RUN:   -stdlib=libstdc++ -rtlib=compiler-rt -o /dev/null %s 2>&1 \
// RUN:   | FileCheck %s --check-prefix=CHECK-NON-WINCE \
// RUN:       --implicit-check-not="libwince-crt.a" \
// RUN:       --implicit-check-not="windowsce"
// CHECK-NON-WINCE: "--entry" "mainCRTStartup"
// CHECK-NON-WINCE-SAME: "-lmsvcrt"

// Microsoft C++ ABI flavour (armv5te-unknown-wince-msvc):
// C++ exceptions default on (EHABI transport with the
// __wince_msvc_personality_v0 runtime in libwince-msvc-rt.a,
// design/msvc-eh-rtti.md stage E1) and -fno-exceptions opts
// out; asynchronous/SEH exceptions stay rejected.  RTTI
// defaults on and -fno-rtti opts out.  Threadsafe statics
// default on (the _Init_thread_* runtime is in the same
// archive, stage E4) and -fno-threadsafe-statics opts out.
// RUN: %clangxx -### -c --target=armv5te-unknown-wince-msvc \
// RUN:   -nostdlibinc -nostdinc++ -x c++ %s 2>&1 \
// RUN:   | FileCheck %s --check-prefix=CHECK-MSVC-ABI \
// RUN:       --implicit-check-not='"-fno-exceptions"' \
// RUN:       --implicit-check-not='"-fno-cxx-exceptions"' \
// RUN:       --implicit-check-not='"-fasync-exceptions"' \
// RUN:       --implicit-check-not='"-fno-rtti"' \
// RUN:       --implicit-check-not='"-fno-rtti-data"' \
// RUN:       --implicit-check-not='"-fno-threadsafe-statics"'
// CHECK-MSVC-ABI: "-fcxx-exceptions"
// CHECK-MSVC-ABI: "-fexceptions"
// CHECK-MSVC-ABI: "-fno-sized-deallocation"
// CHECK-MSVC-ABI: "-fno-aligned-allocation"
// RUN: not %clangxx -### -c --target=armv5te-unknown-wince-msvc \
// RUN:   -fasync-exceptions -x c++ %s 2>&1 \
// RUN:   | FileCheck %s --check-prefix=CHECK-MSVC-ABI-EH
// CHECK-MSVC-ABI-EH: unsupported option '-fasync-exceptions' for target 'armv5te-unknown-wince-msvc'
// RUN: not %clangxx -### -c --target=armv5te-unknown-wince-msvc \
// RUN:   -fseh-exceptions -x c++ %s 2>&1 \
// RUN:   | FileCheck %s --check-prefix=CHECK-MSVC-ABI-SEH
// CHECK-MSVC-ABI-SEH: unsupported option '-fseh-exceptions' for target 'armv5te-unknown-wince-msvc'
// RUN: %clangxx -### -c --target=armv5te-unknown-wince-msvc \
// RUN:   -fno-rtti -nostdlibinc -nostdinc++ -x c++ %s 2>&1 \
// RUN:   | FileCheck %s --check-prefix=CHECK-MSVC-ABI-RTTI
// CHECK-MSVC-ABI-RTTI: "-fno-rtti"
// RUN: %clangxx -### -c --target=armv5te-unknown-wince-msvc \
// RUN:   -fno-threadsafe-statics -nostdlibinc -nostdinc++ -x c++ %s 2>&1 \
// RUN:   | FileCheck %s --check-prefix=CHECK-MSVC-ABI-TSS
// CHECK-MSVC-ABI-TSS: "-fno-threadsafe-statics"
// clang-cl mode with the wince-msvc triple: MSVC spellings are
// accepted (/EHs-c-, /GR-, /GS-, /MT) but desktop-MSVC defaults
// must not leak in (no --dependent-lib=libcmt/msvcrt/oldnames,
// no _DLL, no /GS stack protector; /EHs-c- keeps exceptions
// off, as no /EH spelling would).
// -fms-compatibility defaults on in CL mode, with the modern
// default compatibility version (19.33, as desktop MSVC):
// without a version the frontend disables char16_t/char32_t
// keywords and libc++ headers do not parse.
// RUN: %clang --driver-mode=cl -### -c \
// RUN:   --target=armv5te-unknown-wince-msvc \
// RUN:   /EHs-c- /GR- /GS- /MT /std:c++17 -x c++ %s 2>&1 \
// RUN:   | FileCheck %s --check-prefix=CHECK-CL-MSVC \
// RUN:       --implicit-check-not='"-fno-threadsafe-statics"' \
// RUN:       --implicit-check-not="dependent-lib" \
// RUN:       --implicit-check-not="libcmt" \
// RUN:       --implicit-check-not="msvcrt" \
// RUN:       --implicit-check-not="oldnames" \
// RUN:       --implicit-check-not='"-D_DLL"' \
// RUN:       --implicit-check-not='"-stack-protector"' \
// RUN:       --implicit-check-not='"-fexceptions"' \
// RUN:       --implicit-check-not='"-fcxx-exceptions"' \
// RUN:       --implicit-check-not="-fms-compatibility-version=18"
// CHECK-CL-MSVC: "-D_MT"
// CHECK-CL-MSVC: "-fno-rtti" "-fno-rtti-data"
// CHECK-CL-MSVC: "-fms-compatibility"
// CHECK-CL-MSVC: "-fms-compatibility-version=19.33"
// CHECK-CL-MSVC: "-std=c++17"
// CHECK-CL-MSVC: "-fno-sized-deallocation"
// CHECK-CL-MSVC: "-fno-aligned-allocation"
// /EHsc enables C++ exceptions (EHABI transport); /EHa (SEH)
// and /GS are rejected.  /GR is accepted (RTTI on, no
// -fno-rtti reaches cc1).
// RUN: %clang --driver-mode=cl -### -c \
// RUN:   --target=armv5te-unknown-wince-msvc /EHsc -x c++ %s 2>&1 \
// RUN:   | FileCheck %s --check-prefix=CHECK-CL-EHSC \
// RUN:       --implicit-check-not='"-fasync-exceptions"'
// CHECK-CL-EHSC: "-fcxx-exceptions" "-fexceptions"
// CHECK-CL-EHSC: "-fexternc-nounwind"
// RUN: not %clang --driver-mode=cl -### -c \
// RUN:   --target=armv5te-unknown-wince-msvc /EHa -x c++ %s 2>&1 \
// RUN:   | FileCheck %s --check-prefix=CHECK-CL-EHA
// CHECK-CL-EHA: unsupported option '/EHa' for target 'armv5te-unknown-wince-msvc'
// RUN: %clang --driver-mode=cl -### -c \
// RUN:   --target=armv5te-unknown-wince-msvc /GR -x c++ %s 2>&1 \
// RUN:   | FileCheck %s --check-prefix=CHECK-CL-GR \
// RUN:       --implicit-check-not='"-fno-rtti"' \
// RUN:       --implicit-check-not='"-fno-rtti-data"'
// CHECK-CL-GR: "-cc1"
// RUN: %clang --driver-mode=cl -### -c \
// RUN:   --target=armv5te-unknown-wince-msvc /Zc:threadSafeInit- -x c++ %s 2>&1 \
// RUN:   | FileCheck %s --check-prefix=CHECK-CL-TSS
// CHECK-CL-TSS: "-fno-threadsafe-statics"
// RUN: not %clang --driver-mode=cl -### -c \
// RUN:   --target=armv5te-unknown-wince-msvc /GS -x c++ %s 2>&1 \
// RUN:   | FileCheck %s --check-prefix=CHECK-CL-GS
// CHECK-CL-GS: unsupported option '/GS' for target 'armv5te-unknown-wince-msvc'
// /MD warns instead of defining _DLL or naming msvcrt.
// RUN: %clang --driver-mode=cl -### -c \
// RUN:   --target=armv5te-unknown-wince-msvc /MD -x c++ %s 2>&1 \
// RUN:   | FileCheck %s --check-prefix=CHECK-CL-MD \
// RUN:       --implicit-check-not='"-D_DLL"' \
// RUN:       --implicit-check-not="dependent-lib"
// CHECK-CL-MD: '/MD' treated as the static runtime model: WinCE has no DLL CRT
// /link options are translated to the lld MinGW-driver line.
// RUN: %clang --driver-mode=cl -### \
// RUN:   --target=armv5te-unknown-wince-msvc \
// RUN:   /clang:-nostdlib /clang:-nostartfiles /clang:-fuse-ld=lld \
// RUN:   %s /link /LIBPATH:/wince-libs /DEFAULTLIB:clhelper \
// RUN:   /ENTRY:cl_entry /SUBSYSTEM:windowsce /OUT:cl.exe 2>&1 \
// RUN:   | FileCheck %s --check-prefix=CHECK-CL-LINK
// CHECK-CL-LINK: "-L/wince-libs"
// CHECK-CL-LINK: "--entry" "cl_entry" "--subsystem" "windowsce:6.0" "-o" "cl.exe"
// CHECK-CL-LINK: "-lclhelper"
// /winsysroot names the root-separated wince-msvc sysroot in
// clang-cl mode (there is no --sysroot spelling there): the
// include and library paths must come from that root.
// RUN: %clang --driver-mode=cl -### \
// RUN:   --target=armv5te-unknown-wince-msvc \
// RUN:   /winsysroot /wince-msvc-sysroot -fuse-ld=lld \
// RUN:   -x c++ %s 2>&1 \
// RUN:   | FileCheck %s --check-prefix=CHECK-CL-SYSROOT \
// RUN:       --implicit-check-not="libc\+\+abi\.a"
// CHECK-CL-SYSROOT: "-internal-isystem" "/wince-msvc-sysroot/include/c++/v1"
// CHECK-CL-SYSROOT: "/wince-msvc-sysroot/lib/armv5te-unknown-wince-msvc/libc++.a" "/wince-msvc-sysroot/lib/armv5te-unknown-wince-msvc/libwince-msvc-rt.a"
// Desktop subsystem values are rejected, not mapped.
// RUN: not %clang --driver-mode=cl -### \
// RUN:   --target=armv5te-unknown-wince-msvc \
// RUN:   /clang:-nostdlib /clang:-nostartfiles /clang:-fuse-ld=lld \
// RUN:   %s /link /SUBSYSTEM:console 2>&1 \
// RUN:   | FileCheck %s --check-prefix=CHECK-CL-SUBSYSTEM
// CHECK-CL-SUBSYSTEM: unsupported option '/SUBSYSTEM:console' for target 'armv5te-unknown-wince-msvc'
// clang-cl with the default Itanium WinCE triple stays rejected:
// CL mode implies the Microsoft ABI, so the flavour must be
// named explicitly.
// RUN: not %clang --driver-mode=cl -### -c \
// RUN:   --target=armv5te-unknown-wince %s 2>&1 \
// RUN:   | FileCheck %s --check-prefix=CHECK-CL-WINCE
// CHECK-CL-WINCE: unsupported option '--driver-mode=cl' for target 'armv5te-unknown-wince'
