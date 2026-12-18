#ifndef LLVM_LIBC_SRC_SYS_MOUNT_UMOUNT2_H
#define LLVM_LIBC_SRC_SYS_MOUNT_UMOUNT2_H
#include "src/__support/macros/config.h"
namespace LIBC_NAMESPACE_DECL {
int umount2(const char *target, int flags);
} // namespace LIBC_NAMESPACE_DECL
#endif // LLVM_LIBC_SRC_SYS_MOUNT_UMOUNT2_H
