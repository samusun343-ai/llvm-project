//===-- WinCE sys/wait.h macros ---------------------------------===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// Values match libc-min (the surface this port replaces) so
// constants seen by libc++, OSS and samples do not change across
// the migration.  See design/libc-migration.md stage L3.
//

#ifndef LLVM_LIBC_MACROS_WINCE_SYS_WAIT_MACROS_H
#define LLVM_LIBC_MACROS_WINCE_SYS_WAIT_MACROS_H

#define WNOHANG 1
#define WUNTRACED 2
#define WEXITSTATUS(s) (((s) & 0xff00) >> 8)
#define WTERMSIG(s) ((s) & 0x7f)
#define WSTOPSIG(s) WEXITSTATUS(s)
#define WIFEXITED(s) (WTERMSIG(s) == 0)
#define WIFSIGNALED(s) (((s) & 0x7f) != 0 && ((s) & 0x7f) != 0x7f)
#define WIFSTOPPED(s) (((s) & 0xff) == 0x7f)
#define WCONTINUED 8
#define WIFCONTINUED(s) ((s) == 0xffff)
#define WCOREDUMP(s) ((s) & 0x80)

#endif // LLVM_LIBC_MACROS_WINCE_SYS_WAIT_MACROS_H
