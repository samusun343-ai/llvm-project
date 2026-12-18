//===-- WinCE link index (nlink / dangling hard links) ----------*- C++ -*-===//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//===----------------------------------------------------------------------===//
#ifndef LLVM_LIBC_SRC___SUPPORT_OSUTIL_WINCE_PARTIAL_LINK_H
#define LLVM_LIBC_SRC___SUPPORT_OSUTIL_WINCE_PARTIAL_LINK_H
#include "src/__support/macros/config.h"
#include <stdint.h>
namespace LIBC_NAMESPACE_DECL {
namespace wince {
// kind 3=symlink 4=hardlink; paths resolved.  Maintains the
// sidecar index "<target>.wince-links".
void partial_link_created(int kind, const char *target_resolved,
                          const char *link_resolved);
// nlink for a resolved path: 1 + recorded hard links, or 0 when
// no index exists (caller keeps its default).
uint32_t partial_link_nlink(const char *resolved);
// Before unlink of `resolved`: returns 1 when handled (marker
// removed / original moved to backing store), 0 to proceed with
// the normal unlink, or a negative errno.
int partial_link_before_unlink(const char *resolved);
// Before rename: updates markers/index.  Returns 1 when handled
// (the rename itself still proceeds), 0 for no links.
int partial_link_before_rename(const char *old_resolved,
                               const char *new_resolved);
bool partial_link_is_sidecar(const char *name);
} // namespace wince
} // namespace LIBC_NAMESPACE_DECL
#endif
