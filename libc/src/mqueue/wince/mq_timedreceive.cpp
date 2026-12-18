//===-- WinCE implementation of mq_timedreceive -------------------------*- C++ -*-===//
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

#include "src/mqueue/mq_timedreceive.h"
#include "hdr/errno_macros.h"
#include "src/__support/OSUtil/wince/posix2.h"
#include "src/__support/common.h"
#include "src/__support/libc_errno.h"
#include "src/__support/macros/config.h"

namespace {
struct MqAttrLayout { long mq_flags; long mq_maxmsg; long mq_msgsize; long mq_curmsgs; long reserved[4]; };
struct SigevLayout { int sigev_notify; int sigev_signo; void *sigev_value; void (*sigev_notify_function)(void *); void *sigev_notify_attributes; };
[[maybe_unused]] void decode_sigev(const void *sigev, int *kind, int *sig, void (**fn)(void *), void **arg) {
  *kind = 0; *sig = 0; *fn = nullptr; *arg = nullptr;
  if (sigev == nullptr) return;
  const auto *layout = static_cast<const SigevLayout *>(sigev);
  // SIGEV_NONE=0, SIGEV_SIGNAL=1, SIGEV_THREAD=2
  *kind = layout->sigev_notify;
  *sig = layout->sigev_signo;
  *fn = layout->sigev_notify_function;
  *arg = layout->sigev_value;
}
[[maybe_unused]] int64_t deadline_of(const void *timeout) {
  if (timeout == nullptr) return 0;
  const auto *ts = static_cast<const int64_t *>(timeout);
  return ts[0] * 1000000000LL + ts[1];
}
} // namespace

namespace LIBC_NAMESPACE_DECL {

LLVM_LIBC_FUNCTION(long, mq_timedreceive,
                   (mqd_t mqdes, char *msg_ptr, unsigned msg_len,
                    unsigned *msg_prio, const struct timespec *abs_timeout)) {
  size_t done = 0;
  int rc = wince::posix2::mq_receive_impl(
      mqdes, msg_ptr, msg_len, msg_prio,
      deadline_of(abs_timeout), &done);
  if (rc != 0) { libc_errno = rc; return -1; }
  return static_cast<long>(done);
}

} // namespace LIBC_NAMESPACE_DECL
