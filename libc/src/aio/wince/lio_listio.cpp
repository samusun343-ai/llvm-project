//===-- WinCE implementation of lio_listio -------------------------*- C++ -*-===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// POSIX completion surface: thin entrypoint over the WinCE OS
// layer (src/__support/OSUtil/wince/posix2_*.cpp), which carries
// the emulation semantics and their stated limits (posix2.h).

#include "src/aio/lio_listio.h"
#include "hdr/errno_macros.h"
#include "src/__support/OSUtil/wince/posix2.h"
#include "src/__support/common.h"
#include "src/__support/libc_errno.h"
#include "src/__support/macros/config.h"

// Public struct aiocb layout (ext-include/aio.h) mapped onto the
// OS-layer view; the state word lives in the aiocb tail.
namespace {
struct AiocbLayout {
  int aio_fildes;
  int aio_lio_opcode;
  int aio_reqprio;
  volatile void *aio_buf;
  unsigned aio_nbytes;
  int64_t aio_offset;
  int sigev_notify;
  int sigev_signo;
  void *sigev_value;
  void (*sigev_notify_function)(void *);
  void *sigev_notify_attributes;
  void *state;
};
LIBC_NAMESPACE::wince::posix2::AioCbView view_of(void *cb) {
  auto *layout = static_cast<AiocbLayout *>(cb);
  LIBC_NAMESPACE::wince::posix2::AioCbView view{};
  view.fd = layout->aio_fildes;
  view.lio_opcode = layout->aio_lio_opcode;
  view.reqprio = layout->aio_reqprio;
  view.buf = layout->aio_buf;
  view.nbytes = layout->aio_nbytes;
  view.offset = layout->aio_offset;
  view.sigev_kind = layout->sigev_notify;
  view.sigev_sig = layout->sigev_signo;
  view.sigev_fn = layout->sigev_notify_function;
  view.sigev_arg = layout->sigev_value;
  view.state = layout->state;
  return view;
}
void store_state(void *cb, const LIBC_NAMESPACE::wince::posix2::AioCbView &view) {
  static_cast<AiocbLayout *>(cb)->state = view.state;
}
} // namespace

namespace LIBC_NAMESPACE_DECL {

LLVM_LIBC_FUNCTION(int, lio_listio,
                   (int mode, struct aiocb *const list[], int nent,
                    struct sigevent *sig)) {
  LIBC_NAMESPACE::wince::posix2::AioCbView views[64];
  LIBC_NAMESPACE::wince::posix2::AioCbView *ptrs[64];
  int n = nent < 64 ? nent : 64;
  for (int i = 0; i < n; ++i) {
    views[i] = list[i] != nullptr ? view_of(list[i])
                                  : LIBC_NAMESPACE::wince::posix2::AioCbView{};
    ptrs[i] = list[i] != nullptr ? &views[i] : nullptr;
  }
  struct SigevLayout { int notify; int signo; void *value; void (*fn)(void *); void *attr; };
  int kind = 0, signo = 0;
  void (*fn)(void *) = nullptr;
  void *arg = nullptr;
  if (sig != nullptr) {
    auto *layout = reinterpret_cast<SigevLayout *>(sig);
    kind = layout->notify;
    signo = layout->signo;
    fn = layout->fn;
    arg = layout->value;
  }
  int rc = LIBC_NAMESPACE::wince::posix2::lio_listio_impl(mode, ptrs, n, kind, signo, fn,
                                          arg);
  for (int i = 0; i < n; ++i)
    if (list[i] != nullptr)
      store_state(list[i], views[i]);
  if (rc != 0) { libc_errno = rc; return -1; }
  return 0;
}

} // namespace LIBC_NAMESPACE_DECL
