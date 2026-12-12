//===-- crt0_winmain.c - WinMainCRTStartup entry point ------------*- C -*-===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// Separate object from crt0_main.c; together with the weak
// main/WinMain references in crt0.c, a WinMain-only program does
// not need main. See crt0_main.c. WinMain receives
// hInstance = GetModuleHandleW(NULL), hPrevInstance = NULL, the raw
// UTF-16 command line from GetCommandLineW, and SW_SHOWDEFAULT.
// wWinMain/wmain are intentionally not provided (internal UTF-8).
//
//===----------------------------------------------------------------------===//

extern int __wince_crt_startup(int winmain_mode);

int WinMainCRTStartup(void) { return __wince_crt_startup(1); }
