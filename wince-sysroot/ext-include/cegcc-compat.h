/*===-- cegcc-compat.h - CeGCC migration shim -------------*- C -*-===//
 *
 * Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
 * See https://llvm.org/LICENSE.txt for license information.
 * SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
 *
 * Preinclude shim for building CeGCC (arm-mingw32ce) era code
 * against w32api headers with this toolchain:
 *
 *   clang --target=armv5te-unknown-wince --sysroot=<sysroot> \
 *     -I<w32api>/include -include cegcc-compat.h app.c \
 *     -mwindows -fuse-ld=lld -L<generated-kit>/lib -lcoredll
 *
 * Convention: w32api headers + generated-kit import libraries
 * only.  Do not add the generated kit's include/ to the same
 * compile; its same-named headers (windows.h, commctrl.h, ...)
 * carry inferred declarations and shadow / are shadowed by the
 * w32api ones depending on -I order.
 *
 * The samusun343-ai/w32api fork already defaults UNICODE and
 * _WIN32_IE on WinCE 6 in windef.h; this shim keeps older w32api
 * checkouts (enlyze/MaxKellermann) working the same way.
 * Do not define __CEGCC__ for this toolchain: w32api windows.h
 * then stops auto-including winsock2.h.  __MINGW32CE__ is
 * unnecessary; the driver predefines __WINCE__, UNDER_CE and
 * _WIN32_WCE=0x0600, and -mwin32 defines WIN32.
 *
 *===----------------------------------------------------------------------===*/
#ifndef _WINCE_CEGCC_COMPAT_H
#define _WINCE_CEGCC_COMPAT_H

/* Windows CE is Unicode-only; the ANSI entry points do not
 * exist on device, so generic names must map to the W forms. */
#ifndef UNICODE
#define UNICODE
#endif
#ifndef _UNICODE
#define _UNICODE
#endif
/* w32api gates INITCOMMONCONTROLSEX / InitCommonControlsEx and
 * friends on _WIN32_IE alone; without this they stay hidden
 * even though _WIN32_WCE=0x0600. */
#ifndef _WIN32_IE
#define _WIN32_IE 0x0600
#endif

#endif /* _WINCE_CEGCC_COMPAT_H */
