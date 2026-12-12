//===-- crt0_main.c - mainCRTStartup entry point ------------------*- C -*-===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// Separate object from crt0_winmain.c; together with the weak
// main/WinMain references in crt0.c, a program defining only main
// does not need WinMain (and vice versa). The driver selects the entry
// symbol; the return value is handed back to the WinCE loader, which
// terminates the process (there is no ExitProcess export to call).
//
//===----------------------------------------------------------------------===//

extern int __wince_crt_startup(int winmain_mode);

int mainCRTStartup(void) { return __wince_crt_startup(0); }
