//===-- Definition of struct_signalfd_siginfo type ----------------------------------------===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//

#ifndef LLVM_LIBC_TYPES_STRUCT_SIGNALFD_SIGINFO_H
#define LLVM_LIBC_TYPES_STRUCT_SIGNALFD_SIGINFO_H

struct signalfd_siginfo {
  unsigned int ssi_signo;
  int ssi_errno;
  int ssi_code;
  unsigned int ssi_pid;
  unsigned int ssi_uid;
  int ssi_fd;
  unsigned int ssi_tid;
  unsigned int ssi_band;
  unsigned int ssi_overrun;
  unsigned int ssi_trapno;
  int ssi_status;
  int ssi_int;
  unsigned long long ssi_ptr;
  unsigned long long ssi_utime;
  unsigned long long ssi_stime;
  unsigned long long ssi_addr;
  unsigned short ssi_addr_lsb;
  unsigned short __pad2;
  int ssi_syscall;
  unsigned long long ssi_call_addr;
  unsigned int ssi_arch;
  unsigned char __pad[28];
};

#endif // LLVM_LIBC_TYPES_STRUCT_SIGNALFD_SIGINFO_H
