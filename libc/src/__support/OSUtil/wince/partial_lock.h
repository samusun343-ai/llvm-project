//===-- WinCE cross-process advisory locks ----------------------*- C++ -*-===//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//===----------------------------------------------------------------------===//
// flock/lockf backing (Emulated): a registry file in the temp
// directory guarded by a named mutex, with heartbeat timestamps
// and stale-owner expiry.  See partial_lock.cpp.
#ifndef LLVM_LIBC_SRC___SUPPORT_OSUTIL_WINCE_PARTIAL_LOCK_H
#define LLVM_LIBC_SRC___SUPPORT_OSUTIL_WINCE_PARTIAL_LOCK_H
#include "src/__support/macros/config.h"
#include <stdint.h>
namespace LIBC_NAMESPACE_DECL {
namespace wince {
// flock: operation LOCK_SH1/EX2/NB4/UN8.  desc is the open-file
// description identity (fd refcount block); path is resolved.
int partial_flock(void *desc, const char *path, int operation);
// Release every flock held by desc (last close of description).
void partial_flock_release(void *desc);
// lockf: cmd F_ULOCK0/F_LOCK1/F_TLOCK2/F_TEST3, len from current
// offset (already resolved to start by caller).  POSIX record
// semantics: per-process, conflicts only across processes.
int partial_lockf(const char *path, int cmd, int64_t start, int64_t len);
// Drop this process's lockf/record locks on path (any close).
void partial_lockf_drop(const char *path);
// Record-lock conflict query for fcntl F_GETLK: returns 1 and
// fills type/start/len/pid when another process holds a
// conflicting lock, else 0.
int partial_record_lock(const char *path, int type, int64_t start,
                        int64_t len, bool blocking);
int partial_record_conflict(const char *path, int type, int64_t start,
                            int64_t len, int *out_type,
                            int64_t *out_start, int64_t *out_len,
                            int32_t *out_pid);
} // namespace wince
} // namespace LIBC_NAMESPACE_DECL
#endif
