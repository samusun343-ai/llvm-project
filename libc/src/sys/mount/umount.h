#ifndef LLVM_LIBC_SRC_SYS_MOUNT_UMOUNT_H
#define LLVM_LIBC_SRC_SYS_MOUNT_UMOUNT_H
#include "src/__support/macros/config.h"
namespace LIBC_NAMESPACE_DECL {
int umount(const char *target);
} // namespace LIBC_NAMESPACE_DECL
#endif // LLVM_LIBC_SRC_SYS_MOUNT_UMOUNT_H
