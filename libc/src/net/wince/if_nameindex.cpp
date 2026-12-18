//===-- WinCE implementation of if_nameindex -------------------------*- C++ -*-===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// POSIX extension surface: thin entrypoint over the WinCE OS
// layer (src/__support/OSUtil/wince/ext.cpp), which carries the
// emulation semantics and their stated limits.

#include "src/net/if_nameindex.h"

#include "hdr/errno_macros.h"
#include "src/__support/common.h"
#include "src/__support/libc_errno.h"
#include "src/__support/macros/config.h"
#include "src/__support/OSUtil/wince/ext.h"
#include "src/__support/OSUtil/wince/heap.h"
#include "hdr/types/struct_if_nameindex.h"

namespace LIBC_NAMESPACE_DECL {

LLVM_LIBC_FUNCTION(struct if_nameindex *, if_nameindex, ()) {
  wince::ext::IfNameIndex *list = nullptr;
  int count = 0;
  int rc = wince::ext::if_nameindex_impl(&list, &count);
  if (rc != 0) {
    libc_errno = rc;
    return nullptr;
  }
  // One block: (count+1) entries then the name strings, so
  // if_freenameindex is a single free.
  size_t bytes = sizeof(struct if_nameindex) * (count + 1) + 16 * count;
  auto *out = static_cast<struct if_nameindex *>(wince::heap_alloc(bytes));
  if (out == nullptr) {
    wince::ext::if_freenameindex_impl(list);
    libc_errno = ENOMEM;
    return nullptr;
  }
  char *names = reinterpret_cast<char *>(out + count + 1);
  for (int i = 0; i < count; ++i) {
    out[i].if_index = list[i].index;
    out[i].if_name = names + 16 * i;
    __builtin_memcpy(out[i].if_name, list[i].name, 16);
  }
  out[count].if_index = 0;
  out[count].if_name = nullptr;
  wince::ext::if_freenameindex_impl(list);
  return out;
}

} // namespace LIBC_NAMESPACE_DECL
