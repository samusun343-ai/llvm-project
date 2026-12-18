/* linux/seccomp.h -- WinCE POSIX completion surface (handwritten sysroot
 * extension header; upstream llvm-libc has no yaml for this).
 * seccomp [Partial, cooperative checkpoints].
 * Classification and limits: see posix2.h in the OS layer and
 * CHANGES.md.  Nothing here returns ENOSYS as a final state. */
#ifndef WINCE_EXT_LINUX_SECCOMP_H
#define WINCE_EXT_LINUX_SECCOMP_H
#ifdef __cplusplus
extern "C" {
#endif

#include <stdint.h>
/* Cooperative seccomp: the filter is evaluated at this libc's
 * entrypoint checkpoints over a synthesised seccomp_data
 * (arch = AUDIT_ARCH_ARM).  Raw coredll calls by the program
 * itself bypass it -- there is no kernel syscall boundary. */
#define SECCOMP_SET_MODE_STRICT 0
#define SECCOMP_SET_MODE_FILTER 1
#define SECCOMP_GET_ACTION_AVAIL 2
#define SECCOMP_GET_NOTIF_SIZES 3
#define SECCOMP_FILTER_FLAG_TSYNC 1
#define SECCOMP_FILTER_FLAG_LOG 2
#define SECCOMP_FILTER_FLAG_SPEC_ALLOW 4
#define SECCOMP_RET_KILL_PROCESS 0x80000000U
#define SECCOMP_RET_KILL_THREAD 0x00000000U
#define SECCOMP_RET_TRAP 0x00030000U
#define SECCOMP_RET_ERRNO 0x00050000U
#define SECCOMP_RET_USER_NOTIF 0x7fc00000U
#define SECCOMP_RET_TRACE 0x7ff00000U
#define SECCOMP_RET_LOG 0x7ffc0000U
#define SECCOMP_RET_ALLOW 0x7fff0000U
struct seccomp_data {
  int nr;
  uint32_t arch;
  uint64_t instruction_pointer;
  uint64_t args[6];
};
struct sock_filter {
  uint16_t code;
  uint8_t jt, jf;
  uint32_t k;
};
struct sock_fprog {
  unsigned short len;
  struct sock_filter *filter;
};
int seccomp(unsigned operation, unsigned flags, void *args);

#ifdef __cplusplus
}
#endif
#endif /* WINCE_EXT_LINUX_SECCOMP_H */
